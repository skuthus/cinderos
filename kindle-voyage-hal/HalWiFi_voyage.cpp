#include "WiFi.h"

#include "Arduino.h"

#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

std::string runCmdCapture(const char *cmd) {
  std::string out;
  FILE *p = popen(cmd, "r");
  if (!p) return out;
  char buf[256];
  while (fgets(buf, sizeof(buf), p) != nullptr) {
    out += buf;
  }
  pclose(p);
  return out;
}

std::string shellSingleQuote(const char *s) {
  std::string out = "'";
  if (s) {
    for (const char *p = s; *p; ++p) {
      if (*p == '\'') {
        out += "'\\''";
      } else {
        out.push_back(*p);
      }
    }
  }
  out.push_back('\'');
  return out;
}

bool parseIpv4(const std::string &s, IPAddress &ip) {
  unsigned a = 0, b = 0, c = 0, d = 0;
  if (std::sscanf(s.c_str(), "%u.%u.%u.%u", &a, &b, &c, &d) == 4 && a <= 255 && b <= 255 && c <= 255 && d <= 255) {
    ip = IPAddress(static_cast<uint8_t>(a), static_cast<uint8_t>(b), static_cast<uint8_t>(c), static_cast<uint8_t>(d));
    return (a | b | c | d) != 0;
  }
  return false;
}

bool parseMac(const std::string &s, std::array<uint8_t, 6> &out) {
  unsigned b[6] = {};
  if (std::sscanf(s.c_str(), "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) == 6) {
    for (int i = 0; i < 6; ++i) out[i] = static_cast<uint8_t>(b[i]);
    return true;
  }
  return false;
}

void ensureKindleWifiEnabled() {
  if (access("/usr/bin/lipc-set-prop", X_OK) == 0) {
    runCmdCapture("/usr/bin/lipc-set-prop -i com.lab126.cmd wirelessEnable 1 2>/dev/null");
    runCmdCapture("/usr/bin/lipc-set-prop -i com.lab126.wifid enable 1 2>/dev/null");
  }
}

std::string stripBrackets(std::string s) {
  while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
  size_t start = 0;
  while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) ++start;
  s = s.substr(start);
  if (s.size() >= 2 && s.front() == '[' && s.back() == ']') {
    s = s.substr(1, s.size() - 2);
  }
  return s;
}

std::vector<WiFiClass::ScannedNetwork> performWpaScan() {
  ensureKindleWifiEnabled();
  if (access("/usr/bin/wpa_cli", X_OK) != 0) return {};

  runCmdCapture("/usr/bin/wpa_cli -i wlan0 scan 2>/dev/null");
  std::this_thread::sleep_for(std::chrono::milliseconds(1400));
  std::string raw = runCmdCapture("/usr/bin/wpa_cli -i wlan0 scan_results 2>/dev/null");

  std::map<std::string, WiFiClass::ScannedNetwork> dedup;
  std::istringstream iss(raw);
  std::string line;
  bool firstLine = true;
  while (std::getline(iss, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (firstLine) {
      firstLine = false;
      if (line.find("bssid") != std::string::npos) continue;
    }
    if (line.empty()) continue;

    // Tab-separated: bssid \t freq \t signal \t flags \t ssid
    size_t t1 = line.find('\t');
    if (t1 == std::string::npos) continue;
    size_t t2 = line.find('\t', t1 + 1);
    if (t2 == std::string::npos) continue;
    size_t t3 = line.find('\t', t2 + 1);
    if (t3 == std::string::npos) continue;
    size_t t4 = line.find('\t', t3 + 1);
    if (t4 == std::string::npos) continue;

    std::string sigStr = line.substr(t2 + 1, t3 - t2 - 1);
    std::string flags = line.substr(t3 + 1, t4 - t3 - 1);
    std::string ssid = line.substr(t4 + 1);
    if (ssid.empty() || ssid[0] == '\0') continue;
    // Skip hidden SSIDs encoded as \x00...
    if (ssid.rfind("\\x00", 0) == 0) continue;

    int32_t rssi = std::atoi(sigStr.c_str());
    if (rssi == 0) rssi = -75;
    wifi_auth_mode_t auth = WIFI_AUTH_OPEN;
    if (flags.find("WPA") != std::string::npos || flags.find("RSN") != std::string::npos ||
        flags.find("WEP") != std::string::npos) {
      auth = WIFI_AUTH_WPA2_PSK;
    }

    auto it = dedup.find(ssid);
    if (it == dedup.end() || rssi > it->second.rssi) {
      dedup[ssid] = WiFiClass::ScannedNetwork{ssid, rssi, auth};
    }
  }

  std::vector<WiFiClass::ScannedNetwork> results;
  results.reserve(dedup.size());
  for (auto &kv : dedup) {
    results.push_back(std::move(kv.second));
  }
  std::sort(results.begin(), results.end(),
            [](const WiFiClass::ScannedNetwork &a, const WiFiClass::ScannedNetwork &b) { return a.rssi > b.rssi; });
  return results;
}

}  // namespace

void WiFiClass::pollStatusIfNeeded(bool force) {
  const unsigned long now = millis();
  {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!force && lastStatusPollMs_ != 0 && (now - lastStatusPollMs_) < 1500) {
      return;
    }
  }

  wl_status_t st = WL_DISCONNECTED;
  std::string ssid;
  std::string mac = "00:00:00:00:00:00";
  IPAddress ip{0, 0, 0, 0};
  std::array<uint8_t, 6> bssid{0, 0, 0, 0, 0, 0};
  int32_t rssi = -60;

  if (access("/usr/bin/wpa_cli", X_OK) == 0) {
    std::string raw = runCmdCapture("/usr/bin/wpa_cli -i wlan0 status 2>/dev/null");
    std::istringstream iss(raw);
    std::string line;
    bool completed = false;
    while (std::getline(iss, line)) {
      while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
      const size_t eq = line.find('=');
      if (eq == std::string::npos) continue;
      std::string key = line.substr(0, eq);
      std::string val = line.substr(eq + 1);
      if (key == "wpa_state") {
        completed = (val == "COMPLETED");
      } else if (key == "ssid") {
        ssid = val;
      } else if (key == "ip_address") {
        parseIpv4(val, ip);
      } else if (key == "address") {
        mac = val;
      } else if (key == "bssid") {
        parseMac(val, bssid);
      }
    }
    if (completed && ip == IPAddress(0, 0, 0, 0)) {
      std::string ifc = runCmdCapture("/sbin/ifconfig wlan0 2>/dev/null");
      const size_t pos = ifc.find("inet addr:");
      if (pos != std::string::npos) {
        parseIpv4(ifc.substr(pos + 10), ip);
      }
    }
    if (completed && ip != IPAddress(0, 0, 0, 0)) {
      st = WL_CONNECTED;
      std::string sig = runCmdCapture("/usr/bin/wpa_cli -i wlan0 signal_poll 2>/dev/null");
      const size_t rp = sig.find("RSSI=");
      if (rp != std::string::npos) {
        int v = std::atoi(sig.c_str() + rp + 5);
        if (v < 0 && v > -120) rssi = v;
      }
    } else if (connectInProgress_.load()) {
      st = WL_IDLE_STATUS;
    } else if (connectFailed_.load()) {
      st = WL_CONNECT_FAILED;
    }
  }

  std::lock_guard<std::mutex> lock(mtx_);
  cachedStatus_ = st;
  cachedSsid_ = ssid;
  cachedMac_ = mac;
  cachedIp_ = ip;
  cachedBssid_ = bssid;
  cachedRssi_ = rssi;
  lastStatusPollMs_ = millis();
  if (st == WL_CONNECTED) {
    currentMode_ = WIFI_STA;
    connectInProgress_.store(false);
    connectFailed_.store(false);
  }
}

wl_status_t WiFiClass::begin(const char *ssid, const char *pass) {
  currentMode_ = WIFI_STA;
  if (!ssid || !*ssid) {
    pollStatusIfNeeded(true);
    return status();
  }

  // Already connected to this exact SSID? Return immediately!
  pollStatusIfNeeded(true);
  {
    std::lock_guard<std::mutex> lock(mtx_);
    if (cachedStatus_ == WL_CONNECTED && cachedSsid_ == ssid) {
      return WL_CONNECTED;
    }
  }

  if (access("/usr/bin/wpa_cli", X_OK) != 0) {
    return WL_CONNECT_FAILED;
  }

  std::string targetSsid(ssid);
  std::string targetPass(pass ? pass : "");
  connectInProgress_.store(true);
  connectFailed_.store(false);

  std::thread([this, targetSsid, targetPass]() {
    ensureKindleWifiEnabled();

    // Look for an existing saved network with this SSID first
    int netId = -1;
    std::string listOut = runCmdCapture("/usr/bin/wpa_cli -i wlan0 list_networks 2>/dev/null");
    std::istringstream iss(listOut);
    std::string line;
    bool first = true;
    while (std::getline(iss, line)) {
      if (first) {
        first = false;
        continue;
      }
      size_t t1 = line.find('\t');
      if (t1 == std::string::npos) continue;
      size_t t2 = line.find('\t', t1 + 1);
      std::string idStr = line.substr(0, t1);
      std::string netSsid = stripBrackets(line.substr(t1 + 1, t2 == std::string::npos ? std::string::npos : t2 - t1 - 1));
      if (netSsid == targetSsid) {
        netId = std::atoi(idStr.c_str());
        break;
      }
    }

    if (netId < 0) {
      std::string addOut = runCmdCapture("/usr/bin/wpa_cli -i wlan0 add_network 2>/dev/null");
      char *endp = nullptr;
      long parsed = std::strtol(addOut.c_str(), &endp, 10);
      if (endp != addOut.c_str() && parsed >= 0) {
        netId = static_cast<int>(parsed);
      }
    }

    if (netId < 0) {
      connectInProgress_.store(false);
      connectFailed_.store(true);
      return;
    }

    // Set SSID and credentials
    std::string qSsid = shellSingleQuote(("\"" + targetSsid + "\"").c_str());
    std::string cmd = "/usr/bin/wpa_cli -i wlan0 set_network " + std::to_string(netId) + " ssid " + qSsid + " 2>/dev/null";
    runCmdCapture(cmd.c_str());

    if (!targetPass.empty()) {
      std::string qPass = shellSingleQuote(("\"" + targetPass + "\"").c_str());
      cmd = "/usr/bin/wpa_cli -i wlan0 set_network " + std::to_string(netId) + " psk " + qPass + " 2>/dev/null";
      runCmdCapture(cmd.c_str());
    } else if (listOut.find(targetSsid) == std::string::npos) {
      cmd = "/usr/bin/wpa_cli -i wlan0 set_network " + std::to_string(netId) + " key_mgmt NONE 2>/dev/null";
      runCmdCapture(cmd.c_str());
    }

    cmd = "/usr/bin/wpa_cli -i wlan0 enable_network " + std::to_string(netId) + " 2>/dev/null";
    runCmdCapture(cmd.c_str());
    cmd = "/usr/bin/wpa_cli -i wlan0 select_network " + std::to_string(netId) + " 2>/dev/null";
    runCmdCapture(cmd.c_str());
    runCmdCapture("/usr/bin/wpa_cli -i wlan0 save_config 2>/dev/null");

    // Wait up to 12s for association + DHCP
    for (int i = 0; i < 12; ++i) {
      std::this_thread::sleep_for(std::chrono::seconds(1));
      pollStatusIfNeeded(true);
      std::lock_guard<std::mutex> lock(mtx_);
      if (cachedStatus_ == WL_CONNECTED && cachedSsid_ == targetSsid) {
        connectInProgress_.store(false);
        return;
      }
    }
    connectInProgress_.store(false);
    connectFailed_.store(true);
  }).detach();

  return WL_IDLE_STATUS;
}

wl_status_t WiFiClass::status() {
  pollStatusIfNeeded(false);
  std::lock_guard<std::mutex> lock(mtx_);
  return cachedStatus_;
}

IPAddress WiFiClass::localIP() {
  pollStatusIfNeeded(false);
  std::lock_guard<std::mutex> lock(mtx_);
  return cachedIp_;
}

void WiFiClass::disconnect(bool wifioff, bool eraseap) {
  (void)wifioff;
  (void)eraseap;
  // On Kindle Voyage, let Linux wpa_supplicant + wifid manage the Wi-Fi link across
  // activity exits and suspend-to-RAM (ESP32 code calls disconnect(true) in enterDeepSleep()
  // and disconnect(false) when leaving WifiSelectionActivity).
}

void WiFiClass::mode(int mode) {
  currentMode_ = static_cast<wifi_mode_t>(mode);
  if (mode == WIFI_STA || mode == WIFI_AP_STA) {
    ensureKindleWifiEnabled();
  }
}

bool WiFiClass::softAP(const char *, const char *, int, int, int) {
  // Kindle Voyage uses infrastructure Wi-Fi (station mode) rather than ESP32 SoftAP.
  pollStatusIfNeeded(true);
  return status() == WL_CONNECTED;
}

bool WiFiClass::softAPdisconnect(bool) { return true; }

IPAddress WiFiClass::softAPIP() { return localIP(); }

String WiFiClass::macAddress() {
  pollStatusIfNeeded(false);
  std::lock_guard<std::mutex> lock(mtx_);
  return String(cachedMac_.c_str());
}

uint8_t *WiFiClass::macAddress(uint8_t *mac) {
  if (mac) {
    pollStatusIfNeeded(false);
    std::array<uint8_t, 6> parsed{0, 0, 0, 0, 0, 0};
    {
      std::lock_guard<std::mutex> lock(mtx_);
      parseMac(cachedMac_, parsed);
    }
    std::memcpy(mac, parsed.data(), 6);
  }
  return mac;
}

void WiFiClass::scanDelete() {
  std::lock_guard<std::mutex> lock(mtx_);
  scannedNetworks_.clear();
  scanResultCount_.store(0);
}

int WiFiClass::scanNetworks(bool async, bool, bool, uint32_t, uint8_t) {
  if (async) {
    if (scanInProgress_.exchange(true)) {
      return WIFI_SCAN_RUNNING;
    }
    scanResultCount_.store(WIFI_SCAN_RUNNING);
    std::thread([this]() {
      auto results = performWpaScan();
      const int count = static_cast<int>(results.size());
      {
        std::lock_guard<std::mutex> lock(mtx_);
        scannedNetworks_ = std::move(results);
      }
      scanResultCount_.store(count);
      scanInProgress_.store(false);
    }).detach();
    return WIFI_SCAN_RUNNING;
  }

  auto results = performWpaScan();
  const int count = static_cast<int>(results.size());
  {
    std::lock_guard<std::mutex> lock(mtx_);
    scannedNetworks_ = std::move(results);
  }
  scanResultCount_.store(count);
  return count;
}

int WiFiClass::scanComplete() {
  if (scanInProgress_.load()) return WIFI_SCAN_RUNNING;
  return scanResultCount_.load();
}

String WiFiClass::SSID() {
  pollStatusIfNeeded(false);
  std::lock_guard<std::mutex> lock(mtx_);
  return String(cachedSsid_.c_str());
}

String WiFiClass::SSID(int i) {
  std::lock_guard<std::mutex> lock(mtx_);
  if (i >= 0 && i < static_cast<int>(scannedNetworks_.size())) {
    return String(scannedNetworks_[i].ssid.c_str());
  }
  return String();
}

int WiFiClass::RSSI() {
  pollStatusIfNeeded(false);
  std::lock_guard<std::mutex> lock(mtx_);
  return cachedRssi_;
}

int WiFiClass::RSSI(int i) {
  std::lock_guard<std::mutex> lock(mtx_);
  if (i >= 0 && i < static_cast<int>(scannedNetworks_.size())) {
    return scannedNetworks_[i].rssi;
  }
  return 0;
}

int WiFiClass::encryptionType(int i) {
  std::lock_guard<std::mutex> lock(mtx_);
  if (i >= 0 && i < static_cast<int>(scannedNetworks_.size())) {
    return scannedNetworks_[i].auth;
  }
  return WIFI_AUTH_OPEN;
}

wifi_mode_t WiFiClass::getMode() { return currentMode_; }

uint8_t *WiFiClass::BSSID(uint8_t *bssid) {
  pollStatusIfNeeded(false);
  std::lock_guard<std::mutex> lock(mtx_);
  if (bssid) {
    std::memcpy(bssid, cachedBssid_.data(), 6);
    return bssid;
  }
  return cachedBssid_.data();
}

int32_t WiFiClass::channel() { return status() == WL_CONNECTED ? 6 : 0; }

String WiFiClass::getHostname() { return String("kindle-voyage"); }

namespace kindle_voyage::wifi {

bool isRadioEnabled() {
  if (access("/usr/bin/lipc-get-prop", X_OK) != 0) {
    return WiFi.status() == WL_CONNECTED;
  }
  const std::string wireless =
      stripBrackets(runCmdCapture("/usr/bin/lipc-get-prop com.lab126.cmd wirelessEnable 2>/dev/null"));
  if (wireless == "0") return false;
  const std::string wifid = stripBrackets(runCmdCapture("/usr/bin/lipc-get-prop com.lab126.wifid enable 2>/dev/null"));
  if (wifid == "0") return false;
  return true;
}

void setRadioEnabled(bool enabled) {
  if (access("/usr/bin/lipc-set-prop", X_OK) == 0) {
    if (enabled) {
      runCmdCapture("/usr/bin/lipc-set-prop -i com.lab126.cmd wirelessEnable 1 2>/dev/null");
      runCmdCapture("/usr/bin/lipc-set-prop -i com.lab126.wifid enable 1 2>/dev/null");
      if (access("/usr/bin/wpa_cli", X_OK) == 0) {
        runCmdCapture("/usr/bin/wpa_cli -i wlan0 reconnect 2>/dev/null");
      }
    } else {
      runCmdCapture("/usr/bin/lipc-set-prop -i com.lab126.cmd wirelessEnable 0 2>/dev/null");
      runCmdCapture("/usr/bin/lipc-set-prop -i com.lab126.wifid enable 0 2>/dev/null");
    }
  }
}

std::string radioStatusSummary() {
  if (!isRadioEnabled()) return "Off";
  if (WiFi.status() == WL_CONNECTED) {
    const String s = WiFi.SSID();
    if (s.length() > 0) {
      return std::string("On (") + s.c_str() + ")";
    }
  }
  return "On";
}

}  // namespace kindle_voyage::wifi

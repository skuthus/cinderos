#pragma once

#include <HalStorage.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unistd.h>

namespace kindle3::radio {

inline constexpr const char* kWifiConfigPath = "/.crosspoint/wifi_enabled.txt";

inline std::string runCmdCapture(const char* cmd) {
  std::string out;
  FILE* p = popen(cmd, "r");
  if (!p) return out;
  char buf[256];
  while (fgets(buf, sizeof(buf), p) != nullptr) {
    out += buf;
  }
  pclose(p);
  return out;
}

inline std::string trimOutput(std::string s) {
  while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' ' || s.back() == '\t')) s.pop_back();
  size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
  s = s.substr(i);
  if (s.size() >= 2 && s.front() == '[' && s.back() == ']') s = s.substr(1, s.size() - 2);
  return s;
}

inline bool& prefRef() {
  static bool enabled = false;  // Default Off (Airplane Mode) for maximum K3 battery life
  return enabled;
}

inline bool& prefLoadedRef() {
  static bool loaded = false;
  return loaded;
}

inline bool getSavedWifiPreference() {
  if (!prefLoadedRef()) {
    prefLoadedRef() = true;
    prefRef() = false;
    HalFile f;
    if (Storage.openFileForRead("K3RF", kWifiConfigPath, f)) {
      char buf[8] = {};
      const int n = f.read(reinterpret_cast<uint8_t*>(buf), sizeof(buf) - 1);
      f.close();
      if (n > 0) {
        prefRef() = (buf[0] == '1');
      }
    }
  }
  return prefRef();
}

inline void saveWifiPreference(bool enabled) {
  prefRef() = enabled;
  prefLoadedRef() = true;
  HalFile f;
  if (Storage.openFileForWrite("K3RF", kWifiConfigPath, f)) {
    const uint8_t v[2] = {static_cast<uint8_t>(enabled ? '1' : '0'), '\n'};
    f.write(v, sizeof(v));
    f.close();
  }
}

inline bool isRadioEnabled() {
  if (access("/usr/bin/lipc-get-prop", X_OK) != 0) {
    return getSavedWifiPreference();
  }
  const std::string wireless =
      trimOutput(runCmdCapture("/usr/bin/lipc-get-prop com.lab126.cmd wirelessEnable 2>/dev/null"));
  if (wireless == "0") return false;
  if (wireless == "1") return true;
  return getSavedWifiPreference();
}

inline void setRadioEnabled(bool enabled) {
  saveWifiPreference(enabled);
  if (access("/usr/bin/lipc-set-prop", X_OK) == 0) {
    if (enabled) {
      // In Slim Boot, pre-wifid & wifid are skipped at boot for fast startup and zero
      // idle radio draw; lazy-start them on demand if the user turns Wi-Fi On.
      runCmdCapture(
          "if ! pidof wifid >/dev/null 2>&1; then "
          "[ -x /etc/init.d/pre-wifid ] && /etc/init.d/pre-wifid start >/dev/null 2>&1; "
          "[ -x /etc/init.d/wifid ] && /etc/init.d/wifid start >/dev/null 2>&1; "
          "sleep 1; fi");
      runCmdCapture("/usr/bin/lipc-set-prop -i com.lab126.cmd wirelessEnable 1 2>/dev/null");
    } else {
      // Single clean LIPC call disables Wi-Fi (and 3G WAN if present) without blocking
      // on non-existent com.lab126.wan on Wi-Fi-only Kindle 3 (B008) units.
      runCmdCapture("/usr/bin/lipc-set-prop -i com.lab126.cmd wirelessEnable 0 2>/dev/null");
    }
  }
}

// Enforce saved wireless preference (defaults to Off / Airplane Mode) at startup.
inline void applySavedRadioPreference() {
  if (const char* applied = std::getenv("CROSSPOINT_K3_RADIO_APPLIED"); applied && applied[0] == '1') {
    return;  // launch.sh already applied saved radio state asynchronously
  }
  const bool wantOn = getSavedWifiPreference();
  if (access("/usr/bin/lipc-set-prop", X_OK) == 0 && !wantOn) {
    runCmdCapture("/usr/bin/lipc-set-prop -i com.lab126.cmd wirelessEnable 0 2>/dev/null");
  }
}

inline std::string radioStatusSummary() {
  if (!isRadioEnabled()) return "Off";
  if (access("/sbin/ifconfig", X_OK) == 0) {
    const std::string ifc = runCmdCapture("/sbin/ifconfig wlan0 2>/dev/null");
    const size_t pos = ifc.find("inet addr:");
    if (pos != std::string::npos) {
      size_t end = ifc.find_first_of(" \t\r\n", pos + 10);
      std::string ip = ifc.substr(pos + 10, end == std::string::npos ? std::string::npos : end - (pos + 10));
      if (!ip.empty() && ip != "0.0.0.0") {
        return "On (" + ip + ")";
      }
    }
  }
  return "On";
}

}  // namespace kindle3::radio

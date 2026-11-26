#pragma once
#include "NetworkClient.h"
#include "WString.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

using arduino_event_id_t = int;
using arduino_event_info_t = int;
inline constexpr arduino_event_id_t ARDUINO_EVENT_WIFI_STA_START = 0;
inline constexpr arduino_event_id_t ARDUINO_EVENT_WIFI_AP_START = 1;

using WiFiClient = NetworkClient;

enum wl_status_t {
  WL_IDLE_STATUS = 0,
  WL_NO_SSID_AVAIL = 1,
  WL_CONNECTED = 3,
  WL_CONNECT_FAILED = 4,
  WL_DISCONNECTED = 6
};

enum wifi_mode_t {
  WIFI_OFF = 0,
  WIFI_STA = 1,
  WIFI_AP = 2,
  WIFI_AP_STA = 3,
  WIFI_MODE_NULL = 0
};
enum wifi_auth_mode_t { WIFI_AUTH_OPEN = 0, WIFI_AUTH_WPA2_PSK = 3 };
enum wifi_scan_method_t { WIFI_FAST_SCAN = 0, WIFI_ALL_CHANNEL_SCAN };
enum wifi_sort_method_t {
  WIFI_CONNECT_AP_BY_SIGNAL = 0,
  WIFI_CONNECT_AP_BY_SECURITY
};

#define WIFI_MODE_STA WIFI_STA
#define WIFI_MODE_AP WIFI_AP

#define WIFI_SCAN_RUNNING -1
#define WIFI_SCAN_FAILED -2

class IPAddress {
  uint8_t bytes[4] = {0, 0, 0, 0};

public:
  IPAddress() {}
  IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) {
    bytes[0] = a;
    bytes[1] = b;
    bytes[2] = c;
    bytes[3] = d;
  }
  String toString() const {
    char buf[16];
    snprintf(buf, sizeof(buf), "%u.%u.%u.%u", bytes[0], bytes[1], bytes[2],
             bytes[3]);
    return String(buf);
  }
  uint8_t operator[](int i) const { return bytes[i % 4]; }
  uint8_t &operator[](int i) { return bytes[i % 4]; }
  bool operator==(const IPAddress &o) const {
    return memcmp(bytes, o.bytes, sizeof(bytes)) == 0;
  }
  bool operator!=(const IPAddress &o) const { return !(*this == o); }
};

// Real Linux / Kindle Voyage Wi-Fi HAL backed by wpa_cli (wlan0) + com.lab126.wifid.
class WiFiClass {
public:
  struct ScannedNetwork {
    std::string ssid;
    int32_t rssi = -70;
    wifi_auth_mode_t auth = WIFI_AUTH_WPA2_PSK;
  };

private:
  mutable std::mutex mtx_;
  wifi_mode_t currentMode_ = WIFI_STA;
  wl_status_t cachedStatus_ = WL_DISCONNECTED;
  std::string cachedSsid_;
  std::string cachedMac_ = "00:00:00:00:00:00";
  IPAddress cachedIp_{0, 0, 0, 0};
  int32_t cachedRssi_ = -60;
  std::array<uint8_t, 6> cachedBssid_{0, 0, 0, 0, 0, 0};
  unsigned long lastStatusPollMs_ = 0;

  std::vector<ScannedNetwork> scannedNetworks_;
  std::atomic<bool> scanInProgress_{false};
  std::atomic<int> scanResultCount_{0};
  std::atomic<bool> connectInProgress_{false};
  std::atomic<bool> connectFailed_{false};

  wifi_scan_method_t scanMethod_ = WIFI_FAST_SCAN;
  wifi_sort_method_t sortMethod_ = WIFI_CONNECT_AP_BY_SIGNAL;

  void pollStatusIfNeeded(bool force = false);

public:
  template <typename Callback>
  void onEvent(Callback &&, arduino_event_id_t) {}

  wl_status_t begin(const char *ssid = nullptr, const char *pass = nullptr);
  wl_status_t status();
  IPAddress localIP();
  void persistent(bool) {}
  void disconnect(bool wifioff = false, bool eraseap = false);
  void mode(int mode);
  bool softAP(const char *ssid, const char *pass = NULL, int channel = 1,
              int hidden = 0, int max_connection = 4);
  bool softAPdisconnect(bool wifioff = false);
  IPAddress softAPIP();

  String macAddress();
  uint8_t *macAddress(uint8_t *mac);

  void scanDelete();
  int scanNetworks(bool async = false, bool show_hidden = false,
                   bool passive = false, uint32_t max_ms_per_chan = 300,
                   uint8_t channel = 0);
  int scanComplete();
  String SSID();
  String SSID(int i);
  int RSSI();
  int RSSI(int i);
  int encryptionType(int i);
  void setHostname(const char *) {}
  wifi_mode_t getMode();
  void setSleep(bool) {}
  void setAutoReconnect(bool) {}
  void setScanMethod(wifi_scan_method_t method) { scanMethod_ = method; }
  void setSortMethod(wifi_sort_method_t method) { sortMethod_ = method; }
  uint8_t *BSSID(uint8_t *bssid = nullptr);
  int32_t channel();
  String getHostname();
  int softAPgetStationNum() { return 0; }
};

extern WiFiClass WiFi;

namespace kindle_voyage::wifi {
bool isRadioEnabled();
void setRadioEnabled(bool enabled);
std::string radioStatusSummary();
}  // namespace kindle_voyage::wifi

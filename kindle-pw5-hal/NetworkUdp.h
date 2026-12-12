#pragma once
#include <cstddef>
#include <cstdint>

#include <WiFi.h>

class NetworkUDP {
public:
  NetworkUDP() {}
  uint8_t begin(uint16_t) { return 1; }
  void stop() {}
  int beginPacket(const char *, uint16_t) { return 1; }
  int beginPacket(IPAddress, uint16_t) { return 1; }
  size_t write(const uint8_t *, size_t size) { return size; }
  int endPacket() { return 1; }
  int parsePacket() { return 0; }
  int read(unsigned char *, size_t) { return 0; }
  int read(char *buffer, size_t len) {
    return read(reinterpret_cast<unsigned char *>(buffer), len);
  }
  IPAddress remoteIP() { return IPAddress(); }
  uint16_t remotePort() { return 0; }
};

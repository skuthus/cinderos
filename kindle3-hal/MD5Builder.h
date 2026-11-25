#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "KindleCrypto.h"
#include "WString.h"

class MD5Builder {
 public:
  MD5Builder() { std::memset(digest_, 0, sizeof(digest_)); }

  void begin() { ctx_.init(); }

  void add(const uint8_t *data, size_t len) {
    if (data && len > 0) ctx_.update(data, len);
  }

  void add(const char *str) {
    if (str) add(reinterpret_cast<const uint8_t *>(str), std::strlen(str));
  }

  void calculate() { ctx_.final(digest_); }

  String toString() const {
    char hex[33];
    for (int i = 0; i < 16; i++) {
      std::snprintf(hex + i * 2, 3, "%02x", digest_[i]);
    }
    return String(hex);
  }

 private:
  kindle3::crypto::Md5Ctx ctx_{};
  uint8_t digest_[16];
};

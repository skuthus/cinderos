#pragma once

#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

namespace kindle3::device_name {

inline constexpr const char* kDefaultName = "Cinder";
inline constexpr size_t kMaxLength = 24;

namespace detail {

inline std::string filePath() {
  const char* env = std::getenv("CROSSPOINT_SIM_SD");
  std::string root = (env && *env) ? env : "/mnt/us";
  while (root.size() > 1 && root.back() == '/') root.pop_back();
  return root + "/.crosspoint/device_name.txt";
}

inline std::string trimAndClamp(const std::string& raw) {
  size_t start = 0;
  while (start < raw.size() && std::isspace(static_cast<unsigned char>(raw[start]))) ++start;
  size_t end = raw.size();
  while (end > start && std::isspace(static_cast<unsigned char>(raw[end - 1]))) --end;
  std::string out;
  out.reserve(std::min(end - start, kMaxLength));
  for (size_t i = start; i < end && out.size() < kMaxLength; ++i) {
    const unsigned char c = static_cast<unsigned char>(raw[i]);
    if (c >= 0x20 && c != 0x7F) out.push_back(static_cast<char>(c));
  }
  return out.empty() ? std::string(kDefaultName) : out;
}

inline std::string& cachedName() {
  static std::string name;
  return name;
}

inline bool& loadedFlag() {
  static bool loaded = false;
  return loaded;
}

}  // namespace detail

inline const std::string& get() {
  if (!detail::loadedFlag()) {
    detail::loadedFlag() = true;
    std::ifstream in(detail::filePath());
    std::string line;
    if (in && std::getline(in, line)) {
      detail::cachedName() = detail::trimAndClamp(line);
    } else {
      detail::cachedName() = kDefaultName;
    }
  }
  return detail::cachedName();
}

inline void set(const std::string& raw) {
  const std::string clean = detail::trimAndClamp(raw);
  detail::cachedName() = clean;
  detail::loadedFlag() = true;

  const std::string p = detail::filePath();
  const auto slash = p.rfind('/');
  if (slash != std::string::npos) {
    mkdir(p.substr(0, slash).c_str(), 0755);
  }
  if (FILE* f = std::fopen(p.c_str(), "wb")) {
    std::fprintf(f, "%s\n", clean.c_str());
    std::fflush(f);
    std::fclose(f);
  }
}

inline std::string hostnameSlug() {
  const std::string& name = get();
  std::string out;
  out.reserve(name.size());
  for (char c : name) {
    if (std::isalnum(static_cast<unsigned char>(c))) {
      out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    } else if ((c == ' ' || c == '-' || c == '_') && !out.empty() && out.back() != '-') {
      out.push_back('-');
    }
  }
  while (!out.empty() && out.back() == '-') out.pop_back();
  return out.empty() ? std::string("cinder") : out;
}

}  // namespace kindle3::device_name

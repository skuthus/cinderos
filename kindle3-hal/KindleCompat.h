#pragma once

#ifdef __cplusplus
#include <charconv>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>

#if defined(_LIBCPP_VERSION) && !defined(__cpp_lib_to_chars_floating_point)
namespace std {

inline from_chars_result from_chars(const char *first, const char *last, float &value,
                                    chars_format /*fmt*/ = chars_format::general) noexcept {
  if (!first || !last || first >= last) {
    return {first, errc::invalid_argument};
  }
  // std::from_chars rejects leading whitespace and leading '+'.
  const unsigned char c0 = static_cast<unsigned char>(*first);
  if (c0 == ' ' || c0 == '\t' || c0 == '\n' || c0 == '\r' || c0 == '+') {
    return {first, errc::invalid_argument};
  }
  char stackBuf[64];
  const size_t len = static_cast<size_t>(last - first);
  std::string heapBuf;
  const char *src = nullptr;
  if (len < sizeof(stackBuf)) {
    std::memcpy(stackBuf, first, len);
    stackBuf[len] = '\0';
    src = stackBuf;
  } else {
    heapBuf.assign(first, len);
    src = heapBuf.c_str();
  }
  errno = 0;
  char *endPtr = nullptr;
  const float parsed = std::strtof(src, &endPtr);
  if (endPtr == src) {
    return {first, errc::invalid_argument};
  }
  const char *resPtr = first + static_cast<ptrdiff_t>(endPtr - src);
  if (errno == ERANGE) {
    return {resPtr, errc::result_out_of_range};
  }
  value = parsed;
  return {resPtr, errc{}};
}

inline from_chars_result from_chars(const char *first, const char *last, double &value,
                                    chars_format /*fmt*/ = chars_format::general) noexcept {
  if (!first || !last || first >= last) {
    return {first, errc::invalid_argument};
  }
  const unsigned char c0 = static_cast<unsigned char>(*first);
  if (c0 == ' ' || c0 == '\t' || c0 == '\n' || c0 == '\r' || c0 == '+') {
    return {first, errc::invalid_argument};
  }
  char stackBuf[64];
  const size_t len = static_cast<size_t>(last - first);
  std::string heapBuf;
  const char *src = nullptr;
  if (len < sizeof(stackBuf)) {
    std::memcpy(stackBuf, first, len);
    stackBuf[len] = '\0';
    src = stackBuf;
  } else {
    heapBuf.assign(first, len);
    src = heapBuf.c_str();
  }
  errno = 0;
  char *endPtr = nullptr;
  const double parsed = std::strtod(src, &endPtr);
  if (endPtr == src) {
    return {first, errc::invalid_argument};
  }
  const char *resPtr = first + static_cast<ptrdiff_t>(endPtr - src);
  if (errno == ERANGE) {
    return {resPtr, errc::result_out_of_range};
  }
  value = parsed;
  return {resPtr, errc{}};
}

}  // namespace std
#endif
#endif

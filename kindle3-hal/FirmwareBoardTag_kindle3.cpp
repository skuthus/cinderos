#include "network/FirmwareBoardTag.h"

#include <cstring>

namespace board_tag {

namespace {
constexpr size_t MAGIC_LEN = sizeof("CROSSPOINT-BOARD-V1:") - 1;
}  // namespace

#ifdef KINDLE_DX_NATIVE
const char TAG[] = "CROSSPOINT-BOARD-V1:kindledx;";
#elif defined(KINDLE_PW5_NATIVE)
const char TAG[] = "CROSSPOINT-BOARD-V1:pw5;";
#elif defined(KINDLE_PW1_NATIVE)
const char TAG[] = "CROSSPOINT-BOARD-V1:pw1;";
#else
const char TAG[] = "CROSSPOINT-BOARD-V1:kindle3;";
#endif

const char *boardName() { return TAG + MAGIC_LEN; }
size_t boardNameLen() { return sizeof(TAG) - 1 - MAGIC_LEN - 1; }

void Scanner::feed(const uint8_t *data, size_t len) {
  if (mismatchFound) return;
  for (size_t i = 0; i < len; i++) {
    const char c = static_cast<char>(data[i]);
    if (capturing) {
      if (c == ';') {
        capturing = false;
        captured[nameLen] = '\0';
        if (nameLen != boardNameLen() || std::memcmp(captured, boardName(), nameLen) != 0) {
          mismatchFound = true;
          return;
        }
      } else if (nameLen < MAX_NAME && c > 0x20 && c < 0x7F) {
        captured[nameLen++] = c;
      } else {
        capturing = false;
      }
      continue;
    }
    if (c == TAG[magicMatched]) {
      if (++magicMatched == MAGIC_LEN) {
        magicMatched = 0;
        capturing = true;
        nameLen = 0;
      }
    } else {
      magicMatched = (c == TAG[0]) ? 1 : 0;
    }
  }
}

}  // namespace board_tag

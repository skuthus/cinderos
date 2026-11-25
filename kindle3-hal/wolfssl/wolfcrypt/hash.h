#pragma once

#include <wolfssl/wolfcrypt/aes.h>
#include "../../KindleCrypto.h"

inline int wc_Sha256Hash(const byte *data, word32 len, byte *out) {
  kindle3::crypto::sha256(data, len, out);
  return 0;
}

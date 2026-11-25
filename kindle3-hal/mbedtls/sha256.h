#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "../KindleCrypto.h"

struct mbedtls_sha256_context {
  std::vector<uint8_t> buf;
};

inline void mbedtls_sha256_init(mbedtls_sha256_context *ctx) {
  if (ctx) ctx->buf.clear();
}

inline int mbedtls_sha256_starts(mbedtls_sha256_context *ctx, int /*is224*/) {
  if (ctx) ctx->buf.clear();
  return 0;
}

inline int mbedtls_sha256_update(mbedtls_sha256_context *ctx, const unsigned char *input, size_t ilen) {
  if (ctx && input && ilen > 0) {
    ctx->buf.insert(ctx->buf.end(), input, input + ilen);
  }
  return 0;
}

inline int mbedtls_sha256_finish(mbedtls_sha256_context *ctx, unsigned char output[32]) {
  if (!output) return -1;
  if (ctx) {
    kindle3::crypto::sha256(ctx->buf.data(), ctx->buf.size(), output);
  } else {
    std::memset(output, 0, 32);
  }
  return 0;
}

inline void mbedtls_sha256_free(mbedtls_sha256_context *ctx) {
  if (ctx) ctx->buf.clear();
}

inline int mbedtls_sha256(const unsigned char *input, size_t ilen, unsigned char output[32], int /*is224*/) {
  if (!output) return -1;
  kindle3::crypto::sha256(input ? input : reinterpret_cast<const uint8_t *>(""), ilen, output);
  return 0;
}

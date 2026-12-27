#ifndef GAR_SHA256_H
#define GAR_SHA256_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    uint32_t state[8];
    uint64_t bitlen;
    unsigned char data[64];
    uint32_t datalen;
} gar_sha256_ctx;
void gar_sha256_init(gar_sha256_ctx *ctx);
void gar_sha256_update(gar_sha256_ctx *ctx, const unsigned char *data, size_t len);
void gar_sha256_final(gar_sha256_ctx *ctx, unsigned char hash[32]);
void gar_sha256(const unsigned char *data, size_t len, unsigned char out[32]);
#ifdef __cplusplus
}
#endif
#endif

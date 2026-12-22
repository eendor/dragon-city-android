#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void dc_sha256(const uint8_t* data, size_t len, uint8_t out[32]);
void dc_hmac_sha256(const uint8_t* key, size_t key_len,
                    const uint8_t* data, size_t data_len,
                    uint8_t out[32]);
void dc_hmac_sha256_hex(const uint8_t* key, size_t key_len,
                        const uint8_t* data, size_t data_len,
                        char out_hex[65]);

#ifdef __cplusplus
}
#endif

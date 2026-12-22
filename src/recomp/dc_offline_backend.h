#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Asset reader abstraction (backed by AAssetManager on Android, stdio on host). */
void dc_asset_set_root_dir(const char* dir);
#ifdef __ANDROID__
struct AAssetManager;
void dc_asset_set_android_manager(struct AAssetManager* mgr);
#endif
/* Allocates buffer via malloc; caller frees. Returns 1 on success, 0 if missing. */
int dc_asset_read(const char* rel_path, uint8_t** out_buf, size_t* out_len);

/* Initialize offline Dragon City backend (loads config, pvp, and save). */
int dc_offline_backend_init(const char* save_dir);
void dc_offline_backend_shutdown(void);

/* Load dc_base_bitmap_data.bin (or fallback) into malloc'd buffer. */
uint8_t* dc_load_base_bitmap_data(size_t expected_len);

/* Intercept URLRequest / Loader requests.
 * Returns 1 if handled (out_buf is malloc'd; caller frees unless *out_static == 1).
 * Returns 0 if URL is not an offline-backend endpoint or bundled asset.
 */
int dc_offline_route_request(const char* url,
                             const char* method,
                             const char* post_body,
                             size_t post_len,
                             uint8_t** out_buf,
                             size_t* out_len,
                             int* out_static);

/* Format signed payload "<hmac-sha256-hex>;<json>" using RGhXbiy4xEeDnSNX1oBG. */
char* dc_sign_packet_str(const char* json_str, size_t json_len, size_t* out_len);

#ifdef __cplusplus
}
#endif

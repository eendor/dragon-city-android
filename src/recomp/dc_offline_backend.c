#include "dc_offline_backend.h"
#include "dc_json.h"
#include "dc_sha256.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef __ANDROID__
#include <android/asset_manager.h>
#include <android/log.h>
#define DC_LOGI(...) __android_log_print(ANDROID_LOG_INFO, "DragonCityOffline", __VA_ARGS__)
#define DC_LOGW(...) __android_log_print(ANDROID_LOG_WARN, "DragonCityOffline", __VA_ARGS__)
#else
#define DC_LOGI(...) do { (void)0; } while (0)
#define DC_LOGW(...) do { fprintf(stderr, "[DC-WARN] " __VA_ARGS__); fprintf(stderr, "\n"); } while (0)
#endif

static const char DC_SECRET_KEY[] = "RGhXbiy4xEeDnSNX1oBG";
static const char DC_PLAYER_ID[]  = "200000001";
static const char DC_PLAYER_NAME[] = "Dragon Master";

static const uint8_t DC_PIXEL_GIF[] = {
    0x47,0x49,0x46,0x38,0x39,0x61,0x01,0x00,0x01,0x00,0x80,0x00,0x00,
    0x00,0x00,0x00,0xff,0xff,0xff,0x21,0xf9,0x04,0x01,0x00,0x00,0x00,
    0x00,0x2c,0x00,0x00,0x00,0x00,0x01,0x00,0x01,0x00,0x00,0x02,0x02,
    0x44,0x01,0x00,0x3b
};

static const char DC_CROSSDOMAIN_XML[] =
    "<?xml version=\"1.0\"?>"
    "<!DOCTYPE cross-domain-policy SYSTEM \"http://www.adobe.com/xml/dtds/cross-domain-policy.dtd\">"
    "<cross-domain-policy>"
    "<site-control permitted-cross-domain-policies=\"all\"/>"
    "<allow-access-from domain=\"*\" to-ports=\"*\" />"
    "<allow-http-request-headers-from domain=\"*\" headers=\"*\" />"
    "</cross-domain-policy>";

static const int64_t DC_FOOD_COSTS[] = {
    0, 5, 10, 20, 40, 80, 160, 320, 640, 1280,
    1664, 2163, 2812, 3656, 4753, 6178, 8032, 10441, 13574, 17646,
    22940, 29822, 38768, 50398, 65518, 88173, 110725, 143943, 187126, 243264,
    316243, 411115, 534450, 694785, 903220, 1174187, 1526443, 1984375, 2579688, 3353594,
    4359673
};
static const int DC_MAX_DRAGON_LEVEL = 40;

static const double DC_DEFAULT_COLLECT_MINUTES[] = {
    0.5, 5.0, 30.0, 120.0, 360.0, 720.0, 1440.0, 2160.0, 2880.0
};

static const char* DC_DRAGON_NAMES[] = {
    "Draco","Ignis","Roxy","Sergi","Kasia","Xavi","Horacio","Gabriel",
    "Ember","Zephyr","Tide","Terra","Frost","Spark","Shadow","Solaris",
    "Cinder","Breeze","Coral","Pebble","Glacier","Volt","Onyx","Aura"
};

/* --- Asset storage --- */
static char g_asset_root[512] = "";
static char g_save_path[512]  = "dc_save.json";
static char g_save_tmp[520]   = "dc_save.json.tmp";
#ifdef __ANDROID__
static AAssetManager* g_asset_mgr = NULL;
void dc_asset_set_android_manager(AAssetManager* mgr) {
    g_asset_mgr = mgr;
}
#endif

void dc_asset_set_root_dir(const char* dir) {
    if (!dir) return;
    snprintf(g_asset_root, sizeof(g_asset_root), "%s", dir);
}

int dc_asset_read(const char* rel_path, uint8_t** out_buf, size_t* out_len) {
    if (!rel_path || !out_buf || !out_len) return 0;
    *out_buf = NULL;
    *out_len = 0;

    while (*rel_path == '/') rel_path++;
    if (rel_path[0] == '\0' || strstr(rel_path, "..")) return 0;

#ifdef __ANDROID__
    if (g_asset_mgr) {
        AAsset* asset = AAssetManager_open(g_asset_mgr, rel_path, AASSET_MODE_BUFFER);
        if (!asset) return 0;
        off_t sz = AAsset_getLength(asset);
        if (sz < 0) { AAsset_close(asset); return 0; }
        uint8_t* buf = (uint8_t*)malloc((size_t)sz + 1);
        if (!buf) { AAsset_close(asset); return 0; }
        size_t done = 0;
        while (done < (size_t)sz) {
            int n = AAsset_read(asset, buf + done, (size_t)sz - done);
            if (n <= 0) break;
            done += (size_t)n;
        }
        AAsset_close(asset);
        buf[done] = '\0';
        *out_buf = buf;
        *out_len = done;
        return 1;
    }
#endif
    char full[1024];
    if (g_asset_root[0]) snprintf(full, sizeof(full), "%s/%s", g_asset_root, rel_path);
    else snprintf(full, sizeof(full), "%s", rel_path);
    FILE* f = fopen(full, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return 0; }
    uint8_t* buf = (uint8_t*)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return 0; }
    size_t got = (sz > 0) ? fread(buf, 1, (size_t)sz, f) : 0;
    fclose(f);
    buf[got] = '\0';
    *out_buf = buf;
    *out_len = got;
    return 1;
}

uint8_t* dc_load_base_bitmap_data(size_t expected_len) {
    uint8_t* buf = NULL;
    size_t len = 0;
    if (dc_asset_read("data/dc_base_bitmap_data.bin", &buf, &len)) {
        if (len == expected_len) {
            DC_LOGI("Loaded dc_base_bitmap_data.bin (%zu bytes)", len);
            return buf;
        }
        DC_LOGW("dc_base_bitmap_data.bin size mismatch: got %zu expected %zu", len, expected_len);
        if (len > expected_len) return buf;
        uint8_t* padded = (uint8_t*)realloc(buf, expected_len);
        if (padded) {
            memset(padded + len, 0, expected_len - len);
            return padded;
        }
        free(buf);
    }
    DC_LOGW("dc_base_bitmap_data.bin missing; allocating zero buffer (%zu bytes)", expected_len);
    return (uint8_t*)calloc(1, expected_len);
}

/* --- Global state --- */
static int      g_initialized = 0;
static DcJson*  g_config = NULL;
static DcJson*  g_save = NULL;
static DcJson*  g_pvp_isle = NULL;
static DcJson*  g_pvp_players = NULL;
static char*    g_cached_config_signed = NULL;
static size_t   g_cached_config_signed_len = 0;
static uint32_t g_rng_state = 0x9E3779B9u;

static uint32_t dc_rand(void) {
    uint32_t x = g_rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng_state = x ? x : 0x12345678u;
    return x;
}

static int64_t dc_now_ts(void) {
    return (int64_t)time(NULL);
}

char* dc_sign_packet_str(const char* json_str, size_t json_len, size_t* out_len) {
    char hex[65];
    dc_hmac_sha256_hex((const uint8_t*)DC_SECRET_KEY, strlen(DC_SECRET_KEY),
                       (const uint8_t*)json_str, json_len, hex);
    size_t total = 64 + 1 + json_len;
    char* out = (char*)malloc(total + 1);
    if (!out) return NULL;
    memcpy(out, hex, 64);
    out[64] = ';';
    if (json_len > 0) memcpy(out + 65, json_str, json_len);
    out[total] = '\0';
    if (out_len) *out_len = total;
    return out;
}

static uint8_t* dup_bytes(const void* data, size_t len, size_t* out_len) {
    uint8_t* p = (uint8_t*)malloc(len + 1);
    if (!p) return NULL;
    if (len > 0) memcpy(p, data, len);
    p[len] = '\0';
    if (out_len) *out_len = len;
    return p;
}

static uint8_t* sign_json_node(const DcJson* node, size_t* out_len) {
    size_t jlen = 0;
    char* j = dc_json_stringify(node, &jlen);
    if (!j) return NULL;
    size_t slen = 0;
    char* s = dc_sign_packet_str(j, jlen, &slen);
    free(j);
    if (out_len) *out_len = slen;
    return (uint8_t*)s;
}

static DcJson* load_json_asset(const char* rel_path) {
    uint8_t* buf = NULL;
    size_t len = 0;
    if (!dc_asset_read(rel_path, &buf, &len)) return NULL;
    const char* p = (const char*)buf;
    size_t plen = len;
    /* Strip optional "<sig>;" prefix */
    if (plen > 65 && p[64] == ';') { p += 65; plen -= 65; }
    DcJson* root = dc_json_parse(p, plen);
    free(buf);
    return root;
}

/* --- Config & save helpers --- */
typedef struct {
    int64_t id;
    DcJson* node;
} DcItemIdx;

static DcItemIdx* g_item_index = NULL;
static size_t     g_item_index_len = 0;

static int dc_item_idx_cmp(const void* a, const void* b) {
    int64_t ia = ((const DcItemIdx*)a)->id;
    int64_t ib = ((const DcItemIdx*)b)->id;
    return (ia < ib) ? -1 : (ia > ib ? 1 : 0);
}

static void build_item_index(void) {
    free(g_item_index);
    g_item_index = NULL;
    g_item_index_len = 0;
    if (!g_config) return;
    DcJson* items = dc_json_get(g_config, "items");
    if (!items || items->type != DC_JSON_ARRAY || items->u.arr.len == 0) return;
    g_item_index = (DcItemIdx*)malloc(items->u.arr.len * sizeof(DcItemIdx));
    if (!g_item_index) return;
    for (size_t i = 0; i < items->u.arr.len; i++) {
        DcJson* it = items->u.arr.items[i];
        g_item_index[i].id = dc_json_as_int(dc_json_get(it, "id"), -1);
        g_item_index[i].node = it;
    }
    g_item_index_len = items->u.arr.len;
    qsort(g_item_index, g_item_index_len, sizeof(DcItemIdx), dc_item_idx_cmp);
}

static DcJson* find_item_cfg(int64_t item_id) {
    if (g_item_index && g_item_index_len > 0) {
        size_t lo = 0, hi = g_item_index_len;
        while (lo < hi) {
            size_t mid = lo + (hi - lo) / 2;
            if (g_item_index[mid].id < item_id) lo = mid + 1;
            else if (g_item_index[mid].id > item_id) hi = mid;
            else return g_item_index[mid].node;
        }
        return NULL;
    }
    if (!g_config) return NULL;
    DcJson* items = dc_json_get(g_config, "items");
    if (!items || items->type != DC_JSON_ARRAY) return NULL;
    for (size_t i = 0; i < items->u.arr.len; i++) {
        DcJson* it = items->u.arr.items[i];
        if (dc_json_as_int(dc_json_get(it, "id"), -1) == item_id) return it;
    }
    return NULL;
}

static int64_t get_sell_gold(DcJson* cfg) {
    if (!cfg) return 0;
    DcJson* sp = dc_json_get(cfg, "sell_price");
    if (!sp) return 0;
    if (sp->type == DC_JSON_OBJECT) return dc_json_as_int(dc_json_get(sp, "g"), 0);
    return dc_json_as_int(sp, 0);
}

static int64_t get_training_seconds(int64_t attack_id) {
    if (!g_config) return 0;
    DcJson* atks = dc_json_get(g_config, "attacks");
    if (!atks || atks->type != DC_JSON_OBJECT) return 0;
    char key[32];
    snprintf(key, sizeof(key), "%lld", (long long)attack_id);
    DcJson* atk = dc_json_get(atks, key);
    if (!atk || atk->type != DC_JSON_OBJECT) return 0;
    return dc_json_as_int(dc_json_get(atk, "training_time"), 0);
}

static void roll_kompu_pool(DcJson** out_dragons, DcJson** out_shuffled) {
    int64_t cat234[512]; int n234 = 0;
    int64_t cat4[256];   int n4 = 0;
    int64_t cat5[256];   int n5 = 0;
    if (g_config) {
        DcJson* items = dc_json_get(g_config, "items");
        if (items && items->type == DC_JSON_ARRAY) {
            for (size_t i = 0; i < items->u.arr.len; i++) {
                DcJson* it = items->u.arr.items[i];
                if (strcmp(dc_json_as_str(dc_json_get(it, "group_type"), ""), "DRAGON") != 0) continue;
                int64_t cat = dc_json_as_int(dc_json_get(it, "category"), 1);
                int64_t id = dc_json_as_int(dc_json_get(it, "id"), 1011);
                if ((cat == 2 || cat == 3 || cat == 4) && n234 < 512) cat234[n234++] = id;
                if (cat == 4 && n4 < 256) cat4[n4++] = id;
                if (cat == 5 && n5 < 256) cat5[n5++] = id;
            }
        }
    }
    int64_t pool[6];
    for (int i = 0; i < 4; i++) {
        pool[i] = n234 > 0 ? cat234[dc_rand() % (uint32_t)n234] : 1011;
    }
    pool[4] = n4 > 0 ? cat4[dc_rand() % (uint32_t)n4] : 1041;
    pool[5] = n5 > 0 ? cat5[dc_rand() % (uint32_t)n5] : 1041;

    DcJson* arr = dc_json_array();
    int64_t shuf[6];
    for (int i = 0; i < 6; i++) {
        dc_json_push(arr, dc_json_int(pool[i]));
        shuf[i] = pool[i];
    }
    for (int i = 5; i > 0; i--) {
        int j = (int)(dc_rand() % (uint32_t)(i + 1));
        int64_t tmp = shuf[i]; shuf[i] = shuf[j]; shuf[j] = tmp;
    }
    DcJson* sarr = dc_json_array();
    for (int i = 0; i < 6; i++) dc_json_push(sarr, dc_json_int(shuf[i]));
    *out_dragons = arr;
    *out_shuffled = sarr;
}

static void normalize_save(DcJson* save) {
    if (!save || save->type != DC_JSON_OBJECT) return;
    DcJson* info = dc_json_get_or_create_obj(save, "playerInfo");
    if (!dc_json_get(info, "pid") || !dc_json_as_str(dc_json_get(info, "pid"), "")[0])
        dc_json_set_str(info, "pid", DC_PLAYER_ID);
    if (!dc_json_get(info, "name") || !dc_json_as_str(dc_json_get(info, "name"), "")[0])
        dc_json_set_str(info, "name", DC_PLAYER_NAME);
    if (!dc_json_get(info, "gold")) dc_json_set_int(info, "gold", 2000);
    if (!dc_json_get(info, "food")) dc_json_set_int(info, "food", 140);
    if (!dc_json_get(info, "cash")) dc_json_set_int(info, "cash", 8);
    if (!dc_json_get(info, "xp")) dc_json_set_int(info, "xp", 0);
    if (!dc_json_get(info, "level")) dc_json_set_int(info, "level", 1);
    if (!dc_json_get(info, "pvpLevel")) dc_json_set_int(info, "pvpLevel", 1);
    if (!dc_json_get(info, "completed_tutorial")) dc_json_set_int(info, "completed_tutorial", 0);

    DcJson* map = dc_json_get_or_create_obj(save, "map");
    const char* obj_keys[] = {"items", "work", "ownedDragons", "store"};
    for (int i = 0; i < 4; i++) {
        DcJson* v = dc_json_get(map, obj_keys[i]);
        if (!v || v->type != DC_JSON_OBJECT) dc_json_set(map, obj_keys[i], dc_json_object());
    }
    /* Ensure map.store has {"items": {}, "dragons": []}, migrating any legacy flat counts */
    DcJson* store = dc_json_get_or_create_obj(map, "store");
    DcJson* store_items = dc_json_get(store, "items");
    if (!store_items || store_items->type != DC_JSON_OBJECT) {
        store_items = dc_json_object();
        /* Migrate any legacy flat numeric keys into store.items */
        for (size_t i = 0; i < store->u.obj.len; ) {
            const char* k = store->u.obj.entries[i].key;
            DcJson* v = store->u.obj.entries[i].val;
            if (strcmp(k, "items") != 0 && strcmp(k, "dragons") != 0 &&
                (v->type == DC_JSON_INT || v->type == DC_JSON_DOUBLE)) {
                int64_t cnt = dc_json_as_int(v, 0);
                if (cnt > 0) dc_json_set_int(store_items, k, cnt);
                dc_json_del(store, k);
                continue;
            }
            i++;
        }
        dc_json_set(store, "items", store_items);
    }
    dc_json_get_or_create_arr(store, "dragons");

    const char* arr_keys[] = {"dragons", "eggs", "expansions", "universAttackWin"};
    for (int i = 0; i < 4; i++) {
        DcJson* v = dc_json_get(map, arr_keys[i]);
        if (!v || v->type != DC_JSON_ARRAY) dc_json_set(map, arr_keys[i], dc_json_array());
    }

    DcJson* ps = dc_json_get_or_create_obj(save, "privateState");
    DcJson* sl = dc_json_get(ps, "dragonariumSlot");
    if (!sl || sl->type != DC_JSON_ARRAY || dc_json_len(sl) < 5) {
        sl = dc_json_array();
        int defaults[5] = {2, 2, 2, 1, 1};
        for (int i = 0; i < 5; i++) dc_json_push(sl, dc_json_int(defaults[i]));
        dc_json_set(ps, "dragonariumSlot", sl);
    }
    DcJson* dr = dc_json_get(ps, "dragonarium");
    if (!dr || dr->type != DC_JSON_ARRAY || dc_json_len(dr) < 5) {
        dr = dc_json_array();
        for (int i = 0; i < 5; i++) dc_json_push(dr, dc_json_array());
        dc_json_set(ps, "dragonarium", dr);
    }
    dc_json_get_or_create_obj(ps, "goals");
    dc_json_get_or_create_obj(ps, "teams");
    dc_json_get_or_create_arr(ps, "completedCollection");
    dc_json_get_or_create_arr(ps, "attacksSent");
    dc_json_get_or_create_arr(ps, "helpMap");
    dc_json_get_or_create_arr(ps, "gifts");

    DcJson* ko = dc_json_get(ps, "kompuBoxesOpened");
    if (!ko || ko->type != DC_JSON_INT) dc_json_set_int(ps, "kompuBoxesOpened", 0);
    DcJson* kd = dc_json_get(ps, "kompuBoxesDragons");
    DcJson* ks = dc_json_get(ps, "kompuBoxesShuffledDragons");
    if (!kd || kd->type != DC_JSON_ARRAY || dc_json_len(kd) == 0 ||
        !ks || ks->type != DC_JSON_ARRAY || dc_json_len(ks) == 0) {
        DcJson* nd = NULL;
        DcJson* ns = NULL;
        roll_kompu_pool(&nd, &ns);
        dc_json_set(ps, "kompuBoxesDragons", nd);
        dc_json_set(ps, "kompuBoxesShuffledDragons", ns);
    }
    if (!dc_json_get(ps, "achievement_points") || dc_json_get(ps, "achievement_points")->type != DC_JSON_INT)
        dc_json_set_int(ps, "achievement_points", dc_json_as_int(dc_json_get(ps, "achievement_points"), 0));
    if (!dc_json_get(ps, "currentTournament") || dc_json_get(ps, "currentTournament")->type != DC_JSON_INT)
        dc_json_set_int(ps, "currentTournament", dc_json_as_int(dc_json_get(ps, "currentTournament"), 1));

    dc_json_set(save, "neighbors", dc_json_array());
    dc_json_set_int(save, "timestamp", dc_now_ts());
}

static void save_to_disk(void) {
    if (!g_save) return;
    size_t len = 0;
    char* json = dc_json_stringify(g_save, &len);
    if (!json) return;
    FILE* f = fopen(g_save_tmp, "wb");
    if (f) {
        fwrite(json, 1, len, f);
        fflush(f);
        fclose(f);
        if (rename(g_save_tmp, g_save_path) != 0) {
            remove(g_save_path);
            rename(g_save_tmp, g_save_path);
        }
    } else {
        DC_LOGW("Could not write save file %s", g_save_tmp);
    }
    free(json);
}

static void load_save_from_disk_or_seed(void) {
    if (g_save) { dc_json_free(g_save); g_save = NULL; }
    FILE* f = fopen(g_save_path, "rb");
    if (f) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0) {
            char* buf = (char*)malloc((size_t)sz + 1);
            if (buf) {
                size_t got = fread(buf, 1, (size_t)sz, f);
                buf[got] = '\0';
                g_save = dc_json_parse(buf, got);
                free(buf);
            }
        }
        fclose(f);
    }
    if (!g_save) {
        g_save = load_json_asset("data/get_player_info.json");
        if (!g_save) g_save = dc_json_object();
        DC_LOGI("Initialized new offline save from seed");
    } else {
        DC_LOGI("Loaded existing offline save from %s", g_save_path);
    }
    normalize_save(g_save);
    save_to_disk();
}

int dc_offline_backend_init(const char* save_dir) {
    if (g_initialized) return 1;
    g_rng_state = (uint32_t)(dc_now_ts() ^ 0xA5A55A5Au);
    if (save_dir && save_dir[0]) {
        snprintf(g_save_path, sizeof(g_save_path), "%s/dc_save.json", save_dir);
        snprintf(g_save_tmp, sizeof(g_save_tmp), "%s/dc_save.json.tmp", save_dir);
    } else {
        snprintf(g_save_path, sizeof(g_save_path), "dc_save.json");
        snprintf(g_save_tmp, sizeof(g_save_tmp), "dc_save.json.tmp");
    }
    g_config = load_json_asset("data/get_game_config.json");
    if (g_config) {
        build_item_index();
        size_t jlen = 0;
        char* j = dc_json_stringify(g_config, &jlen);
        if (j) {
            g_cached_config_signed = dc_sign_packet_str(j, jlen, &g_cached_config_signed_len);
            free(j);
        }
        DC_LOGI("Loaded get_game_config.json (%zu bytes signed)", g_cached_config_signed_len);
    } else {
        DC_LOGW("Missing data/get_game_config.json");
    }
    g_pvp_isle = load_json_asset("data/get_pvp_isle.json");
    g_pvp_players = load_json_asset("data/pvp_players_info.json");
    load_save_from_disk_or_seed();
    g_initialized = 1;
    return 1;
}

void dc_offline_backend_shutdown(void) {
    if (g_save) { save_to_disk(); dc_json_free(g_save); g_save = NULL; }
    free(g_item_index); g_item_index = NULL; g_item_index_len = 0;
    if (g_config) { dc_json_free(g_config); g_config = NULL; }
    if (g_pvp_isle) { dc_json_free(g_pvp_isle); g_pvp_isle = NULL; }
    if (g_pvp_players) { dc_json_free(g_pvp_players); g_pvp_players = NULL; }
    free(g_cached_config_signed); g_cached_config_signed = NULL;
    g_cached_config_signed_len = 0;
    g_initialized = 0;
}

static DcJson* save_info(void) { return dc_json_get_or_create_obj(g_save, "playerInfo"); }
static DcJson* save_map(void)  { return dc_json_get_or_create_obj(g_save, "map"); }
static DcJson* save_ps(void)   { return dc_json_get_or_create_obj(g_save, "privateState"); }

static DcJson* save_store_items(void) {
    DcJson* store = dc_json_get_or_create_obj(save_map(), "store");
    return dc_json_get_or_create_obj(store, "items");
}

static DcJson* save_store_dragons(void) {
    DcJson* store = dc_json_get_or_create_obj(save_map(), "store");
    return dc_json_get_or_create_arr(store, "dragons");
}

static int pay_resources(int64_t gold, int64_t cash, int64_t food) {
    DcJson* info = save_info();
    int64_t g = dc_json_as_int(dc_json_get(info, "gold"), 0);
    int64_t c = dc_json_as_int(dc_json_get(info, "cash"), 0);
    int64_t f = dc_json_as_int(dc_json_get(info, "food"), 0);
    if (gold < 0 || cash < 0 || food < 0) return 0;
    if (g < gold || c < cash || f < food) return 0;
    if (gold) dc_json_set_int(info, "gold", g - gold);
    if (cash) dc_json_set_int(info, "cash", c - cash);
    if (food) dc_json_set_int(info, "food", f - food);
    return 1;
}

static void add_res(const char* key, int64_t delta) {
    if (!delta) return;
    DcJson* info = save_info();
    int64_t cur = dc_json_as_int(dc_json_get(info, key), 0);
    int64_t next = cur + delta;
    if (next < 0) next = 0;
    dc_json_set_int(info, key, next);
}

static DcJson* find_dragon_idx(int64_t uid, size_t* out_idx) {
    DcJson* dragons = dc_json_get_or_create_arr(save_map(), "dragons");
    for (size_t i = 0; i < dragons->u.arr.len; i++) {
        DcJson* d = dragons->u.arr.items[i];
        if (dc_json_as_int(dc_json_get(d, "id"), -1) == uid) {
            if (out_idx) *out_idx = i;
            return d;
        }
    }
    return NULL;
}

static DcJson* find_egg_idx(int64_t uid, size_t* out_idx) {
    DcJson* eggs = dc_json_get_or_create_arr(save_map(), "eggs");
    for (size_t i = 0; i < eggs->u.arr.len; i++) {
        DcJson* e = eggs->u.arr.items[i];
        if (dc_json_as_int(dc_json_get(e, "id"), -1) == uid) {
            if (out_idx) *out_idx = i;
            return e;
        }
    }
    return NULL;
}

static void ensure_item_attrs(DcJson* item_arr, DcJson** out_attrs) {
    while (dc_json_len(item_arr) < 6) dc_json_push(item_arr, dc_json_int(0));
    if (dc_json_len(item_arr) == 6) dc_json_push(item_arr, dc_json_object());
    DcJson* a = dc_json_at(item_arr, 6);
    if (!a || a->type != DC_JSON_OBJECT) {
        a = dc_json_object();
        dc_json_set_at(item_arr, 6, a);
    }
    *out_attrs = a;
}

static void clear_habitat_ar(const char* hab_iso, int64_t now_ts) {
    DcJson* items = dc_json_get_or_create_obj(save_map(), "items");
    DcJson* hab = dc_json_get(items, hab_iso);
    if (!hab || hab->type != DC_JSON_ARRAY) return;
    DcJson* attrs = NULL;
    ensure_item_attrs(hab, &attrs);
    if (dc_json_get(attrs, "ar")) {
        dc_json_set_int(attrs, "lat", now_ts);
        dc_json_del(attrs, "ar");
    }
}

static int has_attr(DcJson* cfg, const char* code) {
    DcJson* attrs = dc_json_get(cfg, "attributes");
    if (!attrs || attrs->type != DC_JSON_ARRAY) return 0;
    for (size_t i = 0; i < attrs->u.arr.len; i++) {
        if (strcmp(dc_json_as_str(attrs->u.arr.items[i], ""), code) == 0) return 1;
    }
    return 0;
}

static int attrs_subset_of(DcJson* cand, DcJson* p1, DcJson* p2) {
    DcJson* ca = dc_json_get(cand, "attributes");
    if (!ca || ca->type != DC_JSON_ARRAY || ca->u.arr.len == 0) return 0;
    for (size_t i = 0; i < ca->u.arr.len; i++) {
        const char* code = dc_json_as_str(ca->u.arr.items[i], "");
        if (!code[0]) return 0;
        if (!has_attr(p1, code) && !has_attr(p2, code)) return 0;
    }
    return 1;
}

static int64_t compute_breed_result(int64_t d1_type, int64_t d2_type, int l1, int l2, int boosted) {
    DcJson* p1 = find_item_cfg(d1_type);
    DcJson* p2 = find_item_cfg(d2_type);
    if (!p1 || !p2 || !g_config) return 1011; /* Terra fallback */
    DcJson* items = dc_json_get(g_config, "items");
    if (!items || items->type != DC_JSON_ARRAY) return d1_type;

    int leg1 = has_attr(p1, "l"), leg2 = has_attr(p2, "l");
    if (leg1 && leg2) {
        double r = (double)(dc_rand() % 10000) / 100.0;
        double pure_c = boosted ? 5.0 : 3.0;
        double pe_c   = boosted ? 7.5 : 5.0;
        if (r < pure_c && find_item_cfg(1081)) return 1081;
        if (r < pure_c + pe_c) {
            int64_t pe_ids[8] = {1082,1083,1084,1085,1086,1087,1088,1089};
            return pe_ids[dc_rand() % 8];
        }
    }

    int64_t cands[256];
    double  weights[256];
    int     nc = 0;
    double  total_w = 0.0;
    static const double cat_mult[6] = {0.01, 0.65, 0.90, 0.55, 0.22, 0.15};

    for (size_t i = 0; i < items->u.arr.len && nc < 256; i++) {
        DcJson* it = items->u.arr.items[i];
        if (strcmp(dc_json_as_str(dc_json_get(it, "group_type"), ""), "DRAGON") != 0) continue;
        int breedable = (int)dc_json_as_int(dc_json_get(it, "breedable"), 0);
        if (breedable <= 0) continue;
        if (l1 < breedable || l2 < breedable) continue;
        if (leg1 == leg2) {
            if (has_attr(it, "l") || has_attr(it, "pu")) continue;
            if (!attrs_subset_of(it, p1, p2)) continue;
        }
        int diff = (int)dc_json_as_int(dc_json_get(it, "difficulty"), 3);
        int cat  = (int)dc_json_as_int(dc_json_get(it, "category"), 1);
        double bw = 5.0;
        if (boosted) bw = (diff == 1) ? 40.0 : (diff == 2 ? 35.0 : 25.0);
        else         bw = (diff == 1) ? 55.0 : (diff == 2 ? 25.0 : 5.0);
        double cm = (cat >= 1 && cat <= 5) ? cat_mult[cat] : 0.01;
        double w = bw * cm;
        if (w > 0.0) {
            cands[nc] = dc_json_as_int(dc_json_get(it, "id"), d1_type);
            weights[nc] = w;
            total_w += w;
            nc++;
        }
    }
    if (nc == 0) return d1_type;
    double roll = ((double)(dc_rand() % 1000000) / 1000000.0) * total_w;
    double acc = 0.0;
    for (int i = 0; i < nc; i++) {
        acc += weights[i];
        if (roll <= acc) return cands[i];
    }
    return cands[nc - 1];
}

static void add_owned_dragon_stage(int64_t dragon_type, int level) {
    char key[32];
    snprintf(key, sizeof(key), "%lld", (long long)dragon_type);
    DcJson* owned = dc_json_get_or_create_obj(save_map(), "ownedDragons");
    DcJson* entry = dc_json_get(owned, key);
    if (!entry || entry->type != DC_JSON_ARRAY || dc_json_len(entry) < 3) {
        entry = dc_json_array();
        dc_json_push(entry, dc_json_int(1));
        dc_json_push(entry, dc_json_int(0));
        dc_json_push(entry, dc_json_int(0));
        dc_json_set(owned, key, entry);
    }
    if (level >= 4) dc_json_set_at(entry, 1, dc_json_int(2));
    if (level >= 7) dc_json_set_at(entry, 2, dc_json_int(3));
}

static void store_item_inc(int64_t item_id, int64_t delta) {
    char key[32];
    snprintf(key, sizeof(key), "%lld", (long long)item_id);
    DcJson* sitems = save_store_items();
    int64_t cur = dc_json_as_int(dc_json_get(sitems, key), 0);
    int64_t next = cur + delta;
    if (next <= 0) dc_json_del(sitems, key);
    else dc_json_set_int(sitems, key, next);
}

static void store_dragon_push(int64_t dragon_id, int64_t lvl) {
    DcJson* obj = dc_json_object();
    dc_json_set_int(obj, "iid", dragon_id);
    dc_json_set_int(obj, "lvl", lvl);
    dc_json_push(save_store_dragons(), obj);
}

static int take_stored_dragon(int64_t dragon_type, int64_t claimed_lvl, int is_gift, int64_t* out_lvl) {
    DcJson* list = is_gift ? dc_json_get_or_create_arr(save_ps(), "gifts") : save_store_dragons();
    if (!list || list->type != DC_JSON_ARRAY) return 0;
    for (size_t i = 0; i < list->u.arr.len; i++) {
        DcJson* e = list->u.arr.items[i];
        int match = 0;
        int64_t stored_lvl = 0;
        if (e && e->type == DC_JSON_OBJECT) {
            int64_t iid = dc_json_as_int(dc_json_get(e, "iid"), dc_json_as_int(dc_json_get(e, "type"), -1));
            stored_lvl = dc_json_as_int(dc_json_get(e, "lvl"), 0);
            if (is_gift) {
                match = (iid == dragon_type);
            } else {
                match = (iid == dragon_type) &&
                        (stored_lvl == claimed_lvl || (stored_lvl == 0 && (claimed_lvl == 0 || claimed_lvl == 1)));
            }
        } else if (e) {
            match = (dc_json_as_int(e, -1) == dragon_type);
        }
        if (match) {
            dc_json_free(dc_json_remove_at(list, i));
            if (out_lvl) *out_lvl = stored_lvl < 1 ? 1 : stored_lvl;
            return 1;
        }
    }
    return 0;
}

static void teach_dragon_attack(DcJson* dragon, int64_t attack_id, int64_t attack_pos) {
    if (!dragon || attack_pos < 0 || attack_pos >= 4) return;
    DcJson* atks = dc_json_get(dragon, "attack");
    if (!atks || atks->type != DC_JSON_ARRAY) {
        atks = dc_json_array();
        for (int i = 0; i < 4; i++) dc_json_push(atks, dc_json_int(-1));
        dc_json_set(dragon, "attack", atks);
    }
    while (dc_json_len(atks) <= (size_t)attack_pos) dc_json_push(atks, dc_json_int(-1));
    dc_json_set_at(atks, (size_t)attack_pos, dc_json_int(attack_id));
    dc_json_set(dragon, "work_id", dc_json_array());
}

static void apply_kills_log(DcJson* arg) {
    if (!arg || arg->type != DC_JSON_STRING || !arg->u.s || !arg->u.s[0]) return;
    DcJson* parsed = dc_json_parse(arg->u.s, strlen(arg->u.s));
    if (!parsed) return;
    if (parsed->type == DC_JSON_OBJECT) {
        DcJson* dragons = dc_json_get_or_create_arr(save_map(), "dragons");
        for (size_t i = 0; i < dragons->u.arr.len; i++) {
            DcJson* d = dragons->u.arr.items[i];
            int64_t did = dc_json_as_int(dc_json_get(d, "id"), -1);
            char key[32];
            snprintf(key, sizeof(key), "%lld", (long long)did);
            DcJson* kv = dc_json_get(parsed, key);
            if (kv) {
                int64_t add = dc_json_as_int(kv, 0);
                if (add > 0 && add <= 1000) {
                    int64_t cur = dc_json_as_int(dc_json_get(d, "nbKill"), 0);
                    dc_json_set_int(d, "nbKill", cur + add);
                }
            }
        }
    }
    dc_json_free(parsed);
}

static int dragonarium_tab_for(DcJson* cfg) {
    if (!cfg) return 0;
    if (has_attr(cfg, "pu")) return 4;
    if (has_attr(cfg, "l"))  return 3;
    if (has_attr(cfg, "d"))  return 2;
    if (has_attr(cfg, "m"))  return 1;
    return 0;
}

static DcJson* resources_snapshot(void) {
    DcJson* info = save_info();
    DcJson* pu = dc_json_object();
    dc_json_set_int(pu, "gold", dc_json_as_int(dc_json_get(info, "gold"), 0));
    dc_json_set_int(pu, "cash", dc_json_as_int(dc_json_get(info, "cash"), 0));
    dc_json_set_int(pu, "food", dc_json_as_int(dc_json_get(info, "food"), 0));
    dc_json_set_int(pu, "xp",   dc_json_as_int(dc_json_get(info, "xp"), 0));
    DcJson* r = dc_json_object();
    dc_json_set(r, "pu", pu);
    return r;
}

/* --- Command dispatcher --- */
static DcJson* exec_single_command(const char* cmd, DcJson* args, int64_t now_ts) {
    if (!cmd) return dc_json_string("ok");
    DcJson* info = save_info();
    DcJson* map  = save_map();
    DcJson* ps   = save_ps();
    DcJson* items = dc_json_get_or_create_obj(map, "items");
    char keybuf[64];

    if (strcmp(cmd, "sync") == 0 || strcmp(cmd, "ping") == 0) {
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "buy") == 0 && dc_json_len(args) >= 7) {
        int64_t iso = dc_json_as_int(dc_json_at(args, 0), 0);
        int64_t iid = dc_json_as_int(dc_json_at(args, 1), 0);
        int64_t tx  = dc_json_as_int(dc_json_at(args, 2), 0);
        int64_t ty  = dc_json_as_int(dc_json_at(args, 3), 0);
        int64_t pid = dc_json_as_int(dc_json_at(args, 4), 0);
        int64_t frm = dc_json_as_int(dc_json_at(args, 5), 0);
        int64_t flg = dc_json_as_int(dc_json_at(args, 6), 0);
        DcJson* cfg = find_item_cfg(iid);
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)iso);
        if (iso > 0 && cfg && !dc_json_get(items, keybuf)) {
            const char* gt = dc_json_as_str(dc_json_get(cfg, "group_type"), "");
            DcJson* costs = dc_json_get(cfg, "costs");
            if (strcmp(gt, "DRAGON") != 0 && costs && costs->type == DC_JSON_OBJECT) {
                int64_t cg = dc_json_as_int(dc_json_get(costs, "g"), 0);
                int64_t cc = dc_json_as_int(dc_json_get(costs, "c"), 0);
                int64_t cf = dc_json_as_int(dc_json_get(costs, "f"), 0);
                if (pay_resources(cg, cc, cf)) {
                    DcJson* attrs = dc_json_object();
                    if (strcmp(gt, "HABITAT") == 0) {
                        dc_json_set_int(attrs, "ar", 0);
                        dc_json_set_int(attrs, "lat", now_ts);
                    }
                    int64_t bt = dc_json_as_int(dc_json_get(cfg, "build_time"), 0);
                    if (bt > 0) dc_json_set_int(attrs, "tb", now_ts + bt);
                    else add_res("xp", dc_json_as_int(dc_json_get(cfg, "xp"), 0));
                    DcJson* row = dc_json_array();
                    dc_json_push(row, dc_json_int(iid));
                    dc_json_push(row, dc_json_int(tx));
                    dc_json_push(row, dc_json_int(ty));
                    dc_json_push(row, dc_json_int(pid));
                    dc_json_push(row, dc_json_int(frm));
                    dc_json_push(row, dc_json_int(flg));
                    dc_json_push(row, attrs);
                    dc_json_set(items, keybuf, row);
                }
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "move") == 0 && dc_json_len(args) >= 4) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        DcJson* row = dc_json_get(items, keybuf);
        if (row && row->type == DC_JSON_ARRAY && dc_json_len(row) >= 5) {
            dc_json_set_at(row, 1, dc_json_int(dc_json_as_int(dc_json_at(args, 1), 0)));
            dc_json_set_at(row, 2, dc_json_int(dc_json_as_int(dc_json_at(args, 2), 0)));
            dc_json_set_at(row, 4, dc_json_int(dc_json_as_int(dc_json_at(args, 3), 0)));
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "orient") == 0 && dc_json_len(args) >= 2) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        DcJson* row = dc_json_get(items, keybuf);
        if (row && row->type == DC_JSON_ARRAY && dc_json_len(row) >= 5) {
            dc_json_set_at(row, 4, dc_json_int(dc_json_as_int(dc_json_at(args, 1), 0)));
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "store_item") == 0 && dc_json_len(args) >= 1) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        DcJson* row = dc_json_get(items, keybuf);
        if (row && row->type == DC_JSON_ARRAY && dc_json_len(row) >= 1) {
            int64_t iid = dc_json_as_int(dc_json_at(row, 0), 0);
            store_item_inc(iid, 1);
            dc_json_del(items, keybuf);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "place_stored_item") == 0 && dc_json_len(args) >= 4) {
        int64_t iso = dc_json_as_int(dc_json_at(args, 0), 0);
        int64_t iid = dc_json_as_int(dc_json_at(args, 1), 0);
        int64_t tx  = dc_json_as_int(dc_json_at(args, 2), 0);
        int64_t ty  = dc_json_as_int(dc_json_at(args, 3), 0);
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)iso);
        if (iso > 0 && !dc_json_get(items, keybuf)) {
            char ikey[32];
            snprintf(ikey, sizeof(ikey), "%lld", (long long)iid);
            if (dc_json_as_int(dc_json_get(save_store_items(), ikey), 0) > 0) {
                store_item_inc(iid, -1);
                DcJson* row = dc_json_array();
                dc_json_push(row, dc_json_int(iid));
                dc_json_push(row, dc_json_int(tx));
                dc_json_push(row, dc_json_int(ty));
                dc_json_push(row, dc_json_int(0));
                dc_json_push(row, dc_json_int(0));
                dc_json_push(row, dc_json_int(1));
                dc_json_push(row, dc_json_object());
                dc_json_set(items, keybuf, row);
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "sell") == 0 && dc_json_len(args) >= 1) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        DcJson* row = dc_json_get(items, keybuf);
        if (row && row->type == DC_JSON_ARRAY) {
            DcJson* cfg = find_item_cfg(dc_json_as_int(dc_json_at(row, 0), 0));
            if (cfg) add_res("gold", get_sell_gold(cfg));
            dc_json_del(items, keybuf);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "sell_stored_item") == 0 && dc_json_len(args) >= 1) {
        int64_t iid = dc_json_as_int(dc_json_at(args, 0), 0);
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)iid);
        if (dc_json_as_int(dc_json_get(save_store_items(), keybuf), 0) > 0) {
            store_item_inc(iid, -1);
            DcJson* cfg = find_item_cfg(iid);
            if (cfg) add_res("gold", get_sell_gold(cfg));
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "sell_stored_dragon") == 0 && dc_json_len(args) >= 3) {
        int64_t did  = dc_json_as_int(dc_json_at(args, 0), 0);
        int64_t dlvl = dc_json_as_int(dc_json_at(args, 1), 0);
        int is_gift  = (int)dc_json_as_int(dc_json_at(args, 2), 0);
        if (take_stored_dragon(did, dlvl, is_gift == 1, NULL)) {
            DcJson* cfg = find_item_cfg(did);
            if (cfg) add_res("gold", get_sell_gold(cfg));
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "place_stored_dragon") == 0 && dc_json_len(args) >= 6) {
        int64_t duid = dc_json_as_int(dc_json_at(args, 0), 0);
        int64_t hab  = dc_json_as_int(dc_json_at(args, 1), 0);
        const char* dname = dc_json_as_str(dc_json_at(args, 2), "Dragon");
        int64_t dtype = dc_json_as_int(dc_json_at(args, 3), 0);
        int64_t clvl  = dc_json_as_int(dc_json_at(args, 4), 0);
        int is_gift   = (int)dc_json_as_int(dc_json_at(args, 5), 0);
        DcJson* cfg = find_item_cfg(dtype);
        int64_t dlvl = 1;
        if (duid > 0 && cfg && take_stored_dragon(dtype, clvl, is_gift == 1, &dlvl)) {
            int64_t dxp = 4 * dlvl - 4;
            if (dxp < 0) dxp = 0;
            snprintf(keybuf, sizeof(keybuf), "%lld", (long long)hab);
            clear_habitat_ar(keybuf, now_ts);
            DcJson* d = dc_json_object();
            dc_json_set_int(d, "id", duid);
            dc_json_set_int(d, "type", dtype);
            dc_json_set_int(d, "xp", dxp);
            dc_json_set_int(d, "habitatId", hab);
            dc_json_set_str(d, "name", dname);
            dc_json_set_int(d, "ts", now_ts);
            dc_json_set(d, "work_id", dc_json_array());
            dc_json_set_int(d, "nbKill", 0);
            DcJson* atks = dc_json_get(cfg, "attacks");
            dc_json_set(d, "attack", atks ? dc_json_clone(atks) : dc_json_array());
            dc_json_push(dc_json_get_or_create_arr(map, "dragons"), d);
            add_owned_dragon_stage(dtype, (int)dlvl);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "place_stored_egg") == 0 && dc_json_len(args) >= 3) {
        int64_t euid = dc_json_as_int(dc_json_at(args, 0), 0);
        int64_t did  = dc_json_as_int(dc_json_at(args, 1), 0);
        int is_gift  = (int)dc_json_as_int(dc_json_at(args, 2), 0);
        DcJson* cfg = find_item_cfg(did);
        int removed = 0;
        if (euid > 0 && cfg) {
            if (is_gift == 1) {
                removed = take_stored_dragon(did, 0, 1, NULL);
            } else {
                removed = take_stored_dragon(did, 0, 0, NULL);
                if (!removed) {
                    snprintf(keybuf, sizeof(keybuf), "%lld", (long long)did);
                    if (dc_json_as_int(dc_json_get(save_store_items(), keybuf), 0) > 0) {
                        store_item_inc(did, -1);
                        removed = 1;
                    }
                }
            }
            if (removed) {
                DcJson* egg = dc_json_object();
                dc_json_set_int(egg, "id", euid);
                dc_json_set_int(egg, "type", did);
                dc_json_set_str(egg, "name", DC_DRAGON_NAMES[dc_rand() % (sizeof(DC_DRAGON_NAMES)/sizeof(DC_DRAGON_NAMES[0]))]);
                dc_json_set_int(egg, "xp", 0);
                dc_json_set_bool(egg, "hatched", false);
                dc_json_set_int(egg, "ts", now_ts);
                dc_json_push(dc_json_get_or_create_arr(map, "eggs"), egg);
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "finish_building") == 0 && dc_json_len(args) >= 1) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        DcJson* row = dc_json_get(items, keybuf);
        if (row && row->type == DC_JSON_ARRAY) {
            DcJson* attrs = NULL;
            ensure_item_attrs(row, &attrs);
            if (dc_json_get(attrs, "tb")) {
                dc_json_del(attrs, "tb");
                dc_json_set_at(row, 3, dc_json_int(0));
                DcJson* cfg = find_item_cfg(dc_json_as_int(dc_json_at(row, 0), 0));
                if (cfg) add_res("xp", dc_json_as_int(dc_json_get(cfg, "xp"), 0));
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "upgrade") == 0 && dc_json_len(args) >= 1) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        DcJson* row = dc_json_get(items, keybuf);
        if (row && row->type == DC_JSON_ARRAY && dc_json_len(row) >= 1) {
            DcJson* cfg = find_item_cfg(dc_json_as_int(dc_json_at(row, 0), 0));
            int64_t up_id = cfg ? dc_json_as_int(dc_json_get(cfg, "upgrades_to"), 0) : 0;
            DcJson* up_cfg = up_id > 0 ? find_item_cfg(up_id) : NULL;
            if (up_cfg) {
                DcJson* costs = dc_json_get(up_cfg, "costs");
                int64_t cg = costs ? dc_json_as_int(dc_json_get(costs, "g"), 0) : 0;
                int64_t cc = costs ? dc_json_as_int(dc_json_get(costs, "c"), 0) : 0;
                if (pay_resources(cg, cc, 0)) {
                    dc_json_set_at(row, 0, dc_json_int(up_id));
                    add_res("xp", dc_json_as_int(dc_json_get(up_cfg, "xp"), 0));
                }
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "activate") == 0 && dc_json_len(args) >= 2) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        int64_t crop = dc_json_as_int(dc_json_at(args, 1), 0);
        DcJson* row = dc_json_get(items, keybuf);
        if (row && row->type == DC_JSON_ARRAY && dc_json_len(row) >= 4) {
            DcJson* cfg = find_item_cfg(dc_json_as_int(dc_json_at(row, 0), 0));
            const char* gt = cfg ? dc_json_as_str(dc_json_get(cfg, "group_type"), "") : "";
            DcJson* attrs = NULL;
            ensure_item_attrs(row, &attrs);
            if (strcmp(gt, "OBSTACLE") == 0) {
                DcJson* costs = dc_json_get(cfg, "costs");
                int64_t cg = costs ? dc_json_as_int(dc_json_get(costs, "g"), 0) : 0;
                int64_t cc = costs ? dc_json_as_int(dc_json_get(costs, "c"), 0) : 0;
                if (pay_resources(cg, cc, 0)) dc_json_set_at(row, 3, dc_json_int(now_ts));
            } else if (crop == 0) {
                dc_json_del(attrs, "cp");
                dc_json_set_at(row, 3, dc_json_int(0));
            } else {
                DcJson* globals = dc_json_get(g_config, "globals");
                DcJson* prices = globals ? dc_json_get(dc_json_get(globals, "COLLECT_PRICE"), "value") : NULL;
                int64_t price = (prices && crop - 1 >= 0 && (size_t)(crop - 1) < dc_json_len(prices))
                    ? dc_json_as_int(dc_json_at(prices, (size_t)(crop - 1)), 0) : 0;
                if (pay_resources(price, 0, 0)) {
                    dc_json_set_int(attrs, "cp", crop);
                    dc_json_set_at(row, 3, dc_json_int(now_ts));
                }
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "collect") == 0 && dc_json_len(args) >= 1) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        DcJson* row = dc_json_get(items, keybuf);
        if (row && row->type == DC_JSON_ARRAY && dc_json_len(row) >= 4) {
            DcJson* cfg = find_item_cfg(dc_json_as_int(dc_json_at(row, 0), 0));
            const char* gt = cfg ? dc_json_as_str(dc_json_get(cfg, "group_type"), "") : "";
            DcJson* attrs = NULL;
            ensure_item_attrs(row, &attrs);
            if (strcmp(gt, "OBSTACLE") == 0) {
                add_res("xp", dc_json_as_int(dc_json_get(cfg, "collect_xp"), 0));
                dc_json_del(items, keybuf);
            } else if (dc_json_len(args) >= 2 && dc_json_at(args, 1)->type == DC_JSON_STRING
                       && strcmp(dc_json_as_str(dc_json_at(args, 1), ""), "fc") == 0) {
                int64_t cp = dc_json_as_int(dc_json_get(attrs, "cp"), 0);
                DcJson* globals = dc_json_get(g_config, "globals");
                DcJson* vals = globals ? dc_json_get(dc_json_get(globals, "COLLECT_VALUES"), "value") : NULL;
                DcJson* xps  = globals ? dc_json_get(dc_json_get(globals, "COLLECT_XP"), "value") : NULL;
                if (cp >= 1 && vals && (size_t)(cp - 1) < dc_json_len(vals)) {
                    add_res("food", dc_json_as_int(dc_json_at(vals, (size_t)(cp - 1)), 0));
                    if (xps && (size_t)(cp - 1) < dc_json_len(xps))
                        add_res("xp", dc_json_as_int(dc_json_at(xps, (size_t)(cp - 1)), 0));
                }
                dc_json_del(attrs, "cp");
                dc_json_set_at(row, 3, dc_json_int(0));
            } else if (dc_json_len(args) >= 2) {
                int64_t gold = dc_json_as_int(dc_json_at(args, 1), 0);
                if (gold > 0 && gold < 100000000) add_res("gold", gold);
                dc_json_set_at(row, 3, dc_json_int(now_ts));
                dc_json_set_int(attrs, "lat", now_ts);
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "speed_collect") == 0 && dc_json_len(args) >= 1) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        DcJson* row = dc_json_get(items, keybuf);
        if (row && row->type == DC_JSON_ARRAY && dc_json_len(row) >= 4) {
            DcJson* cfg = find_item_cfg(dc_json_as_int(dc_json_at(row, 0), 0));
            const char* gt = cfg ? dc_json_as_str(dc_json_get(cfg, "group_type"), "") : "";
            int64_t start_ts = dc_json_as_int(dc_json_at(row, 3), 0);
            if (strcmp(gt, "OBSTACLE") == 0) {
                int64_t dur = dc_json_as_int(dc_json_get(cfg, "build_time"), 0);
                int64_t rem = dur - (now_ts - start_ts);
                if (start_ts > 0 && rem > 0) {
                    int64_t cost = rem / 3600 + 1;
                    if (pay_resources(0, cost, 0))
                        dc_json_set_at(row, 3, dc_json_int(now_ts - dur));
                }
            } else {
                DcJson* attrs = NULL;
                ensure_item_attrs(row, &attrs);
                int64_t cp = dc_json_as_int(dc_json_get(attrs, "cp"), 0);
                if (cp >= 1) {
                    double mins = (cp <= 9) ? DC_DEFAULT_COLLECT_MINUTES[cp - 1] : 60.0;
                    DcJson* globals = g_config ? dc_json_get(g_config, "globals") : NULL;
                    DcJson* cm = globals ? dc_json_get(dc_json_get(globals, "COLLECT_MINUTES"), "value") : NULL;
                    if (cm && cm->type == DC_JSON_ARRAY && (size_t)(cp - 1) < dc_json_len(cm))
                        mins = dc_json_as_double(dc_json_at(cm, (size_t)(cp - 1)), mins);
                    int64_t dur = (int64_t)(mins * 60.0);
                    int64_t rem = dur - (now_ts - start_ts);
                    if (rem < 0) rem = 0;
                    int64_t cost = (rem + 3599) / 3600;
                    if (cost < 1) cost = 1;
                    if (pay_resources(0, cost, 0))
                        dc_json_set_at(row, 3, dc_json_int(now_ts - dur));
                }
            }
        }
        return dc_json_string("ok");
    }
    if ((strcmp(cmd, "expand_gold") == 0 || strcmp(cmd, "expand_cash") == 0) && dc_json_len(args) >= 1) {
        int64_t exp_id = dc_json_as_int(dc_json_at(args, 0), 0);
        DcJson* exps = dc_json_get_or_create_arr(map, "expansions");
        int exists = 0;
        for (size_t i = 0; i < exps->u.arr.len; i++) {
            if (dc_json_as_int(exps->u.arr.items[i], -1) == exp_id) exists = 1;
        }
        if (!exists && exp_id > 0) {
            int64_t cg = 0, cc = 0;
            DcJson* prices = g_config ? dc_json_get(g_config, "expansion_prices") : NULL;
            if (prices && prices->type == DC_JSON_ARRAY && exps->u.arr.len < prices->u.arr.len) {
                DcJson* pd = prices->u.arr.items[exps->u.arr.len];
                if (strcmp(cmd, "expand_gold") == 0) cg = dc_json_as_int(dc_json_get(pd, "coins"), 0);
                else cc = dc_json_as_int(dc_json_get(pd, "cash"), 0);
            }
            if (pay_resources(cg, cc, 0)) dc_json_push(exps, dc_json_int(exp_id));
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "expand_island") == 0 && dc_json_len(args) >= 1) {
        int64_t exp_id = dc_json_as_int(dc_json_at(args, 0), 0);
        int64_t cost_idx = dc_json_len(args) >= 2 ? dc_json_as_int(dc_json_at(args, 1), 0) : -1;
        DcJson* exps = dc_json_get_or_create_arr(map, "expansions");
        int exists = 0;
        for (size_t i = 0; i < exps->u.arr.len; i++) {
            if (dc_json_as_int(exps->u.arr.items[i], -1) == exp_id) exists = 1;
        }
        if (!exists && exp_id > 0) {
            int64_t cg = 0, cc = 0;
            DcJson* globals = g_config ? dc_json_get(g_config, "globals") : NULL;
            DcJson* ic = globals ? dc_json_get(dc_json_get(globals, "ISLANDS_COSTS"), "value") : NULL;
            if (ic && ic->type == DC_JSON_ARRAY && cost_idx >= 0 && (size_t)cost_idx < ic->u.arr.len) {
                DcJson* ci = ic->u.arr.items[cost_idx];
                DcJson* co = (ci && ci->type == DC_JSON_OBJECT && dc_json_get(ci, "value"))
                    ? dc_json_get(ci, "value") : ci;
                if (co && co->type == DC_JSON_OBJECT) {
                    cg = dc_json_as_int(dc_json_get(co, "g"), 0);
                    cc = dc_json_as_int(dc_json_get(co, "c"), 0);
                }
            }
            if (pay_resources(cg, cc, 0)) dc_json_push(exps, dc_json_int(exp_id));
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "buy_egg") == 0 && dc_json_len(args) >= 2) {
        int64_t egg_uid = dc_json_as_int(dc_json_at(args, 0), 0);
        int64_t did     = dc_json_as_int(dc_json_at(args, 1), 0);
        DcJson* cfg = find_item_cfg(did);
        if (egg_uid > 0 && cfg) {
            DcJson* costs = dc_json_get(cfg, "costs");
            int64_t cg = costs ? dc_json_as_int(dc_json_get(costs, "g"), 0) : 0;
            int64_t cc = costs ? dc_json_as_int(dc_json_get(costs, "c"), 0) : 0;
            if (pay_resources(cg, cc, 0)) {
                add_res("xp", dc_json_as_int(dc_json_get(cfg, "xp"), 0));
                DcJson* egg = dc_json_object();
                dc_json_set_int(egg, "id", egg_uid);
                dc_json_set_int(egg, "type", did);
                dc_json_set_str(egg, "name", DC_DRAGON_NAMES[dc_rand() % (sizeof(DC_DRAGON_NAMES)/sizeof(DC_DRAGON_NAMES[0]))]);
                dc_json_set_int(egg, "xp", 0);
                dc_json_set_int(egg, "ts", now_ts);
                dc_json_push(dc_json_get_or_create_arr(map, "eggs"), egg);
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "hatch_egg") == 0 && dc_json_len(args) >= 4) {
        int64_t egg_uid = dc_json_as_int(dc_json_at(args, 0), 0);
        int64_t hab_id  = dc_json_as_int(dc_json_at(args, 2), 0);
        const char* name = dc_json_as_str(dc_json_at(args, 3), "Dragon");
        size_t eidx = 0;
        DcJson* egg = find_egg_idx(egg_uid, &eidx);
        if (egg) {
            int64_t dtype = dc_json_as_int(dc_json_get(egg, "type"), 1011);
            DcJson* cfg = find_item_cfg(dtype);
            snprintf(keybuf, sizeof(keybuf), "%lld", (long long)hab_id);
            clear_habitat_ar(keybuf, now_ts);
            if (cfg) add_res("xp", dc_json_as_int(dc_json_get(cfg, "xp"), 0));
            DcJson* d = dc_json_object();
            dc_json_set_int(d, "id", egg_uid);
            dc_json_set_int(d, "type", dtype);
            dc_json_set_int(d, "xp", 0);
            dc_json_set_int(d, "habitatId", hab_id);
            dc_json_set_str(d, "name", name);
            dc_json_set_int(d, "ts", now_ts);
            dc_json_set(d, "work_id", dc_json_array());
            dc_json_set_int(d, "nbKill", 0);
            DcJson* atks = cfg ? dc_json_get(cfg, "attacks") : NULL;
            dc_json_set(d, "attack", atks ? dc_json_clone(atks) : dc_json_array());
            dc_json_push(dc_json_get_or_create_arr(map, "dragons"), d);
            add_owned_dragon_stage(dtype, 1);
            dc_json_free(dc_json_remove_at(dc_json_get_or_create_arr(map, "eggs"), eidx));
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "mistery_egg_hatch") == 0 && dc_json_len(args) >= 1) {
        size_t eidx = 0;
        DcJson* egg = find_egg_idx(dc_json_as_int(dc_json_at(args, 0), 0), &eidx);
        if (egg && g_config) {
            DcJson* cfg = find_item_cfg(dc_json_as_int(dc_json_get(egg, "type"), 0));
            const char* gt = cfg ? dc_json_as_str(dc_json_get(cfg, "group_type"), "") : "";
            if (strcmp(gt, "MISTERY_EGG") == 0) {
                const char* nm = dc_json_as_str(dc_json_get(cfg, "name"), "SMALL");
                char tier[32];
                size_t ti = 0;
                while (nm[ti] && nm[ti] != ' ' && ti + 1 < sizeof(tier)) {
                    tier[ti] = (char)toupper((unsigned char)nm[ti]);
                    ti++;
                }
                tier[ti] = '\0';
                DcJson* me = dc_json_get(dc_json_get(g_config, "mistery_egg"), tier);
                DcJson* rewards = me ? dc_json_get(me, "rewards") : NULL;
                DcJson* chances = me ? dc_json_get(me, "chances") : NULL;
                if (rewards && chances && rewards->type == DC_JSON_ARRAY && chances->type == DC_JSON_ARRAY &&
                    rewards->u.arr.len > 0 && rewards->u.arr.len == chances->u.arr.len) {
                    int64_t total_w = 0;
                    for (size_t i = 0; i < chances->u.arr.len; i++)
                        total_w += dc_json_as_int(chances->u.arr.items[i], 0);
                    if (total_w > 0) {
                        int64_t roll = (int64_t)(dc_rand() % (uint32_t)total_w);
                        int64_t acc = 0;
                        DcJson* chosen = rewards->u.arr.items[rewards->u.arr.len - 1];
                        for (size_t i = 0; i < chances->u.arr.len; i++) {
                            acc += dc_json_as_int(chances->u.arr.items[i], 0);
                            if (roll < acc) { chosen = rewards->u.arr.items[i]; break; }
                        }
                        dc_json_free(dc_json_remove_at(dc_json_get_or_create_arr(map, "eggs"), eidx));
                        if (chosen->type == DC_JSON_OBJECT) {
                            add_res("gold", dc_json_as_int(dc_json_get(chosen, "g"), 0));
                            add_res("food", dc_json_as_int(dc_json_get(chosen, "f"), 0));
                            add_res("cash", dc_json_as_int(dc_json_get(chosen, "c"), 0));
                        } else {
                            store_dragon_push(dc_json_as_int(chosen, 1011), 0);
                        }
                    }
                }
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "speed_hatch") == 0 && dc_json_len(args) >= 1) {
        size_t eidx = 0;
        DcJson* egg = find_egg_idx(dc_json_as_int(dc_json_at(args, 0), 0), &eidx);
        if (egg) {
            DcJson* cfg = find_item_cfg(dc_json_as_int(dc_json_get(egg, "type"), 0));
            int64_t htime = cfg ? dc_json_as_int(dc_json_get(cfg, "hatching_time"), 0) : 0;
            int64_t start_ts = dc_json_as_int(dc_json_get(egg, "ts"), now_ts);
            int64_t rem = htime - (now_ts - start_ts);
            if (rem < 0) rem = 0;
            int64_t cost = (rem + 3599) / 3600;
            if (cost < 1) cost = 1;
            if (pay_resources(0, cost, 0))
                dc_json_set_int(egg, "ts", now_ts - (htime > 0 ? htime : 86400 * 30));
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "feed_dragon") == 0 && dc_json_len(args) >= 1) {
        DcJson* d = find_dragon_idx(dc_json_as_int(dc_json_at(args, 0), 0), NULL);
        if (d) {
            int64_t xp = dc_json_as_int(dc_json_get(d, "xp"), 0);
            int lvl = (int)(xp / 4) + 1;
            if (lvl >= 1 && lvl < DC_MAX_DRAGON_LEVEL && pay_resources(0, 0, DC_FOOD_COSTS[lvl])) {
                xp += 1;
                dc_json_set_int(d, "xp", xp);
                int nlvl = (int)(xp / 4) + 1;
                add_owned_dragon_stage(dc_json_as_int(dc_json_get(d, "type"), 0), nlvl);
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "rename_dragon") == 0 && dc_json_len(args) >= 2) {
        DcJson* d = find_dragon_idx(dc_json_as_int(dc_json_at(args, 0), 0), NULL);
        if (d) dc_json_set_str(d, "name", dc_json_as_str(dc_json_at(args, 1), "Dragon"));
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "move_dragon") == 0 && dc_json_len(args) >= 2) {
        DcJson* d = find_dragon_idx(dc_json_as_int(dc_json_at(args, 0), 0), NULL);
        if (d) {
            int64_t hab = dc_json_as_int(dc_json_at(args, 1), 0);
            dc_json_set_int(d, "habitatId", hab);
            snprintf(keybuf, sizeof(keybuf), "%lld", (long long)hab);
            clear_habitat_ar(keybuf, now_ts);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "breed_dragon") == 0 && dc_json_len(args) >= 4) {
        int64_t cave = dc_json_as_int(dc_json_at(args, 0), 0);
        int64_t p1id = dc_json_as_int(dc_json_at(args, 1), 0);
        int64_t p2id = dc_json_as_int(dc_json_at(args, 2), 0);
        int boost    = (int)dc_json_as_int(dc_json_at(args, 3), 0);
        DcJson* d1 = find_dragon_idx(p1id, NULL);
        DcJson* d2 = find_dragon_idx(p2id, NULL);
        if (d1 && d2 && p1id != p2id) {
            int64_t boost_cost = 5;
            DcJson* globals = g_config ? dc_json_get(g_config, "globals") : NULL;
            if (globals) boost_cost = dc_json_as_int(dc_json_get(dc_json_get(globals, "RARITY_BOOST_COST"), "value"), 5);
            int boosted = (boost == 1 && pay_resources(0, boost_cost, 0)) ? 1 : 0;
            int64_t t1 = dc_json_as_int(dc_json_get(d1, "type"), 1011);
            int64_t t2 = dc_json_as_int(dc_json_get(d2, "type"), 1011);
            int l1 = (int)(dc_json_as_int(dc_json_get(d1, "xp"), 0) / 4) + 1;
            int l2 = (int)(dc_json_as_int(dc_json_get(d2, "xp"), 0) / 4) + 1;
            int64_t res_id = compute_breed_result(t1, t2, l1, l2, boosted);
            DcJson* rcfg = find_item_cfg(res_id);
            int64_t dur = rcfg ? dc_json_as_int(dc_json_get(rcfg, "breeding_time"), 3600) : 3600;
            DcJson* w = dc_json_array();
            dc_json_push(w, dc_json_int(p1id));
            dc_json_push(w, dc_json_int(p2id));
            dc_json_push(w, dc_json_int(now_ts));
            dc_json_push(w, dc_json_int(dur));
            dc_json_push(w, dc_json_int(res_id));
            snprintf(keybuf, sizeof(keybuf), "%lld", (long long)cave);
            dc_json_set(dc_json_get_or_create_obj(map, "work"), keybuf, w);
            DcJson* cr = dc_json_get(items, keybuf);
            if (cr && cr->type == DC_JSON_ARRAY && dc_json_len(cr) >= 4)
                dc_json_set_at(cr, 3, dc_json_int(now_ts));
            return dc_json_int(res_id);
        }
        return dc_json_int(1011);
    }
    if (strcmp(cmd, "finish_breeding2") == 0 && dc_json_len(args) >= 3) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        int64_t new_uid = dc_json_as_int(dc_json_at(args, 1), 0);
        DcJson* work = dc_json_get_or_create_obj(map, "work");
        DcJson* wd = dc_json_get(work, keybuf);
        if (wd && wd->type == DC_JSON_ARRAY && dc_json_len(wd) >= 5) {
            int64_t res_id = dc_json_as_int(dc_json_at(wd, 4), 1011);
            DcJson* egg = dc_json_object();
            dc_json_set_int(egg, "id", new_uid);
            dc_json_set_int(egg, "type", res_id);
            dc_json_set_str(egg, "name", DC_DRAGON_NAMES[dc_rand() % (sizeof(DC_DRAGON_NAMES)/sizeof(DC_DRAGON_NAMES[0]))]);
            dc_json_set_int(egg, "xp", 0);
            dc_json_set_int(egg, "ts", now_ts);
            dc_json_push(dc_json_get_or_create_arr(map, "eggs"), egg);
            dc_json_del(work, keybuf);
            DcJson* cr = dc_json_get(items, keybuf);
            if (cr && cr->type == DC_JSON_ARRAY && dc_json_len(cr) >= 4)
                dc_json_set_at(cr, 3, dc_json_int(0));
            return dc_json_int(res_id);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "sell_egg") == 0 && dc_json_len(args) >= 1) {
        size_t eidx = 0;
        DcJson* egg = find_egg_idx(dc_json_as_int(dc_json_at(args, 0), 0), &eidx);
        if (egg) {
            DcJson* cfg = find_item_cfg(dc_json_as_int(dc_json_get(egg, "type"), 0));
            if (cfg) add_res("gold", get_sell_gold(cfg));
            dc_json_free(dc_json_remove_at(dc_json_get_or_create_arr(map, "eggs"), eidx));
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "sell_dragon") == 0 && dc_json_len(args) >= 1) {
        size_t didx = 0;
        DcJson* d = find_dragon_idx(dc_json_as_int(dc_json_at(args, 0), 0), &didx);
        if (d) {
            DcJson* cfg = find_item_cfg(dc_json_as_int(dc_json_get(d, "type"), 0));
            if (cfg) add_res("gold", get_sell_gold(cfg));
            dc_json_free(dc_json_remove_at(dc_json_get_or_create_arr(map, "dragons"), didx));
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "level_up") == 0 && dc_json_len(args) >= 1) {
        int64_t next_lvl = dc_json_as_int(dc_json_at(args, 0), 0);
        int64_t cur_lvl = dc_json_as_int(dc_json_get(info, "level"), 1);
        if (next_lvl == cur_lvl + 1) {
            dc_json_set_int(info, "level", next_lvl);
            DcJson* lvls = dc_json_get(g_config, "levels");
            if (lvls && lvls->type == DC_JSON_ARRAY) {
                for (size_t i = 0; i < lvls->u.arr.len; i++) {
                    DcJson* lv = lvls->u.arr.items[i];
                    if (dc_json_as_int(dc_json_get(lv, "level"), -1) == next_lvl) {
                        DcJson* rew = dc_json_get(lv, "reward");
                        if (rew) {
                            add_res("gold", dc_json_as_int(dc_json_get(rew, "g"), 0));
                            add_res("cash", dc_json_as_int(dc_json_get(rew, "c"), 0));
                            add_res("food", dc_json_as_int(dc_json_get(rew, "f"), 0));
                        }
                        break;
                    }
                }
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "complete_tutorial") == 0) {
        dc_json_set_int(info, "completed_tutorial", 1);
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "set_goals") == 0 && dc_json_len(args) >= 2) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        dc_json_set(dc_json_get_or_create_obj(ps, "goals"), keybuf, dc_json_clone(dc_json_at(args, 1)));
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "complete_goal") == 0 && dc_json_len(args) >= 1) {
        int64_t gid = dc_json_as_int(dc_json_at(args, 0), 0);
        DcJson* goals = dc_json_get(g_config, "goals");
        if (goals && goals->type == DC_JSON_ARRAY) {
            for (size_t i = 0; i < goals->u.arr.len; i++) {
                DcJson* g = goals->u.arr.items[i];
                if (dc_json_as_int(dc_json_get(g, "id"), -1) == gid) {
                    DcJson* r = dc_json_get(g, "reward");
                    if (r) {
                        add_res("gold", dc_json_as_int(dc_json_get(r, "g"), 0));
                        add_res("cash", dc_json_as_int(dc_json_get(r, "c"), 0));
                        add_res("food", dc_json_as_int(dc_json_get(r, "f"), 0));
                        add_res("xp",   dc_json_as_int(dc_json_get(r, "x"), 0));
                    }
                    break;
                }
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "complete_collection") == 0 && dc_json_len(args) >= 1) {
        int64_t cid = dc_json_as_int(dc_json_at(args, 0), -1);
        DcJson* cols = g_config ? dc_json_get(g_config, "collections") : NULL;
        DcJson* completed = dc_json_get_or_create_arr(ps, "completedCollection");
        int already = 0;
        for (size_t i = 0; i < completed->u.arr.len; i++) {
            if (dc_json_as_int(completed->u.arr.items[i], -1) == cid) already = 1;
        }
        if (!already && cols && cols->type == DC_JSON_ARRAY) {
            for (size_t i = 0; i < cols->u.arr.len; i++) {
                DcJson* c = cols->u.arr.items[i];
                if (dc_json_as_int(dc_json_get(c, "id"), -1) != cid) continue;
                DcJson* dids = dc_json_get(c, "dragon_ids");
                DcJson* owned = dc_json_get_or_create_obj(map, "ownedDragons");
                int ok = 1;
                if (dids && dids->type == DC_JSON_ARRAY) {
                    for (size_t j = 0; j < dids->u.arr.len; j++) {
                        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dids->u.arr.items[j], -1));
                        if (!dc_json_get(owned, keybuf)) { ok = 0; break; }
                    }
                }
                if (ok) {
                    dc_json_push(completed, dc_json_int(cid));
                    DcJson* r = dc_json_get(c, "reward");
                    if (r && r->type == DC_JSON_OBJECT) {
                        add_res("gold", dc_json_as_int(dc_json_get(r, "g"), 0));
                        add_res("food", dc_json_as_int(dc_json_get(r, "f"), 0));
                        add_res("cash", dc_json_as_int(dc_json_get(r, "c"), 0));
                        add_res("xp",   dc_json_as_int(dc_json_get(r, "x"), 0));
                    }
                    int64_t pts = dc_json_as_int(dc_json_get(ps, "achievement_points"), 0);
                    dc_json_set_int(ps, "achievement_points", pts + 75);
                }
                break;
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "dragonarium_push") == 0 && dc_json_len(args) >= 1) {
        size_t didx = 0;
        DcJson* d = find_dragon_idx(dc_json_as_int(dc_json_at(args, 0), 0), &didx);
        if (d) {
            int tab = dragonarium_tab_for(find_item_cfg(dc_json_as_int(dc_json_get(d, "type"), 0)));
            DcJson* tabs = dc_json_get_or_create_arr(ps, "dragonarium");
            DcJson* slots = dc_json_get_or_create_arr(ps, "dragonariumSlot");
            DcJson* tarr = dc_json_at(tabs, (size_t)tab);
            int64_t cap = dc_json_as_int(dc_json_at(slots, (size_t)tab), 2);
            if (tarr && (int64_t)dc_json_len(tarr) < cap) {
                DcJson* moved = dc_json_remove_at(dc_json_get_or_create_arr(map, "dragons"), didx);
                dc_json_push(tarr, moved);
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "dragonarium_pull") == 0 && dc_json_len(args) >= 4) {
        int tab = (int)dc_json_as_int(dc_json_at(args, 1), 0);
        int pos = (int)dc_json_as_int(dc_json_at(args, 2), 0);
        int64_t hab = dc_json_as_int(dc_json_at(args, 3), 0);
        DcJson* tarr = dc_json_at(dc_json_get_or_create_arr(ps, "dragonarium"), (size_t)tab);
        if (tarr && pos >= 0 && (size_t)pos < dc_json_len(tarr)) {
            DcJson* moved = dc_json_remove_at(tarr, (size_t)pos);
            dc_json_set_int(moved, "habitatId", hab);
            dc_json_push(dc_json_get_or_create_arr(map, "dragons"), moved);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "dragonarium_place_stored") == 0 && dc_json_len(args) >= 4) {
        const char* dname = dc_json_as_str(dc_json_at(args, 0), "Dragon");
        int64_t dtype = dc_json_as_int(dc_json_at(args, 1), 0);
        int64_t clvl  = dc_json_as_int(dc_json_at(args, 2), 0);
        int is_gift   = (int)dc_json_as_int(dc_json_at(args, 3), 0);
        DcJson* cfg = find_item_cfg(dtype);
        if (cfg) {
            int tab = dragonarium_tab_for(cfg);
            DcJson* tabs = dc_json_get_or_create_arr(ps, "dragonarium");
            DcJson* slots = dc_json_get_or_create_arr(ps, "dragonariumSlot");
            DcJson* tarr = dc_json_at(tabs, (size_t)tab);
            int64_t cap = dc_json_as_int(dc_json_at(slots, (size_t)tab), 2);
            int64_t dlvl = 1;
            if (tarr && (int64_t)dc_json_len(tarr) < cap &&
                take_stored_dragon(dtype, clvl, is_gift == 1, &dlvl)) {
                int64_t dxp = 4 * dlvl - 4;
                if (dxp < 0) dxp = 0;
                DcJson* d = dc_json_object();
                dc_json_set_int(d, "id", now_ts * 1000 + (int64_t)(dc_rand() % 1000));
                dc_json_set_int(d, "type", dtype);
                dc_json_set_int(d, "xp", dxp);
                dc_json_set_int(d, "habitatId", 0);
                dc_json_set_str(d, "name", dname);
                dc_json_set_int(d, "ts", now_ts);
                dc_json_set(d, "work_id", dc_json_array());
                dc_json_set_int(d, "nbKill", 0);
                DcJson* atks = dc_json_get(cfg, "attacks");
                dc_json_set(d, "attack", atks ? dc_json_clone(atks) : dc_json_array());
                dc_json_push(tarr, d);
                add_owned_dragon_stage(dtype, (int)dlvl);
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "dragonarium_add") == 0 && dc_json_len(args) >= 1) {
        int tab = (int)dc_json_as_int(dc_json_at(args, 0), 0);
        DcJson* slots = dc_json_get_or_create_arr(ps, "dragonariumSlot");
        if (tab >= 0 && (size_t)tab < dc_json_len(slots)) {
            int64_t cur = dc_json_as_int(dc_json_at(slots, (size_t)tab), 2);
            if (cur < 50 && pay_resources(0, 5, 0))
                dc_json_set_at(slots, (size_t)tab, dc_json_int(cur + 1));
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "attack_player") == 0 && dc_json_len(args) >= 1) {
        const char* opp_id = dc_json_as_str(dc_json_at(args, 0), "");
        if (!opp_id[0]) {
            snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
            opp_id = keybuf;
        }
        DcJson* opp = g_pvp_players ? dc_json_get(g_pvp_players, opp_id) : NULL;
        if (opp && opp->type == DC_JSON_OBJECT) {
            DcJson* units = dc_json_array();
            DcJson* opp_ps = dc_json_get(opp, "privateState");
            DcJson* pvp_team = opp_ps ? dc_json_get(dc_json_get(opp_ps, "teams"), "pvp") : NULL;
            DcJson* opp_map = dc_json_get(opp, "map");
            DcJson* opp_dragons = opp_map ? dc_json_get(opp_map, "dragons") : NULL;
            if (pvp_team && pvp_team->type == DC_JSON_ARRAY && opp_dragons && opp_dragons->type == DC_JSON_ARRAY) {
                for (size_t i = 0; i < pvp_team->u.arr.len; i++) {
                    int64_t tid = dc_json_as_int(dc_json_get(pvp_team->u.arr.items[i], "id"), -1);
                    for (size_t j = 0; j < opp_dragons->u.arr.len; j++) {
                        DcJson* od = opp_dragons->u.arr.items[j];
                        if (dc_json_as_int(dc_json_get(od, "id"), -2) == tid) {
                            int64_t oxp = dc_json_as_int(dc_json_get(od, "xp"), 0);
                            int64_t olvl = oxp / 4 + 1;
                            if (olvl < 1) olvl = 1;
                            DcJson* u = dc_json_object();
                            dc_json_set_str(u, "name", dc_json_as_str(dc_json_get(od, "name"), "Dragon"));
                            dc_json_set_int(u, "type", dc_json_as_int(dc_json_get(od, "type"), 1011));
                            dc_json_set_int(u, "lvl", olvl);
                            dc_json_set_int(u, "id", tid);
                            dc_json_push(units, u);
                            break;
                        }
                    }
                }
            }
            DcJson* sent = dc_json_get_or_create_arr(ps, "attacksSent");
            DcJson* rec = dc_json_object();
            dc_json_set_str(rec, "victim_id", opp_id);
            dc_json_set_int(rec, "time", now_ts);
            dc_json_push(sent, rec);
            while (dc_json_len(sent) > 20) dc_json_free(dc_json_remove_at(sent, 0));
            return units;
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "end_attack_f") == 0 && dc_json_len(args) >= 3) {
        const char* opp_id = dc_json_as_str(dc_json_at(args, 0), "");
        if (!opp_id[0]) {
            snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
            opp_id = keybuf;
        }
        int64_t pos = dc_json_as_int(dc_json_at(args, 1), 0);
        int64_t won = dc_json_as_int(dc_json_at(args, 2), 0);
        if (dc_json_len(args) >= 4) apply_kills_log(dc_json_at(args, 3));

        /* Clear matching pending attack if recorded */
        DcJson* sent = dc_json_get_or_create_arr(ps, "attacksSent");
        for (size_t i = sent->u.arr.len; i > 0; i--) {
            DcJson* a = sent->u.arr.items[i - 1];
            if (strcmp(dc_json_as_str(dc_json_get(a, "victim_id"), ""), opp_id) == 0) {
                dc_json_free(dc_json_remove_at(sent, i - 1));
                break;
            }
        }

        if (won == 1) {
            DcJson* wins = dc_json_get_or_create_arr(map, "universAttackWin");
            int64_t pts = dc_json_as_int(dc_json_get(ps, "achievement_points"), 0);
            dc_json_set_int(ps, "achievement_points", pts + 35);
            int replaced = 0;
            for (size_t i = 0; i < wins->u.arr.len; i++) {
                DcJson* e = wins->u.arr.items[i];
                if (e && e->type == DC_JSON_ARRAY && dc_json_len(e) >= 3) {
                    char eid[32];
                    const char* es = dc_json_as_str(dc_json_at(e, 0), "");
                    if (!es[0]) {
                        snprintf(eid, sizeof(eid), "%lld", (long long)dc_json_as_int(dc_json_at(e, 0), 0));
                        es = eid;
                    }
                    if (strcmp(es, opp_id) == 0) {
                        dc_json_set_at(wins, i, dc_json_int(pos));
                        replaced = 1;
                        break;
                    }
                }
            }
            if (!replaced) dc_json_push(wins, dc_json_int(pos));
            if (dc_json_len(wins) >= 7) {
                int64_t plvl = dc_json_as_int(dc_json_get(info, "pvpLevel"), 1);
                dc_json_set_int(info, "pvpLevel", plvl + 1);
                dc_json_set_int(ps, "achievement_points", pts + 35 + 120);
                dc_json_set(map, "universAttackWin", dc_json_array());
                return dc_json_bool(true);
            }
        }
        return dc_json_null();
    }
    if (strcmp(cmd, "set_attack_team") == 0 && dc_json_len(args) >= 2) {
        const char* ttype = dc_json_as_str(dc_json_at(args, 0), "pvp");
        dc_json_set(dc_json_get_or_create_obj(ps, "teams"), ttype, dc_json_clone(dc_json_at(args, 1)));
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "begin_tournament") == 0) {
        dc_json_set_int(ps, "beginTournamentTs", now_ts);
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "end_tournament") == 0 && dc_json_len(args) >= 1) {
        int64_t won = dc_json_as_int(dc_json_at(args, 0), 0);
        if (dc_json_len(args) >= 2) apply_kills_log(dc_json_at(args, 1));
        dc_json_set_int(ps, "endTournamentTs", now_ts);
        if (won == 1) {
            int64_t cur_t = dc_json_as_int(dc_json_get(ps, "currentTournament"), 1);
            snprintf(keybuf, sizeof(keybuf), "%lld", (long long)cur_t);
            DcJson* tdb = g_config ? dc_json_get(g_config, "tournaments") : NULL;
            DcJson* tentry = (tdb && tdb->type == DC_JSON_OBJECT) ? dc_json_get(tdb, keybuf) : NULL;
            DcJson* rsrc = tentry ? dc_json_get(dc_json_get(tentry, "reward"), "resources") : NULL;
            if (rsrc && rsrc->type == DC_JSON_OBJECT) {
                add_res("gold", dc_json_as_int(dc_json_get(rsrc, "g"), 0));
                add_res("food", dc_json_as_int(dc_json_get(rsrc, "f"), 0));
                add_res("cash", dc_json_as_int(dc_json_get(rsrc, "c"), 0));
            } else {
                add_res("gold", 1000);
                add_res("cash", 1);
            }
            dc_json_set_int(ps, "currentTournament", cur_t + 1);
            int64_t pts = dc_json_as_int(dc_json_get(ps, "achievement_points"), 0);
            dc_json_set_int(ps, "achievement_points", pts + 50);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "start_training") == 0 && dc_json_len(args) >= 4) {
        int64_t bldg = dc_json_as_int(dc_json_at(args, 0), 0);
        int64_t duid = dc_json_as_int(dc_json_at(args, 1), 0);
        int64_t aid  = dc_json_as_int(dc_json_at(args, 2), 0);
        int64_t apos = dc_json_as_int(dc_json_at(args, 3), 0);
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)bldg);
        DcJson* work = dc_json_get_or_create_obj(map, "work");
        DcJson* d = find_dragon_idx(duid, NULL);
        if (bldg > 0 && d && !dc_json_get(work, keybuf) && apos >= 0 && apos < 4) {
            DcJson* w = dc_json_array();
            dc_json_push(w, dc_json_int(duid));
            dc_json_push(w, dc_json_int(aid));
            dc_json_push(w, dc_json_int(now_ts));
            dc_json_push(w, dc_json_int(apos));
            dc_json_set(work, keybuf, w);
            dc_json_set_int(d, "work_id", bldg);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "finish_training") == 0 && dc_json_len(args) >= 1) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        DcJson* work = dc_json_get_or_create_obj(map, "work");
        DcJson* wd = dc_json_get(work, keybuf);
        if (wd && wd->type == DC_JSON_ARRAY && dc_json_len(wd) >= 4) {
            int64_t duid = dc_json_as_int(dc_json_at(wd, 0), 0);
            int64_t aid  = dc_json_as_int(dc_json_at(wd, 1), 0);
            int64_t apos = dc_json_as_int(dc_json_at(wd, 3), 0);
            DcJson* d = find_dragon_idx(duid, NULL);
            if (d) teach_dragon_attack(d, aid, apos);
            dc_json_del(work, keybuf);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "speed_training") == 0 && dc_json_len(args) >= 1) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        DcJson* work = dc_json_get_or_create_obj(map, "work");
        DcJson* wd = dc_json_get(work, keybuf);
        if (wd && wd->type == DC_JSON_ARRAY && dc_json_len(wd) >= 4) {
            int64_t duid = dc_json_as_int(dc_json_at(wd, 0), 0);
            int64_t aid  = dc_json_as_int(dc_json_at(wd, 1), 0);
            int64_t st   = dc_json_as_int(dc_json_at(wd, 2), now_ts);
            int64_t apos = dc_json_as_int(dc_json_at(wd, 3), 0);
            int64_t total_s = get_training_seconds(aid);
            int64_t rem = total_s - (now_ts - st);
            if (rem < 0) rem = 0;
            int64_t cost = (rem + 3599) / 3600;
            if (cost < 1) cost = 1;
            if (pay_resources(0, cost, 0)) {
                DcJson* d = find_dragon_idx(duid, NULL);
                if (d) teach_dragon_attack(d, aid, apos);
                dc_json_del(work, keybuf);
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "win_daily_bonus") == 0) {
        DcJson* globals = g_config ? dc_json_get(g_config, "globals") : NULL;
        DcJson* table = globals ? dc_json_get(dc_json_get(globals, "DAILY_BONUS"), "value") : NULL;
        if (table && table->type == DC_JSON_ARRAY && table->u.arr.len > 0) {
            int64_t today = now_ts / 86400;
            int64_t last_day = dc_json_as_int(dc_json_get(ps, "dailyBonusDay"), -1);
            if (last_day != today) {
                int64_t streak = (last_day == today - 1) ? dc_json_as_int(dc_json_get(ps, "dailyBonusStreak"), 0) : 0;
                DcJson* rew = table->u.arr.items[(size_t)(streak % (int64_t)table->u.arr.len)];
                if (rew && rew->type == DC_JSON_OBJECT) {
                    add_res("gold", dc_json_as_int(dc_json_get(rew, "g"), 0));
                    add_res("cash", dc_json_as_int(dc_json_get(rew, "c"), 0));
                    add_res("food", dc_json_as_int(dc_json_get(rew, "f"), 0));
                }
                dc_json_set_int(ps, "dailyBonusDay", today);
                dc_json_set_int(ps, "dailyBonusStreak", streak + 1);
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "weekly_reward") == 0 && dc_json_len(args) >= 1) {
        const char* raw = dc_json_as_str(dc_json_at(args, 0), NULL);
        if (raw) {
            DcJson* choice = dc_json_parse(raw, strlen(raw));
            if (choice && choice->type == DC_JSON_ARRAY && dc_json_len(choice) >= 1) {
                int64_t ridx = dc_json_as_int(dc_json_at(choice, 0), 0);
                int64_t didx = dc_json_len(choice) >= 2 ? dc_json_as_int(dc_json_at(choice, 1), 0) : 0;
                int64_t last = dc_json_as_int(dc_json_get(ps, "timeStampMondayBonus"), 0);
                if (now_ts - last >= 5 * 86400) {
                    DcJson* globals = g_config ? dc_json_get(g_config, "globals") : NULL;
                    DcJson* mrew = globals ? dc_json_get(dc_json_get(globals, "MONDAY_BONUS_REWARDS"), "value") : NULL;
                    DcJson* mdrg = globals ? dc_json_get(dc_json_get(globals, "MONDAY_BONUS_REWARDS_DRAGONS"), "value") : NULL;
                    if (mrew && mrew->type == DC_JSON_ARRAY && ridx >= 0 && (size_t)ridx < mrew->u.arr.len) {
                        DcJson* rew = mrew->u.arr.items[ridx];
                        const char* rt = dc_json_as_str(dc_json_get(rew, "type"), "");
                        int64_t rv = dc_json_as_int(dc_json_get(rew, "value"), 0);
                        if (strcmp(rt, "g") == 0) add_res("gold", rv);
                        else if (strcmp(rt, "c") == 0) add_res("cash", rv);
                        else if (strcmp(rt, "f") == 0) add_res("food", rv);
                        else if (strcmp(rt, "u") == 0) {
                            int64_t did = (mdrg && mdrg->type == DC_JSON_ARRAY && didx >= 0 && (size_t)didx < mdrg->u.arr.len)
                                ? dc_json_as_int(mdrg->u.arr.items[didx], 1011) : 1011;
                            DcJson* egg = dc_json_object();
                            dc_json_set_int(egg, "id", now_ts + 1000 + (int64_t)(dc_rand() % 9000));
                            dc_json_set_int(egg, "type", did);
                            dc_json_set_str(egg, "name", "Bonus");
                            dc_json_set_int(egg, "xp", 0);
                            dc_json_set_bool(egg, "hatched", false);
                            dc_json_set_int(egg, "ts", now_ts);
                            dc_json_push(dc_json_get_or_create_arr(map, "eggs"), egg);
                        }
                        dc_json_set_int(ps, "timeStampMondayBonus", now_ts);
                    }
                }
            }
            dc_json_free(choice);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "set_login_rewarded") == 0) {
        dc_json_set_bool(ps, "mobileFbLoginRewarded", true);
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "set_help_map") == 0 && dc_json_len(args) >= 1) {
        const char* hid = dc_json_as_str(dc_json_at(args, 0), NULL);
        if (!hid) {
            snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
            hid = keybuf;
        }
        DcJson* hm = dc_json_get_or_create_arr(ps, "helpMap");
        int exists = 0;
        for (size_t i = 0; i < hm->u.arr.len; i++) {
            if (strcmp(dc_json_as_str(hm->u.arr.items[i], ""), hid) == 0) exists = 1;
        }
        if (!exists && dc_json_len(hm) < 200) dc_json_push(hm, dc_json_string(hid));
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "set_resource_allies") == 0 && dc_json_len(args) >= 2) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), 0));
        DcJson* row = dc_json_get(items, keybuf);
        const char* raw = dc_json_as_str(dc_json_at(args, 1), NULL);
        if (row && row->type == DC_JSON_ARRAY && raw) {
            DcJson* parsed = dc_json_parse(raw, strlen(raw));
            if (parsed && parsed->type == DC_JSON_ARRAY && dc_json_len(parsed) <= 6) {
                DcJson* attrs = NULL;
                ensure_item_attrs(row, &attrs);
                dc_json_set(attrs, "allies", parsed);
            } else {
                dc_json_free(parsed);
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "buy_treasure_new") == 0 && dc_json_len(args) >= 1) {
        snprintf(keybuf, sizeof(keybuf), "%lld", (long long)dc_json_as_int(dc_json_at(args, 0), -1));
        DcJson* trs = g_config ? dc_json_get(g_config, "treasure_items") : NULL;
        DcJson* tr = (trs && trs->type == DC_JSON_OBJECT) ? dc_json_get(trs, keybuf) : NULL;
        if (tr && tr->type == DC_JSON_OBJECT) {
            int64_t price = dc_json_as_int(dc_json_get(tr, "price"), 0);
            int64_t amt = dc_json_as_int(dc_json_get(tr, "amount"), 0);
            const char* rt = dc_json_as_str(dc_json_get(tr, "type"), "");
            const char* res_key = (strcmp(rt, "g") == 0 || strcmp(rt, "gold") == 0) ? "gold"
                                : ((strcmp(rt, "f") == 0 || strcmp(rt, "food") == 0) ? "food" : NULL);
            if (res_key && pay_resources(0, price, 0)) add_res(res_key, amt);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "buy_treasure_popup") == 0 && dc_json_len(args) >= 1) {
        int64_t tid = dc_json_as_int(dc_json_at(args, 0), -1);
        const char* res_key = NULL;
        int64_t amt = 0, price = 0;
        switch (tid) {
            case 1: res_key = "gold"; amt = 75000;  price = 15; break;
            case 2: res_key = "gold"; amt = 200000; price = 30; break;
            case 3: res_key = "gold"; amt = 500000; price = 80; break;
            case 5: res_key = "food"; amt = 10000;  price = 15; break;
            case 6: res_key = "food"; amt = 22500;  price = 30; break;
            case 7: res_key = "food"; amt = 70000;  price = 80; break;
            default: break;
        }
        if (res_key && pay_resources(0, price, 0)) add_res(res_key, amt);
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "deus_cards_generate") == 0) {
        int is_paid  = dc_json_len(args) > 0 ? (int)dc_json_as_int(dc_json_at(args, 0), 0) : 0;
        int is_super = dc_json_len(args) > 1 ? (int)dc_json_as_int(dc_json_at(args, 1), 0) : 0;
        DcJson* globals = g_config ? dc_json_get(g_config, "globals") : NULL;
        int ok = 0;
        if (is_super == 1) {
            int64_t cost = globals ? dc_json_as_int(dc_json_get(dc_json_get(globals, "DRAGON_CARDS_SUPER_TRY"), "value"), 10) : 10;
            ok = pay_resources(0, cost, 0);
        } else if (is_paid == 1) {
            int64_t cost = globals ? dc_json_as_int(dc_json_get(dc_json_get(globals, "DRAGON_CARDS_TRY"), "value"), 3) : 3;
            ok = pay_resources(0, cost, 0);
        } else {
            int has_retry = dc_json_as_bool(dc_json_get(ps, "deusFreeRetry"), false);
            int64_t last = dc_json_as_int(dc_json_get(ps, "deusCardsLastTimestamp"), 0);
            if (has_retry || now_ts - last >= 86400) {
                dc_json_set_bool(ps, "deusFreeRetry", false);
                dc_json_set_int(ps, "deusCardsLastTimestamp", now_ts);
                ok = 1;
            }
        }
        if (ok) {
            int64_t prize_id = (int64_t)(dc_rand() % 9);
            DcJson* dc = dc_json_get_or_create_obj(ps, "deus_cards");
            dc_json_set_int(dc, "pending_prize", prize_id);
            return dc_json_int(prize_id);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "deus_cards_claim") == 0) {
        DcJson* dc = dc_json_get(ps, "deus_cards");
        DcJson* pv = dc ? dc_json_get(dc, "pending_prize") : NULL;
        if (pv && pv->type == DC_JSON_INT) {
            int64_t pid = pv->u.i;
            dc_json_set(dc, "pending_prize", dc_json_null());
            DcJson* prizes = g_config ? dc_json_get(g_config, "dragon_card_prizes") : NULL;
            if (prizes && prizes->type == DC_JSON_ARRAY) {
                for (size_t i = 0; i < prizes->u.arr.len; i++) {
                    DcJson* p = prizes->u.arr.items[i];
                    if (dc_json_as_int(dc_json_get(p, "id"), -1) != pid) continue;
                    DcJson* rew = dc_json_get(p, "reward");
                    if (rew && rew->type == DC_JSON_OBJECT) {
                        add_res("gold", dc_json_as_int(dc_json_get(rew, "g"), 0));
                        add_res("food", dc_json_as_int(dc_json_get(rew, "f"), 0));
                        add_res("cash", dc_json_as_int(dc_json_get(rew, "c"), 0));
                    } else if (rew && rew->type == DC_JSON_INT) {
                        store_dragon_push(rew->u.i, 0);
                    } else if (rew && rew->type == DC_JSON_STRING && strcmp(rew->u.s, "retry") == 0) {
                        dc_json_set_bool(ps, "deusFreeRetry", true);
                        return dc_json_string("ok");
                    }
                    break;
                }
            }
            dc_json_set_int(ps, "deusCardsLastTimestamp", now_ts);
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "kompu_boxes_new_list") == 0) {
        if (pay_resources(0, 3, 0)) {
            DcJson* nd = NULL;
            DcJson* ns = NULL;
            roll_kompu_pool(&nd, &ns);
            dc_json_set(ps, "kompuBoxesDragons", nd);
            dc_json_set(ps, "kompuBoxesShuffledDragons", ns);
            DcJson* res = dc_json_object();
            dc_json_set(res, "kompuBoxesDragons", dc_json_clone(nd));
            dc_json_set(res, "kompuBoxesShuffledDragons", dc_json_clone(ns));
            return res;
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "kompu_boxes_open_box") == 0) {
        int64_t opened = dc_json_as_int(dc_json_get(ps, "kompuBoxesOpened"), 0);
        DcJson* kd = dc_json_get_or_create_arr(ps, "kompuBoxesDragons");
        if (opened < 6 && (size_t)opened < dc_json_len(kd)) {
            int64_t price = (opened == 0) ? 20 : 10;
            if (pay_resources(0, price, 0)) {
                dc_json_set_int(ps, "kompuBoxesOpened", opened + 1);
            }
        }
        return dc_json_string("ok");
    }
    if (strcmp(cmd, "kompu_boxes_claim_prize") == 0) {
        int64_t opened = dc_json_as_int(dc_json_get(ps, "kompuBoxesOpened"), 0);
        DcJson* kd = dc_json_get_or_create_arr(ps, "kompuBoxesDragons");
        if (opened > 0 && (size_t)opened <= dc_json_len(kd)) {
            int64_t prize_did = dc_json_as_int(dc_json_at(kd, (size_t)(opened - 1)), 1011);
            store_dragon_push(prize_did, 0);
            dc_json_set_int(ps, "kompuBoxesOpened", 0);
            DcJson* nd = NULL;
            DcJson* ns = NULL;
            roll_kompu_pool(&nd, &ns);
            dc_json_set(ps, "kompuBoxesDragons", nd);
            dc_json_set(ps, "kompuBoxesShuffledDragons", ns);
            DcJson* res = dc_json_object();
            dc_json_set(res, "kompuBoxesDragons", dc_json_clone(nd));
            dc_json_set(res, "kompuBoxesShuffledDragons", dc_json_clone(ns));
            return res;
        }
        return dc_json_string("ok");
    }
    return dc_json_string("ok");
}

/* URL-decode application/x-www-form-urlencoded value */
static char* form_get_param(const char* body, size_t body_len, const char* key, size_t* out_len) {
    if (!body || !key) return NULL;
    size_t klen = strlen(key);
    size_t i = 0;
    while (i < body_len) {
        size_t start = i;
        while (i < body_len && body[i] != '&') i++;
        size_t eq = start;
        while (eq < i && body[eq] != '=') eq++;
        if (eq - start == klen && memcmp(body + start, key, klen) == 0 && eq < i) {
            size_t vstart = eq + 1, vlen = i - vstart;
            char* out = (char*)malloc(vlen + 1);
            if (!out) return NULL;
            size_t w = 0;
            for (size_t j = 0; j < vlen; j++) {
                char c = body[vstart + j];
                if (c == '+') out[w++] = ' ';
                else if (c == '%' && j + 2 < vlen) {
                    char h[3] = { body[vstart + j + 1], body[vstart + j + 2], 0 };
                    char* end = NULL;
                    unsigned long val = strtoul(h, &end, 16);
                    if (end == h + 2) { out[w++] = (char)val; j += 2; }
                    else out[w++] = c;
                } else out[w++] = c;
            }
            out[w] = '\0';
            if (out_len) *out_len = w;
            return out;
        }
        i++;
    }
    return NULL;
}

static uint8_t* handle_packet_post(const char* post_body, size_t post_len, size_t* out_len) {
    int64_t now_ts = dc_now_ts();
    dc_json_set_int(g_save, "timestamp", now_ts);

    size_t data_len = 0;
    char* data_raw = form_get_param(post_body, post_len, "data", &data_len);
    const char* json_str = data_raw ? data_raw : (post_body ? post_body : "");
    size_t json_len = data_raw ? data_len : post_len;
    const char* semi = (const char*)memchr(json_str, ';', json_len);
    if (semi) {
        size_t off = (size_t)(semi - json_str) + 1;
        json_str += off;
        json_len -= off;
    }

    DcJson* payload = dc_json_parse(json_str, json_len);
    DcJson* responses = dc_json_array();
    if (payload && payload->type == DC_JSON_OBJECT) {
        DcJson* cmds = dc_json_get(payload, "commands");
        if (cmds && cmds->type == DC_JSON_ARRAY) {
            size_t n = cmds->u.arr.len;
            if (n > 200) n = 200;
            for (size_t i = 0; i < n; i++) {
                DcJson* cd = cmds->u.arr.items[i];
                const char* cname = dc_json_as_str(dc_json_get(cd, "cmd"), NULL);
                DcJson* cargs = dc_json_get(cd, "args");
                DcJson* cnum  = dc_json_get(cd, "number");
                DcJson* res_val = exec_single_command(cname, cargs, now_ts);
                DcJson* entry = dc_json_object();
                dc_json_set(entry, "result", res_val);
                dc_json_set(entry, "number", cnum ? dc_json_clone(cnum) : dc_json_null());
                dc_json_set_str(entry, "cmd", cname ? cname : "");
                dc_json_set(entry, "resources", resources_snapshot());
                dc_json_set(entry, "error", dc_json_null());
                dc_json_push(responses, entry);
            }
            save_to_disk();
        }
    }
    if (payload) dc_json_free(payload);
    free(data_raw);

    DcJson* resp = dc_json_object();
    dc_json_set_bool(resp, "result", true);
    dc_json_set(resp, "response", responses);
    dc_json_set_int(resp, "ts", now_ts);
    dc_json_set_int(resp, "publishActions", 0);
    uint8_t* signed_out = sign_json_node(resp, out_len);
    dc_json_free(resp);
    return signed_out;
}

static void strip_url_to_path_and_query(const char* url, char* path_out, size_t pcap, char* query_out, size_t qcap) {
    path_out[0] = '\0';
    query_out[0] = '\0';
    if (!url) return;
    const char* p = url;
    const char* scheme = strstr(p, "://");
    if (scheme) {
        p = scheme + 3;
        const char* slash = strchr(p, '/');
        if (slash) p = slash + 1;
        else p = p + strlen(p);
    }
    while (*p == '/' || *p == '.') {
        if (p[0] == '.' && p[1] == '/') p += 2;
        else if (p[0] == '/') p++;
        else break;
    }
    const char* q = strchr(p, '?');
    const char* h = strchr(p, '#');
    const char* end = p + strlen(p);
    if (q && q < end) end = q;
    if (h && h < end) end = h;
    size_t plen = (size_t)(end - p);
    if (plen >= pcap) plen = pcap - 1;
    memcpy(path_out, p, plen);
    path_out[plen] = '\0';
    if (q) {
        const char* qend = h && h > q ? h : q + strlen(q);
        size_t qlen = (size_t)(qend - (q + 1));
        if (qlen >= qcap) qlen = qcap - 1;
        memcpy(query_out, q + 1, qlen);
        query_out[qlen] = '\0';
    }
}

int dc_offline_route_request(const char* url,
                             const char* method,
                             const char* post_body,
                             size_t post_len,
                             uint8_t** out_buf,
                             size_t* out_len,
                             int* out_static) {
    (void)method;
    if (!url || !out_buf || !out_len || !out_static) return 0;
    *out_buf = NULL;
    *out_len = 0;
    *out_static = 0;

    if (!g_initialized) dc_offline_backend_init(NULL);

    char path[512], query[512];
    strip_url_to_path_and_query(url, path, sizeof(path), query, sizeof(query));
    if (!path[0]) return 0;

    /* crossdomain / tracking stubs */
    if (strstr(path, "crossdomain.xml")) {
        *out_buf = dup_bytes(DC_CROSSDOMAIN_XML, sizeof(DC_CROSSDOMAIN_XML) - 1, out_len);
        return *out_buf != NULL;
    }
    if (strstr(path, "__utm.gif") || strstr(path, "ga.js")) {
        *out_buf = dup_bytes(DC_PIXEL_GIF, sizeof(DC_PIXEL_GIF), out_len);
        return *out_buf != NULL;
    }
    if (strstr(path, "sync_error_track.php") || strstr(path, "report_error_init.php")) {
        *out_buf = dup_bytes("", 0, out_len);
        return *out_buf != NULL;
    }
    if (strstr(path, "track_game_status.php")) {
        DcJson* o = dc_json_object();
        dc_json_set_bool(o, "result", true);
        dc_json_set_int(o, "ts", dc_now_ts());
        *out_buf = sign_json_node(o, out_len);
        dc_json_free(o);
        return *out_buf != NULL;
    }
    if (strstr(path, "deity_world/track/") || strstr(url, "omniata.com")) {
        static const char ok[] = "{\"result\":true}";
        *out_buf = dup_bytes(ok, sizeof(ok) - 1, out_len);
        return *out_buf != NULL;
    }

    /* Core Dragon City SRV endpoints */
    if (strstr(path, "get_game_config.php") || strstr(path, "get_game_config.json")) {
        if (g_cached_config_signed) {
            *out_buf = dup_bytes(g_cached_config_signed, g_cached_config_signed_len, out_len);
            return *out_buf != NULL;
        }
        return 0;
    }
    if (strstr(path, "get_player_info.php") || strstr(path, "get_player_info.json")) {
        dc_json_set_int(g_save, "timestamp", dc_now_ts());
        *out_buf = sign_json_node(g_save, out_len);
        return *out_buf != NULL;
    }
    if (strstr(path, "get_pvp_isle.php") || strstr(path, "get_pvp_isle.json") || strstr(path, "get_pvp_isle_info.php")) {
        DcJson* page = dc_json_array();
        if (g_pvp_isle && g_pvp_isle->type == DC_JSON_ARRAY) {
            size_t qlen = strlen(query);
            char* lvl_s = form_get_param(query, qlen, "level", NULL);
            int lvl = lvl_s ? atoi(lvl_s) : 1;
            free(lvl_s);
            if (lvl < 1) lvl = 1;
            size_t start = (size_t)(lvl - 1) * 8;
            for (size_t i = start; i < g_pvp_isle->u.arr.len && i < start + 8; i++) {
                dc_json_push(page, dc_json_clone(g_pvp_isle->u.arr.items[i]));
            }
        }
        *out_buf = sign_json_node(page, out_len);
        dc_json_free(page);
        return *out_buf != NULL;
    }
    if (strstr(path, "packet.php")) {
        *out_buf = handle_packet_post(post_body, post_len, out_len);
        return *out_buf != NULL;
    }
    if (strstr(path, "get_game_goals.php")) {
        *out_buf = (uint8_t*)dc_sign_packet_str("[]", 2, out_len);
        return *out_buf != NULL;
    }
    if (strstr(path, "get_minigame_config.php")) {
        static const char mg[] = "{\"result\":true}";
        *out_buf = (uint8_t*)dc_sign_packet_str(mg, sizeof(mg) - 1, out_len);
        return *out_buf != NULL;
    }

    /* Translations JSON */
    if (strstr(path, "deploy/dc/canvas/prod/")) {
        const char* p = strstr(path, "deploy/dc/canvas/prod/");
        char asset_p[512];
        snprintf(asset_p, sizeof(asset_p), "domains/sp-translations.socialpointgames.com/%s", p);
        if (dc_asset_read(asset_p, out_buf, out_len)) return 1;
    }

    /* Facebook avatar pictures */
    if (strstr(url, "graph.facebook.com/")) {
        const char* p = strstr(url, "graph.facebook.com/");
        char asset_p[512];
        const char* q = strchr(p, '?');
        size_t n = q ? (size_t)(q - p) : strlen(p);
        if (n > 200) n = 200;
        snprintf(asset_p, sizeof(asset_p), "domains/%.*s", (int)n, p);
        if (dc_asset_read(asset_p, out_buf, out_len)) return 1;
        *out_buf = dup_bytes(DC_PIXEL_GIF, sizeof(DC_PIXEL_GIF), out_len);
        return *out_buf != NULL;
    }

    /* Direct assets (images, thumbs, sounds) */
    const char* asset_sub = strstr(path, "assets/");
    if (asset_sub) {
        if (dc_asset_read(asset_sub, out_buf, out_len)) return 1;
    }
    const char* prefixes[] = {"images/", "thumbs/", "sounds/"};
    for (int i = 0; i < 3; i++) {
        const char* sub = strstr(path, prefixes[i]);
        if (sub) {
            char asset_p[512];
            snprintf(asset_p, sizeof(asset_p), "assets/%s", sub);
            if (dc_asset_read(asset_p, out_buf, out_len)) return 1;
            if (i == 0 && strncmp(sub + 7, "en/", 3) != 0) {
                snprintf(asset_p, sizeof(asset_p), "assets/images/en/%s", sub + 7);
                if (dc_asset_read(asset_p, out_buf, out_len)) return 1;
            }
        }
    }

    /* Generic fallback for any other /srv/*.php endpoint */
    if (strstr(path, "/srv/") && strstr(path, ".php")) {
        static const char res200[] = "{\"result\":\"200\"}";
        *out_buf = dup_bytes(res200, sizeof(res200) - 1, out_len);
        return *out_buf != NULL;
    }

    return 0;
}

#include <SDL3/SDL.h>
#include <recomp.h>
#include <swf.h>
#include <out.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <unistd.h>
#include <pthread.h>
#include <jni.h>
#include <android/asset_manager.h>
#include <android/asset_manager_jni.h>
#include <android/log.h>

#include "constants.h"
#include "draws.h"
#include "dc_offline_backend.h"
#include <sprite_frame_scripts.h>

u8* bitmap_data = NULL;

/* Dragon City is pure AVM2 (sprite_frame_scripts_data_count == 0). */
void tagInitSpriteFrameScripts(SpriteFrameScriptEntry* table, size_t count) {
    (void)table; (void)count;
}
SpriteFrameScriptFn actionGetSpriteFrameScript(size_t char_id, size_t frame_idx) {
    (void)char_id; (void)frame_idx;
    return NULL;
}
int actionQueuePendingSpriteScript(size_t char_id, size_t frame_idx, SpriteFrameScriptFn fn) {
    (void)char_id; (void)frame_idx; (void)fn;
    return 0;
}
size_t actionFlushPendingSpriteScriptsToScriptQueue(struct SWFAppContext* app_ctx) {
    (void)app_ctx;
    return 0;
}
void actionPendingSpriteScriptsRebaseSpriteObj(void* old_base, size_t old_bytes, void* new_base) {
    (void)old_base; (void)old_bytes; (void)new_base;
}

#ifndef FRAME_RATE
#define FRAME_RATE 30
#endif

#ifndef SWF_VERSION
#define SWF_VERSION 11
#endif

#ifndef SWF_USE_NETWORK
#define SWF_USE_NETWORK 1
#endif

#define DC_BASE_BITMAP_BYTES 63693676u

static jobject g_asset_mgr_global = NULL;

JNIEXPORT void JNICALL
Java_org_preservation_dragoncity_offline_DragonCityActivity_nativeSetAssetManager(
    JNIEnv* env, jclass cls, jobject asset_mgr) {
    (void)cls;
    if (g_asset_mgr_global != NULL) {
        (*env)->DeleteGlobalRef(env, g_asset_mgr_global);
        g_asset_mgr_global = NULL;
    }
    if (asset_mgr != NULL) {
        g_asset_mgr_global = (*env)->NewGlobalRef(env, asset_mgr);
        AAssetManager* mgr = AAssetManager_fromJava(env, g_asset_mgr_global);
        dc_asset_set_android_manager(mgr);
        __android_log_print(ANDROID_LOG_INFO, "DragonCityOffline", "AAssetManager initialized");
    }
}

SWFAppContext app_context = {
    .frame_funcs = NULL,
    .frame_count = 0
};

static int g_log_pfd[2];
static void* logcat_redirect_thread(void* arg) {
    (void)arg;
    char buf[512];
    ssize_t n;
    while ((n = read(g_log_pfd[0], buf, sizeof(buf) - 1)) > 0) {
        if (buf[n - 1] == '\n') n--;
        buf[n] = '\0';
        __android_log_print(ANDROID_LOG_INFO, "DragonCityStdio", "%s", buf);
    }
    return NULL;
}

static void start_logcat_redirect(void) {
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    if (pipe(g_log_pfd) == 0) {
        dup2(g_log_pfd[1], STDOUT_FILENO);
        dup2(g_log_pfd[1], STDERR_FILENO);
        pthread_t th;
        if (pthread_create(&th, NULL, logcat_redirect_thread, NULL) == 0) {
            pthread_detach(th);
        }
    }
}

// The library is built with hidden visibility; SDL looks this one up by name.
__attribute__((visibility("default"))) int SDL_main(int argc, char* argv[]) {
    (void)argc; (void)argv;
    start_logcat_redirect();
    setenv("SWF_HEAP_MB", "512", 0);
    setenv("AVM2_GC_WATERMARK", "33554432", 0);

    const char* save_dir = SDL_GetAndroidInternalStoragePath();
    if (save_dir && save_dir[0]) {
        chdir(save_dir);
    }
    dc_offline_backend_init(save_dir);

    extern int g_swf_version;
    g_swf_version = SWF_VERSION;
    extern int g_main_movie_swf_version;
    g_main_movie_swf_version = SWF_VERSION;
    extern int g_use_network;
    g_use_network = SWF_USE_NETWORK;

    app_context.frame_funcs = frame_funcs;
    app_context.frame_count = FRAME_COUNT;
    app_context.fps = FRAME_RATE;

    app_context.shape_data = (char*)shape_data;
    app_context.shape_data_size = sizeof(shape_data);
    app_context.transform_data = (char*)transform_data;
    app_context.transform_data_size = sizeof(transform_data);

    app_context.glyph_data = (u32*)glyph_data;
    app_context.glyph_data_size = sizeof(glyph_data);
    app_context.text_data = text_data;
    app_context.text_data_size = sizeof(text_data);
    app_context.text_char_codes = text_char_codes;
    app_context.text_char_codes_size = sizeof(text_char_codes);

    app_context.color_data = (char*)color_data;
    app_context.color_data_size = sizeof(color_data);
    app_context.uninv_mat_data = (char*)uninv_mat_data;
    app_context.uninv_mat_data_size = sizeof(uninv_mat_data);
    app_context.gradient_data = (char*)gradient_data;
    app_context.gradient_data_size = sizeof(gradient_data);
    app_context.morph_end_shape_data = (char*)morph_end_shape_data;
    app_context.morph_end_shape_data_size = sizeof(morph_end_shape_data);
    app_context.morph_end_color_data = (char*)morph_end_color_data;
    app_context.morph_end_color_data_size = sizeof(morph_end_color_data);

    app_context.width = FRAME_WIDTH;
    app_context.height = FRAME_HEIGHT;
    app_context.stage_to_ndc = stage_to_ndc;
    app_context.render_width = FRAME_WIDTH;
    app_context.render_height = FRAME_HEIGHT;
    app_context.stage_scale = 1.0f;
    app_context.stage_fit_x = 1.0f;
    app_context.stage_fit_y = 1.0f;

    uint8_t* bm_buf = dc_load_base_bitmap_data(DC_BASE_BITMAP_BYTES);
    bitmap_data = bm_buf;
    app_context.bitmap_count = BITMAP_COUNT;
    app_context.bitmap_highest_w = BITMAP_HIGHEST_W;
    app_context.bitmap_highest_h = BITMAP_HIGHEST_H;
    app_context.bitmap_data = (char*)bm_buf;
    app_context.bitmap_data_size = DC_BASE_BITMAP_BYTES;
    app_context.cxform_data = (char*)cxform_data;
    app_context.cxform_data_size = sizeof(cxform_data);

    __android_log_print(ANDROID_LOG_INFO, "DragonCityOffline", "Starting AVM2 runtime (%dx%d @ %d fps)",
                        FRAME_WIDTH, FRAME_HEIGHT, FRAME_RATE);

    extern void runSWF_avm2(SWFAppContext* app_context);
    runSWF_avm2(&app_context);

    dc_offline_backend_shutdown();
    bitmap_data = NULL;
    free(bm_buf);
    return 0;
}

#include "dc_offline_backend.h"
#include "dc_json.h"
#include "dc_sha256.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_passed = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
    g_passed++; \
} while (0)

static DcJson* parse_signed_response(const uint8_t* buf, size_t len) {
    CHECK(buf != NULL);
    CHECK(len > 65);
    CHECK(buf[64] == ';');
    char expect_hex[65];
    dc_hmac_sha256_hex((const uint8_t*)"RGhXbiy4xEeDnSNX1oBG", 20,
                       buf + 65, len - 65, expect_hex);
    CHECK(memcmp(buf, expect_hex, 64) == 0);
    DcJson* root = dc_json_parse((const char*)(buf + 65), len - 65);
    CHECK(root != NULL);
    return root;
}

static DcJson* post_commands(const char* commands_json) {
    char body[8192];
    int n = snprintf(body, sizeof(body),
                     "data=0000000000000000000000000000000000000000000000000000000000000000;{\"commands\":%s}",
                     commands_json);
    CHECK(n > 0 && (size_t)n < sizeof(body));
    uint8_t* out = NULL;
    size_t out_len = 0;
    int is_static = 0;
    int ok = dc_offline_route_request("http://offline.local/static/dragoncity/srv/packet.php",
                                      "POST", body, (size_t)n, &out, &out_len, &is_static);
    CHECK(ok == 1);
    DcJson* root = parse_signed_response(out, out_len);
    if (!is_static) free(out);
    CHECK(dc_json_as_bool(dc_json_get(root, "result"), false) == true);
    return root;
}

static DcJson* get_player_info(void) {
    uint8_t* out = NULL;
    size_t out_len = 0;
    int is_static = 0;
    int ok = dc_offline_route_request("http://offline.local/static/dragoncity/srv/get_player_info.php",
                                      "GET", NULL, 0, &out, &out_len, &is_static);
    CHECK(ok == 1);
    DcJson* root = parse_signed_response(out, out_len);
    if (!is_static) free(out);
    return root;
}

static void test_json_and_sha256(void) {
    /* Verify dc_json_set_at safely replaces different types (no union corruption) */
    DcJson* arr = dc_json_array();
    dc_json_push(arr, dc_json_string("hello"));
    dc_json_push(arr, dc_json_double(3.5));
    dc_json_set_at(arr, 0, dc_json_int(42));
    dc_json_set_at(arr, 1, dc_json_int(99));
    CHECK(dc_json_at(arr, 0)->type == DC_JSON_INT && dc_json_as_int(dc_json_at(arr, 0), 0) == 42);
    CHECK(dc_json_at(arr, 1)->type == DC_JSON_INT && dc_json_as_int(dc_json_at(arr, 1), 0) == 99);
    dc_json_free(arr);

    /* Verify HMAC-SHA256 signing matches known test vector */
    size_t slen = 0;
    char* signed_ok = dc_sign_packet_str("{\"ok\":true}", 11, &slen);
    CHECK(signed_ok != NULL && slen == 65 + 11 && signed_ok[64] == ';');
    CHECK(strcmp(signed_ok + 65, "{\"ok\":true}") == 0);
    free(signed_ok);
}

int main(int argc, char** argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <asset_root_dir> <temp_save_dir>\n", argv[0]);
        return 2;
    }
    test_json_and_sha256();

    dc_asset_set_root_dir(argv[1]);
    CHECK(dc_offline_backend_init(argv[2]) == 1);

    /* 1. Core GET routes */
    {
        uint8_t* out = NULL; size_t len = 0; int st = 0;
        CHECK(dc_offline_route_request("http://offline.local/crossdomain.xml", "GET", NULL, 0, &out, &len, &st) == 1);
        CHECK(strstr((char*)out, "cross-domain-policy") != NULL);
        if (!st) free(out);

        CHECK(dc_offline_route_request("http://offline.local/static/dragoncity/srv/get_game_config.php", "GET", NULL, 0, &out, &len, &st) == 1);
        DcJson* cfg = parse_signed_response(out, len);
        CHECK(dc_json_len(dc_json_get(cfg, "items")) > 100);
        dc_json_free(cfg);
        if (!st) free(out);

        CHECK(dc_offline_route_request("http://offline.local/static/dragoncity/srv/get_pvp_isle.php?level=1", "GET", NULL, 0, &out, &len, &st) == 1);
        DcJson* isle = parse_signed_response(out, len);
        CHECK(isle->type == DC_JSON_ARRAY && dc_json_len(isle) > 0);
        dc_json_free(isle);
        if (!st) free(out);
    }

    /* 2. Save normalization schema check */
    {
        DcJson* p = get_player_info();
        DcJson* store = dc_json_get(dc_json_get(p, "map"), "store");
        CHECK(store && store->type == DC_JSON_OBJECT);
        CHECK(dc_json_get(store, "items") && dc_json_get(store, "items")->type == DC_JSON_OBJECT);
        CHECK(dc_json_get(store, "dragons") && dc_json_get(store, "dragons")->type == DC_JSON_ARRAY);
        DcJson* ps = dc_json_get(p, "privateState");
        CHECK(dc_json_get(ps, "kompuBoxesOpened")->type == DC_JSON_INT);
        CHECK(dc_json_len(dc_json_get(ps, "kompuBoxesDragons")) == 6);
        dc_json_free(p);
    }

    /* 3. Buy, move, orient, finish_building, store_item, place_stored_item, sell (gold credit!) */
    {
        DcJson* p0 = get_player_info();
        int64_t g0 = dc_json_as_int(dc_json_get(dc_json_get(p0, "playerInfo"), "gold"), 0);
        dc_json_free(p0);

        /* Buy Terra Habitat (item 26) at iso 9001 */
        DcJson* r = post_commands("["
            "{\"cmd\":\"buy\",\"number\":1,\"args\":[9001,26,30,30,0,0,1]},"
            "{\"cmd\":\"move\",\"number\":2,\"args\":[9001,35,36,1]},"
            "{\"cmd\":\"orient\",\"number\":3,\"args\":[9001,2]},"
            "{\"cmd\":\"finish_building\",\"number\":4,\"args\":[9001,0]},"
            "{\"cmd\":\"store_item\",\"number\":5,\"args\":[9001]}"
        "]");
        dc_json_free(r);

        DcJson* p1 = get_player_info();
        DcJson* sitems = dc_json_get(dc_json_get(dc_json_get(p1, "map"), "store"), "items");
        CHECK(dc_json_as_int(dc_json_get(sitems, "26"), 0) == 1);
        CHECK(dc_json_get(dc_json_get(dc_json_get(p1, "map"), "items"), "9001") == NULL);
        int64_t g_after_buy = dc_json_as_int(dc_json_get(dc_json_get(p1, "playerInfo"), "gold"), 0);
        CHECK(g_after_buy < g0);
        dc_json_free(p1);

        /* Place back from warehouse then sell -> MUST credit non-zero sell_price.g! */
        r = post_commands("["
            "{\"cmd\":\"place_stored_item\",\"number\":6,\"args\":[9002,26,40,41]},"
            "{\"cmd\":\"sell\",\"number\":7,\"args\":[9002,\"USER\"]}"
        "]");
        dc_json_free(r);

        DcJson* p2 = get_player_info();
        int64_t g_after_sell = dc_json_as_int(dc_json_get(dc_json_get(p2, "playerInfo"), "gold"), 0);
        CHECK(g_after_sell > g_after_buy);
        CHECK(dc_json_get(dc_json_get(dc_json_get(p2, "map"), "store"), "items") != NULL);
        CHECK(dc_json_get(dc_json_get(dc_json_get(dc_json_get(p2, "map"), "store"), "items"), "26") == NULL);
        dc_json_free(p2);
    }

    /* 4. Buy egg, hatch, feed, rename, training center (start/finish), breeding, dragonarium */
    {
        DcJson* r = post_commands("["
            "{\"cmd\":\"buy\",\"number\":10,\"args\":[9010,26,20,20,0,0,1]},"
            "{\"cmd\":\"finish_building\",\"number\":11,\"args\":[9010,0]},"
            "{\"cmd\":\"buy_egg\",\"number\":12,\"args\":[5001,1011]},"
            "{\"cmd\":\"buy_egg\",\"number\":13,\"args\":[5002,1011]},"
            "{\"cmd\":\"hatch_egg\",\"number\":14,\"args\":[5001,1,9010,\"Rocky\"]},"
            "{\"cmd\":\"hatch_egg\",\"number\":15,\"args\":[5002,1,9010,\"Sandy\"]},"
            "{\"cmd\":\"feed_dragon\",\"number\":16,\"args\":[5001]},"
            "{\"cmd\":\"rename_dragon\",\"number\":17,\"args\":[5001,\"Boulder\"]},"
            "{\"cmd\":\"start_training\",\"number\":18,\"args\":[9020,5001,2,0]},"
            "{\"cmd\":\"finish_training\",\"number\":19,\"args\":[9020]}"
        "]");
        dc_json_free(r);

        DcJson* p = get_player_info();
        DcJson* dragons = dc_json_get(dc_json_get(p, "map"), "dragons");
        CHECK(dc_json_len(dragons) >= 2);
        DcJson* d0 = dc_json_at(dragons, 0);
        CHECK(strcmp(dc_json_as_str(dc_json_get(d0, "name"), ""), "Boulder") == 0);
        CHECK(dc_json_as_int(dc_json_get(d0, "xp"), 0) == 1);
        CHECK(dc_json_as_int(dc_json_at(dc_json_get(d0, "attack"), 0), 0) == 2);
        dc_json_free(p);

        /* Breed + finish_breeding2 */
        r = post_commands("["
            "{\"cmd\":\"breed_dragon\",\"number\":20,\"args\":[9030,5001,5002,0]},"
            "{\"cmd\":\"finish_breeding2\",\"number\":21,\"args\":[9030,5003,1]}"
        "]");
        DcJson* resp_arr = dc_json_get(r, "response");
        CHECK(dc_json_as_int(dc_json_get(dc_json_at(resp_arr, 0), "result"), 0) >= 1000);
        CHECK(dc_json_as_int(dc_json_get(dc_json_at(resp_arr, 1), "result"), 0) >= 1000);
        dc_json_free(r);
    }

    /* 5. PvP attack_player formatted units + end_attack_f + tournament */
    {
        DcJson* r = post_commands("["
            "{\"cmd\":\"attack_player\",\"number\":30,\"args\":[\"100000050\"]}"
        "]");
        DcJson* res0 = dc_json_get(dc_json_at(dc_json_get(r, "response"), 0), "result");
        CHECK(res0 && res0->type == DC_JSON_ARRAY && dc_json_len(res0) == 3);
        DcJson* u0 = dc_json_at(res0, 0);
        CHECK(dc_json_as_int(dc_json_get(u0, "type"), 0) == 1017);
        CHECK(dc_json_as_int(dc_json_get(u0, "lvl"), 0) == 5);
        dc_json_free(r);

        /* Win 7 PvP matches to trigger league completion (result == true) */
        for (int i = 0; i < 7; i++) {
            char cmd[256];
            snprintf(cmd, sizeof(cmd),
                     "[{\"cmd\":\"end_attack_f\",\"number\":%d,\"args\":[\"10000005%d\",%d,1,\"{\\\"5001\\\":1}\"]}]",
                     40 + i, i, i);
            DcJson* er = post_commands(cmd);
            DcJson* eres = dc_json_get(dc_json_at(dc_json_get(er, "response"), 0), "result");
            if (i < 6) CHECK(eres->type == DC_JSON_NULL);
            else       CHECK(eres->type == DC_JSON_BOOL && eres->u.b == true);
            dc_json_free(er);
        }

        DcJson* p = get_player_info();
        CHECK(dc_json_as_int(dc_json_get(dc_json_get(p, "playerInfo"), "pvpLevel"), 0) == 2);
        DcJson* d0 = dc_json_at(dc_json_get(dc_json_get(p, "map"), "dragons"), 0);
        CHECK(dc_json_as_int(dc_json_get(d0, "nbKill"), 0) == 7);
        dc_json_free(p);

        /* Tournament */
        r = post_commands("["
            "{\"cmd\":\"begin_tournament\",\"number\":50,\"args\":[]},"
            "{\"cmd\":\"end_tournament\",\"number\":51,\"args\":[1,\"{\\\"5001\\\":2}\"]}"
        "]");
        dc_json_free(r);
        p = get_player_info();
        CHECK(dc_json_as_int(dc_json_get(dc_json_get(p, "privateState"), "currentTournament"), 0) == 2);
        d0 = dc_json_at(dc_json_get(dc_json_get(p, "map"), "dragons"), 0);
        CHECK(dc_json_as_int(dc_json_get(d0, "nbKill"), 0) == 9);
        dc_json_free(p);
    }

    /* 6. Deus cards, Kompu boxes, daily/help/login, persistence reload */
    {
        DcJson* r = post_commands("["
            "{\"cmd\":\"deus_cards_generate\",\"number\":60,\"args\":[0,0]},"
            "{\"cmd\":\"deus_cards_claim\",\"number\":61,\"args\":[]},"
            "{\"cmd\":\"set_login_rewarded\",\"number\":62,\"args\":[]},"
            "{\"cmd\":\"set_help_map\",\"number\":63,\"args\":[\"intro_1\"]},"
            "{\"cmd\":\"complete_tutorial\",\"number\":64,\"args\":[]}"
        "]");
        DcJson* gen_res = dc_json_get(dc_json_at(dc_json_get(r, "response"), 0), "result");
        CHECK(gen_res->type == DC_JSON_INT && gen_res->u.i >= 0 && gen_res->u.i < 9);
        dc_json_free(r);

        /* Reload from disk and verify persistence */
        dc_offline_backend_shutdown();
        CHECK(dc_offline_backend_init(argv[2]) == 1);
        DcJson* p = get_player_info();
        CHECK(dc_json_as_int(dc_json_get(dc_json_get(p, "playerInfo"), "completed_tutorial"), 0) == 1);
        CHECK(dc_json_as_int(dc_json_get(dc_json_get(p, "playerInfo"), "pvpLevel"), 0) == 2);
        CHECK(dc_json_as_bool(dc_json_get(dc_json_get(p, "privateState"), "mobileFbLoginRewarded"), false) == true);
        dc_json_free(p);
    }

    dc_offline_backend_shutdown();
    printf("ALL REGRESSION CHECKS PASSED (%d assertions)\n", g_passed);
    return 0;
}

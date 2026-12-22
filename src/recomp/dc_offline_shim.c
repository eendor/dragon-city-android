#include "dc_offline_shim.h"
#include <stdio.h>
#include <string.h>

void dc_offline_init(DcOfflineState* state) {
    if (!state) return;
    state->gold = 10000;
    state->food = 5000;
    state->gems = 100;
    state->tick = 0;
    state->offline_mode = true;
}

int dc_offline_handle_rpc(DcOfflineState* state, const char* method, const char* payload_json, char* out_buf, int out_cap) {
    (void)payload_json;
    if (!state || !out_buf || out_cap <= 0) return -1;
    state->tick++;
    if (method && strcmp(method, "get_state") == 0) {
        return snprintf(out_buf, (size_t)out_cap,
            "{\"ok\":true,\"offline\":true,\"gold\":%u,\"food\":%u,\"gems\":%u,\"tick\":%u}",
            state->gold, state->food, state->gems, state->tick);
    }
    return snprintf(out_buf, (size_t)out_cap,
        "{\"ok\":true,\"offline\":true,\"method\":\"%s\",\"tick\":%u}",
        method ? method : "noop", state->tick);
}

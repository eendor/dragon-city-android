/* Regression test of the extracted clip trees: runs the runtime's own parser on
 * the shipped clips.tsv and checks every clip the game scripts reach for. */
#include "dc_clips.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(c, ...) do { checks++; if (!(c)) { failures++; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); puts(""); } } while (0)

static int child(const DcClip* c, int parent, const char* name)
{
    for (uint32_t i = 0; i < c->node_count; i++)
        if (c->nodes[i].parent == parent && c->nodes[i].name && !strcmp(c->nodes[i].name, name)) return (int) i;
    return -2;
}

int main(int argc, char** argv)
{
    if (argc < 3) return 2;
    FILE* f = fopen(argv[1], "rb");
    if (!f) return 2;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    rewind(f);
    char* text = malloc((size_t) n);           /* exact size: parser must not need a NUL */
    if (!text || fread(text, 1, (size_t) n, f) != (size_t) n) return 2;
    fclose(f);
    size_t loaded = dc_clips_load(text, (size_t) n);
    free(text);                                /* parser must own its strings */
    CHECK(loaded == dc_clips_count() && loaded >= 60, "loaded %zu", loaded);
    CHECK(dc_clips_find("no_such_sprite") == NULL, "bogus find");

    /* IsoTerrain.setGraphic does `bmd.hit.alpha = 0` on the sprite itself. When
     * hit was one level down this threw and the game never finished loading. */
    DcClip* t = dc_clips_find("terreno");
    CHECK(t != NULL, "terreno missing");
    if (t) {
        CHECK(t->art == DC_CLIP_ART_NONE, "terreno art %d", t->art);
        CHECK(child(t, -1, "hit") >= 0, "terreno.hit must be on the sprite itself");
    }
    int routes = 0, farms = 0, effects = 0;
    for (size_t i = 0; i < dc_clips_count(); i++) {
        DcClip* c = dc_clips_at(i);
        CHECK(dc_clips_find(c->sprite) == c, "%s not found by name", c->sprite);
        CHECK(c->art >= -2 && c->art < (int) c->node_count, "%s art", c->sprite);
        for (uint32_t k = 0; k < c->node_count; k++) {
            DcClipNode* d = &c->nodes[k];
            CHECK(d->parent < (int) k && d->parent >= -1, "%s node %u parent %d", c->sprite, k, d->parent);
            CHECK(d->frames >= 1 && d->frames <= 65535, "%s node %u frames %u", c->sprite, k, d->frames);
            CHECK(isfinite(d->a + d->b + d->c + d->d + d->tx + d->ty), "%s node %u matrix", c->sprite, k);
            for (DcClipFill* p = d->fills; p; p = p->next)
                CHECK(p->point_count >= 3 && p->alpha >= 0 && p->alpha <= 1, "%s node %u fill", c->sprite, k);
            for (DcClipPicture* p = d->pictures; p; p = p->next) {
                if (!strcmp(p->stem, "-")) { CHECK(p->frame > 0, "%s blank without frame", c->sprite); continue; }
                char path[1024];
                snprintf(path, sizeof path, "%s/%s.png", argv[2], p->stem);
                FILE* g = fopen(path, "rb");
                CHECK(g != NULL, "missing %s", path);
                if (g) fclose(g);
                CHECK(p->png_w > 0 && p->png_h > 0 && p->w > 0 && p->h > 0, "%s size", p->stem);
                CHECK(p->frame >= 0 && p->frame <= (int) d->frames, "%s frame %d", p->stem, p->frame);
            }
            if (d->motion_count)
                CHECK(d->parent >= 0 && d->motion_count == c->nodes[d->parent].frames, "%s node %u motion", c->sprite, k);
            /* traceRoute steps through every frame of a route reading beacon.x/y */
            if (d->parent >= 0 && c->nodes[d->parent].name && !strcmp(c->nodes[d->parent].name, "routes")) {
                int b = child(c, (int) k, "beacon");
                routes++;
                CHECK(b >= 0, "%s route %s has no beacon", c->sprite, d->name ? d->name : "?");
                if (b >= 0 && d->frames > 1) CHECK(c->nodes[b].motion_count == d->frames, "%s beacon does not move", c->sprite);
            }
            if (d->name && !strcmp(d->name, "plants")) {
                farms++;
                CHECK(d->frames > 1 && d->pictures != NULL, "%s has no crop stages", c->sprite);
            }
        }
        if (!strncmp(c->sprite, "d.", 2)) {
            /* Unit waits for child 0 to reach a late frame; a 0/1-frame effect
             * would never call back and the fight would freeze. */
            DcClipNode* d = c->nodes;
            int seen = 0;
            effects++;
            CHECK(c->node_count == 1 && d->parent == -1 && d->frames >= 10, "%s frames", c->sprite);
            for (DcClipPicture* p = d->pictures; p; p = p->next) seen += strcmp(p->stem, "-") != 0;
            CHECK(seen >= 3, "%s shows only %d pictures", c->sprite, seen);
        }
        if (!strncmp(c->sprite, "island_", 7)) {
            int b = child(c, -1, "bigTiles"), tiles = 0;
            CHECK(b >= 0, "%s has no bigTiles", c->sprite);
            for (uint32_t k = 0; b >= 0 && k < c->node_count; k++)
                tiles += c->nodes[k].parent == b && c->nodes[k].name && c->nodes[k].name[0] == 't';
            CHECK(tiles > 0, "%s bigTiles has no land tiles", c->sprite);
        }
    }
    CHECK(routes > 0, "no routes");
    CHECK(farms > 0, "no farms");
    CHECK(effects == 31, "%d combat effects, expected 31", effects);
    printf("clip trees: %zu sprites, %d routes, %d farms, %d effects, %d checks, %d failed\n", loaded, routes, farms, effects, checks, failures);
    return failures != 0;
}

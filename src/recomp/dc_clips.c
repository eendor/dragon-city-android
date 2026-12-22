#include "dc_clips.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static DcClip* g_clips;
static size_t g_count, g_cap;

static char* dup_str(const char* s)
{
    size_t n = strlen(s) + 1;
    char* p = (char*) malloc(n);
    if (p != NULL) memcpy(p, s, n);
    return p;
}

/* "x,y<TAB>x,y..." -> float pairs. */
static uint32_t parse_pairs(const char* s, float** out)
{
    uint32_t cap = 1, n = 0;
    for (const char* p = s; *p; p++) cap += (*p == '\t');
    float* xy = (float*) malloc((size_t) cap * 2 * sizeof(float));
    *out = xy;
    if (xy == NULL) return 0;
    while (*s && n < cap)
    {
        char* e;
        float x = strtof(s, &e);
        if (e == s || *e != ',') break;
        s = e + 1;
        float y = strtof(s, &e);
        if (e == s) break;
        xy[n * 2] = x;
        xy[n * 2 + 1] = y;
        n++;
        s = (*e == '\t') ? e + 1 : e;
        if (*e != '\t') break;
    }
    return n;
}

static int cmp_clip(const void* a, const void* b)
{
    return strcmp(((const DcClip*) a)->sprite, ((const DcClip*) b)->sprite);
}

static void parse_line(char* s)
{
    char name[128], art[16];
    int idx, off = 0;
    if (s[0] == 'S')
    {
        if (sscanf(s, "S\t%127[^\t]\t%15s", name, art) != 2) return;
        if (g_count == g_cap)
        {
            size_t cap = g_cap ? g_cap * 2 : 64;
            DcClip* n = (DcClip*) realloc(g_clips, cap * sizeof(DcClip));
            if (n == NULL) return;
            g_clips = n;
            g_cap = cap;
        }
        DcClip* c = &g_clips[g_count];
        memset(c, 0, sizeof(*c));
        c->sprite = dup_str(name);
        if (c->sprite == NULL) return;
        c->art = art[0] == 'R' ? DC_CLIP_ART_ROOT
               : art[0] == '-' ? DC_CLIP_ART_NONE : atoi(art);
        g_count++;
        return;
    }
    if (g_count == 0) return;
    DcClip* c = &g_clips[g_count - 1];
    if (s[0] == 'N')
    {
        DcClipNode nd;
        memset(&nd, 0, sizeof(nd));
        if (sscanf(s, "N\t%d\t%d\t%127[^\t]\t%lf\t%lf\t%lf\t%lf\t%lf\t%lf\t%u",
                   &idx, &nd.parent, name, &nd.a, &nd.b, &nd.c, &nd.d,
                   &nd.tx, &nd.ty, &nd.frames) != 10) return;
        if (idx != (int) c->node_count || nd.parent < -1 || nd.parent >= idx) return;
        DcClipNode* n = (DcClipNode*) realloc(c->nodes, (size_t) (idx + 1) * sizeof(nd));
        if (n == NULL) return;
        c->nodes = n;
        nd.name = strcmp(name, "-") == 0 ? NULL : dup_str(name);
        if (nd.frames < 1) nd.frames = 1;
        if (nd.frames > 65535) nd.frames = 65535;
        n[idx] = nd;
        c->node_count++;
        return;
    }
    if (sscanf(s + 1, "\t%d\t%n", &idx, &off) != 1 || off == 0
        || idx < 0 || (uint32_t) idx >= c->node_count) return;
    DcClipNode* nd = &c->nodes[idx];
    const char* rest = s + 1 + off;
    if (s[0] == 'M' && nd->motion == NULL)
    {
        nd->motion_count = parse_pairs(rest, &nd->motion);
    }
    else if (s[0] == 'F')
    {
        unsigned rgb, alpha;
        if (sscanf(rest, "%x\t%u\t%n", &rgb, &alpha, &off) != 2) return;
        DcClipFill* f = (DcClipFill*) calloc(1, sizeof(*f));
        if (f == NULL) return;
        f->rgb = rgb;
        f->alpha = alpha / 255.0;
        f->point_count = parse_pairs(rest + off, &f->xy);
        DcClipFill** tail = &nd->fills;
        while (*tail != NULL) tail = &(*tail)->next;
        *tail = f;
    }
    else if (s[0] == 'P')
    {
        DcClipPicture p;
        memset(&p, 0, sizeof(p));
        if (sscanf(rest, "%d\t%127[^\t]\t%lf\t%lf\t%lf\t%lf\t%d\t%d", &p.frame, name,
                   &p.x, &p.y, &p.w, &p.h, &p.png_w, &p.png_h) != 8
            || p.png_w < 1 || p.png_h < 1) return;
        DcClipPicture* q = (DcClipPicture*) malloc(sizeof(*q));
        if (q == NULL) return;
        *q = p;
        q->stem = dup_str(name);
        if (q->stem == NULL) { free(q); return; }
        DcClipPicture** tail = &nd->pictures;
        while (*tail != NULL) tail = &(*tail)->next;
        *tail = q;
    }
}

size_t dc_clips_load(const char* text, size_t len)
{
    if (g_count != 0 || text == NULL) return g_count;
    char* buf = (char*) malloc(len + 1);
    if (buf == NULL) return 0;
    memcpy(buf, text, len);
    buf[len] = '\0';
    for (char* p = buf; *p; )
    {
        size_t n = strcspn(p, "\r\n");
        char* next = p + n + (p[n] != '\0');
        p[n] = '\0';
        if (n > 0) parse_line(p);
        p = next;
    }
    free(buf);
    if (g_count > 1) qsort(g_clips, g_count, sizeof(DcClip), cmp_clip);
    return g_count;
}

DcClip* dc_clips_find(const char* sprite)
{
    size_t lo = 0, hi = g_count;
    if (sprite == NULL) return NULL;
    while (lo < hi)
    {
        size_t mid = lo + (hi - lo) / 2;
        int r = strcmp(g_clips[mid].sprite, sprite);
        if (r == 0) return &g_clips[mid];
        if (r < 0) lo = mid + 1; else hi = mid;
    }
    return NULL;
}

size_t dc_clips_count(void) { return g_count; }
DcClip* dc_clips_at(size_t i) { return i < g_count ? &g_clips[i] : NULL; }

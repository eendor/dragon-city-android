#ifndef DC_CLIPS_H
#define DC_CLIPS_H
/* Real child-clip trees of the original sprite SWFs (scripts/extract_clips.py).
 * Free-standing: no AVM2 dependency, so the host regression test can run it. */
#include <stddef.h>
#include <stdint.h>

enum { DC_CLIP_ART_ROOT = -1, DC_CLIP_ART_NONE = -2 };

typedef struct DcClipFill {
    struct DcClipFill* next;
    uint32_t rgb;
    double alpha;            /* 0..1 */
    uint32_t point_count;
    float* xy;               /* point_count pairs, px */
} DcClipFill;

typedef struct DcClipPicture {
    struct DcClipPicture* next;
    int frame;               /* 1-based frame it shows on, 0 = always */
    char* stem;              /* swf_clips/<stem>.png */
    double x, y, w, h;
    int png_w, png_h;
    void* bitmap_data;       /* runtime cache (GC root), owned by the runtime */
    int load_tried;
} DcClipPicture;

typedef struct DcClipNode {
    int parent;              /* index in DcClip.nodes, -1 = the sprite itself */
    char* name;              /* NULL = unnamed */
    double a, b, c, d, tx, ty;
    uint32_t frames;
    uint32_t motion_count;   /* positions per frame of the PARENT */
    float* motion;           /* motion_count pairs, px */
    DcClipFill* fills;       /* in draw order */
    DcClipPicture* pictures;
    const void* timeline;    /* runtime cache */
} DcClipNode;

typedef struct DcClip {
    char* sprite;
    int art;                 /* node index, DC_CLIP_ART_ROOT or DC_CLIP_ART_NONE */
    uint32_t node_count;
    DcClipNode* nodes;       /* parents always precede their children */
} DcClip;

/* Parse clips.tsv. Returns the number of sprites loaded, 0 on failure. */
size_t dc_clips_load(const char* text, size_t len);
DcClip* dc_clips_find(const char* sprite);
size_t dc_clips_count(void);
DcClip* dc_clips_at(size_t i);
#endif

// Fast C splitter for SWFRecomp draws.c -> raw .bin assets + .incbin rodata
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>

typedef enum { K_NONE = 0, K_U8, K_U16, K_U32, K_F32 } Kind;

typedef struct {
    const char *name;
    Kind kind;
    int external;
    int align;
    uint64_t count;
    FILE *out;
} Target;

static Target targets[] = {
    {"shape_data",         K_U32, 0, 16, 0, NULL},
    {"transform_data",     K_F32, 0, 16, 0, NULL},
    {"gradient_data",      K_U8,  0, 16, 0, NULL},
    {"path_data",          K_F32, 0, 16, 0, NULL},
    {"stroke_centre_data", K_U32, 0, 16, 0, NULL},
    {"stroke_snap_data",   K_U8,  0, 16, 0, NULL},
    {"text_data",          K_U32, 0, 16, 0, NULL},
    {"text_char_codes",    K_U16, 0, 16, 0, NULL},
    {"uninv_mat_data",     K_F32, 0, 16, 0, NULL},
    {"cxform_data",        K_F32, 0, 16, 0, NULL},
    {"bitmap_data",        K_U8,  1, 16, 0, NULL},
};
static const int N_TARGETS = (int)(sizeof(targets) / sizeof(targets[0]));

static unsigned char wbuf[1 << 20];
static size_t wpos = 0;

static void flush_buf(FILE *f) {
    if (wpos > 0) {
        if (fwrite(wbuf, 1, wpos, f) != wpos) {
            perror("fwrite");
            exit(1);
        }
        wpos = 0;
    }
}

static inline void emit_byte(FILE *f, uint8_t b) {
    wbuf[wpos++] = b;
    if (wpos == sizeof(wbuf)) flush_buf(f);
}

static inline void emit_bytes(FILE *f, const void *p, size_t n) {
    if (wpos + n > sizeof(wbuf)) flush_buf(f);
    memcpy(wbuf + wpos, p, n);
    wpos += n;
}

static int parse_decl(const char *line, char *name_out, size_t cap) {
    const char *p = line;
    if (strncmp(p, "u32 ", 4) == 0) p += 4;
    else if (strncmp(p, "u8 ", 3) == 0) p += 3;
    else if (strncmp(p, "u16 ", 4) == 0) p += 4;
    else if (strncmp(p, "float ", 6) == 0) p += 6;
    else if (strncmp(p, "unsigned char ", 14) == 0) p += 14;
    else return 0;
    while (*p == ' ' || *p == '\t') p++;
    size_t n = 0;
    while (isalnum((unsigned char)*p) || *p == '_') {
        if (n + 1 < cap) name_out[n++] = *p;
        p++;
    }
    name_out[n] = '\0';
    if (n == 0 || *p != '[') return 0;
    if (!strchr(p, '=')) return 0;
    return 1;
}

static void parse_numbers(const char *s, Target *t) {
    const char *p = s;
    while (*p) {
        while (*p && !(isdigit((unsigned char)*p) || *p == '-' || *p == '+' || *p == '.')) p++;
        if (!*p) break;
        // Skip comments or identifiers
        if (t->kind == K_U8 || t->kind == K_U16 || t->kind == K_U32) {
            char *end = NULL;
            unsigned long v = strtoul(p, &end, 0);
            if (end == p) { p++; continue; }
            if (t->kind == K_U8) emit_byte(t->out, (uint8_t)(v & 0xFF));
            else if (t->kind == K_U16) { uint16_t u = (uint16_t)v; emit_bytes(t->out, &u, 2); }
            else { uint32_t u = (uint32_t)v; emit_bytes(t->out, &u, 4); }
            t->count++;
            p = end;
        } else {
            char *end = NULL;
            float fv = 0.0f;
            if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
                uint32_t u = (uint32_t)strtoul(p, &end, 16);
                memcpy(&fv, &u, 4);
            } else {
                fv = strtof(p, &end);
            }
            if (end == p) { p++; continue; }
            emit_bytes(t->out, &fv, 4);
            t->count++;
            p = end;
        }
    }
}

int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "Usage: %s <draws.c> <out_fast_dir> <asset_dir> [bitmap_bin_name]\n", argv[0]);
        return 1;
    }
    const char *src_path = argv[1];
    const char *out_dir = argv[2];
    const char *asset_dir = argv[3];
    const char *bm_name = argc >= 5 ? argv[4] : "dc_base_bitmap_data.bin";

    FILE *src = fopen(src_path, "rb");
    if (!src) { perror("open src"); return 1; }
    static char io_buf[4 << 20];
    setvbuf(src, io_buf, _IOFBF, sizeof(io_buf));

    char path[1024];
    snprintf(path, sizeof(path), "%s/draws_meta.c", out_dir);
    FILE *meta = fopen(path, "wb");
    snprintf(path, sizeof(path), "%s/draws_rodata.S", out_dir);
    FILE *asmf = fopen(path, "wb");
    if (!meta || !asmf) { perror("open meta/asm"); return 1; }
    fprintf(asmf, ".section .rodata,\"a\",%%progbits\n");

    char line[65536];
    Target *cur = NULL;
    char name[128];

    while (fgets(line, sizeof(line), src)) {
        if (!cur) {
            if (parse_decl(line, name, sizeof(name))) {
                for (int i = 0; i < N_TARGETS; i++) {
                    if (strcmp(targets[i].name, name) == 0) {
                        cur = &targets[i];
                        if (cur->external) {
                            snprintf(path, sizeof(path), "%s/%s", asset_dir, bm_name);
                        } else {
                            snprintf(path, sizeof(path), "%s/%s.bin", out_dir, cur->name);
                            fprintf(asmf, ".balign %d\n.globl %s\n.type %s, %%object\n%s:\n    .incbin \"%s.bin\"\n",
                                    cur->align, cur->name, cur->name, cur->name, cur->name);
                        }
                        cur->out = fopen(path, "wb");
                        if (!cur->out) { perror(path); return 1; }
                        cur->count = 0;
                        wpos = 0;
                        const char *brace = strchr(line, '{');
                        if (brace) {
                            parse_numbers(brace + 1, cur);
                            if (strstr(brace, "};")) {
                                flush_buf(cur->out);
                                fclose(cur->out);
                                cur->out = NULL;
                                if (!cur->external) fprintf(asmf, ".size %s, . - %s\n", cur->name, cur->name);
                                printf("Extracted %s: %llu elems\n", cur->name, (unsigned long long)cur->count);
                                fflush(stdout);
                                cur = NULL;
                            }
                        }
                        break;
                    }
                }
                if (cur) continue;
            }
            fputs(line, meta);
        } else {
            parse_numbers(line, cur);
            if (strstr(line, "};")) {
                flush_buf(cur->out);
                fclose(cur->out);
                cur->out = NULL;
                if (!cur->external) fprintf(asmf, ".size %s, . - %s\n", cur->name, cur->name);
                printf("Extracted %s: %llu elems\n", cur->name, (unsigned long long)cur->count);
                fflush(stdout);
                cur = NULL;
            }
        }
    }
    fclose(src);
    fclose(meta);
    fclose(asmf);
    return 0;
}

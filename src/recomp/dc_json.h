#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DC_JSON_NULL = 0,
    DC_JSON_BOOL,
    DC_JSON_INT,
    DC_JSON_DOUBLE,
    DC_JSON_STRING,
    DC_JSON_ARRAY,
    DC_JSON_OBJECT
} DcJsonType;

typedef struct DcJson DcJson;

typedef struct {
    char* key;
    DcJson* val;
} DcJsonKV;

struct DcJson {
    DcJsonType type;
    union {
        bool b;
        int64_t i;
        double d;
        char* s;
        struct {
            DcJson** items;
            size_t len;
            size_t cap;
        } arr;
        struct {
            DcJsonKV* entries;
            size_t len;
            size_t cap;
        } obj;
    } u;
};

/* Constructors & lifecycle */
DcJson* dc_json_null(void);
DcJson* dc_json_bool(bool b);
DcJson* dc_json_int(int64_t i);
DcJson* dc_json_double(double d);
DcJson* dc_json_string(const char* s);
DcJson* dc_json_string_n(const char* s, size_t n);
DcJson* dc_json_array(void);
DcJson* dc_json_object(void);
DcJson* dc_json_clone(const DcJson* v);
void    dc_json_free(DcJson* v);

/* Parse & serialize */
DcJson* dc_json_parse(const char* text, size_t len);
char*   dc_json_stringify(const DcJson* v, size_t* out_len);

/* Accessors */
DcJson*     dc_json_get(const DcJson* obj, const char* key);
DcJson*     dc_json_at(const DcJson* arr, size_t idx);
size_t      dc_json_len(const DcJson* v);
int64_t     dc_json_as_int(const DcJson* v, int64_t def);
double      dc_json_as_double(const DcJson* v, double def);
const char* dc_json_as_str(const DcJson* v, const char* def);
bool        dc_json_as_bool(const DcJson* v, bool def);

/* Mutators */
void dc_json_set(DcJson* obj, const char* key, DcJson* val); /* takes ownership of val */
void dc_json_set_int(DcJson* obj, const char* key, int64_t val);
void dc_json_set_double(DcJson* obj, const char* key, double val);
void dc_json_set_str(DcJson* obj, const char* key, const char* val);
void dc_json_set_bool(DcJson* obj, const char* key, bool val);
bool dc_json_del(DcJson* obj, const char* key);
void dc_json_push(DcJson* arr, DcJson* val); /* takes ownership of val */
void dc_json_set_at(DcJson* arr, size_t idx, DcJson* val); /* takes ownership of val; replaces existing */
DcJson* dc_json_remove_at(DcJson* arr, size_t idx); /* caller owns returned */
DcJson* dc_json_get_or_create_obj(DcJson* obj, const char* key);
DcJson* dc_json_get_or_create_arr(DcJson* obj, const char* key);

#ifdef __cplusplus
}
#endif

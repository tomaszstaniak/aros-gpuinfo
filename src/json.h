/*
 * GPUInfo: the report as an ordered JSON tree.
 *
 * One collection builds one tree; the text report, the JSON file, the
 * window and the comparison all read the same tree, and a saved report is
 * loaded back into the same form. Members keep the order they were added
 * in, so output is deterministic.
 *
 * Strings are kept as the bytes the system gave us (the local 8-bit
 * character set). On output a byte above 0x7f becomes \u00XX, so the file
 * is plain ASCII and valid JSON; reading it back gives the same bytes.
 */
#ifndef GPUINFO_JSON_H
#define GPUINFO_JSON_H

#include <stddef.h>

typedef enum
{
    GJ_NULL,
    GJ_BOOL,
    GJ_INT,
    GJ_REAL,    /* a number with a fraction or exponent, kept as its text */
    GJ_STR,
    GJ_ARR,
    GJ_OBJ
} gj_type;

typedef struct gj gj;
struct gj
{
    gj_type     type;
    char       *key;            /* set when the node is a member of an object */
    long long   i;              /* GJ_INT, GJ_BOOL */
    char       *s;              /* GJ_STR, GJ_REAL */
    gj         *first, *last;   /* children of GJ_ARR / GJ_OBJ */
    gj         *next;
    size_t      count;
};

/* Constructors. A NULL string makes a JSON null. All return NULL only when
   memory runs out; adding a NULL child is ignored, so chains stay simple. */
gj *gj_null(void);
gj *gj_bool(int b);
gj *gj_int(long long i);
gj *gj_str(const char *s);
gj *gj_strn(const char *s, size_t n);
gj *gj_strf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
/* A number with a fixed count of decimals (0 to 6) */
gj *gj_real(double v, int decimals);
gj *gj_arr(void);
gj *gj_obj(void);

/* Append; return the child (or NULL). gj_set replaces nothing: keys are
   expected to be unique because the collector adds each key once. */
gj *gj_set(gj *obj, const char *key, gj *val);
/* Like gj_set, but an existing member of that name is replaced in place */
gj *gj_put(gj *obj, const char *key, gj *val);
/* Remove a member; nothing happens when it is absent */
void gj_remove(gj *obj, const char *key);
gj *gj_push(gj *arr, gj *val);

/* Shorthands for objects */
gj *gj_set_str(gj *obj, const char *key, const char *s);
gj *gj_set_int(gj *obj, const char *key, long long i);
gj *gj_set_bool(gj *obj, const char *key, int b);
gj *gj_set_obj(gj *obj, const char *key);
gj *gj_set_arr(gj *obj, const char *key);

void gj_free(gj *n);
gj *gj_clone(const gj *n);

/* Lookups; tolerate NULL and wrong types */
gj *gj_get(const gj *obj, const char *key);
gj *gj_path(const gj *root, const char *dotted);   /* "system.exec" */
const char *gj_sval(const gj *n);                  /* string or NULL */
const char *gj_get_s(const gj *obj, const char *key);
int gj_get_i(const gj *obj, const char *key, long long *out);
int gj_is_true(const gj *n);
gj *gj_at(const gj *arr, size_t index);

/* Output. The writer calls out() with chunks; it returns 0 on failure,
   which stops the writing and makes gj_write return 0. */
typedef int (*gj_out_fn)(void *ud, const char *buf, size_t len);
int gj_write(const gj *n, int indent, gj_out_fn out, void *ud);
/* Into a malloc'd, NUL-terminated buffer */
char *gj_to_string(const gj *n, int indent, size_t *len);

/* Input. Limits: depth 64, 16 MB of text. On error returns NULL and puts
   a message with the byte offset into err. */
gj *gj_parse(const char *text, size_t len, char *err, size_t errlen);

#endif

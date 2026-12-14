/*
 * GPUInfo: the report tree, its writer and its parser. See json.h.
 */
#include "json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GJ_MAX_DEPTH 64
#define GJ_MAX_TEXT  (16u * 1024u * 1024u)

static char *dupn(const char *s, size_t n)
{
    char *d = malloc(n + 1);
    if (d)
    {
        memcpy(d, s, n);
        d[n] = 0;
    }
    return d;
}

static gj *node(gj_type t)
{
    gj *n = calloc(1, sizeof(*n));
    if (n)
        n->type = t;
    return n;
}

gj *gj_null(void) { return node(GJ_NULL); }

gj *gj_bool(int b)
{
    gj *n = node(GJ_BOOL);
    if (n)
        n->i = b ? 1 : 0;
    return n;
}

gj *gj_int(long long i)
{
    gj *n = node(GJ_INT);
    if (n)
        n->i = i;
    return n;
}

gj *gj_strn(const char *s, size_t len)
{
    gj *n;
    if (!s)
        return gj_null();
    n = node(GJ_STR);
    if (n && !(n->s = dupn(s, len)))
    {
        free(n);
        n = NULL;
    }
    return n;
}

gj *gj_str(const char *s)
{
    return s ? gj_strn(s, strlen(s)) : gj_null();
}

gj *gj_strf(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return gj_str(buf);
}

gj *gj_real(double v, int decimals)
{
    char buf[64];
    gj *n;
    if (decimals < 0)
        decimals = 0;
    if (decimals > 6)
        decimals = 6;
    if (v != v || v > 1e15 || v < -1e15)
        return gj_null();
    snprintf(buf, sizeof(buf), "%.*f", decimals, v);
    if (!decimals)
        return gj_int((long long)(v < 0 ? v - 0.5 : v + 0.5));
    if (!(n = node(GJ_REAL)))
        return NULL;
    if (!(n->s = strdup(buf)))
    {
        free(n);
        return NULL;
    }
    return n;
}

gj *gj_arr(void) { return node(GJ_ARR); }
gj *gj_obj(void) { return node(GJ_OBJ); }

static void append(gj *parent, gj *child)
{
    if (parent->last)
        parent->last->next = child;
    else
        parent->first = child;
    parent->last = child;
    parent->count++;
}

gj *gj_set(gj *obj, const char *key, gj *val)
{
    if (!val)
        return NULL;
    if (!obj || obj->type != GJ_OBJ || !key)
    {
        gj_free(val);
        return NULL;
    }
    free(val->key);
    if (!(val->key = dupn(key, strlen(key))))
    {
        gj_free(val);
        return NULL;
    }
    append(obj, val);
    return val;
}

void gj_remove(gj *obj, const char *key)
{
    gj *n, *prev = NULL;
    if (!obj || obj->type != GJ_OBJ || !key)
        return;
    for (n = obj->first; n; prev = n, n = n->next)
    {
        if (n->key && !strcmp(n->key, key))
        {
            if (prev)
                prev->next = n->next;
            else
                obj->first = n->next;
            if (obj->last == n)
                obj->last = prev;
            obj->count--;
            n->next = NULL;
            gj_free(n);
            return;
        }
    }
}

gj *gj_put(gj *obj, const char *key, gj *val)
{
    gj *n, *prev = NULL;
    if (!val)
        return NULL;
    if (!obj || obj->type != GJ_OBJ || !key)
    {
        gj_free(val);
        return NULL;
    }
    for (n = obj->first; n; prev = n, n = n->next)
    {
        if (n->key && !strcmp(n->key, key))
        {
            free(val->key);
            val->key = n->key;
            n->key = NULL;
            val->next = n->next;
            if (prev)
                prev->next = val;
            else
                obj->first = val;
            if (obj->last == n)
                obj->last = val;
            n->next = NULL;
            gj_free(n);
            return val;
        }
    }
    return gj_set(obj, key, val);
}

gj *gj_push(gj *arr, gj *val)
{
    if (!val)
        return NULL;
    if (!arr || arr->type != GJ_ARR)
    {
        gj_free(val);
        return NULL;
    }
    append(arr, val);
    return val;
}

gj *gj_set_str(gj *o, const char *k, const char *s) { return gj_set(o, k, gj_str(s)); }
gj *gj_set_int(gj *o, const char *k, long long i) { return gj_set(o, k, gj_int(i)); }
gj *gj_set_bool(gj *o, const char *k, int b) { return gj_set(o, k, gj_bool(b)); }
gj *gj_set_obj(gj *o, const char *k) { return gj_set(o, k, gj_obj()); }
gj *gj_set_arr(gj *o, const char *k) { return gj_set(o, k, gj_arr()); }

void gj_free(gj *n)
{
    while (n)
    {
        gj *next = n->next;
        gj_free(n->first);
        free(n->key);
        free(n->s);
        free(n);
        n = next;
    }
}

static gj *clone1(const gj *n)
{
    gj *c = node(n->type), *ch;
    const gj *src;
    if (!c)
        return NULL;
    c->i = n->i;
    if (n->s && !(c->s = dupn(n->s, strlen(n->s))))
        goto fail;
    if (n->key && !(c->key = dupn(n->key, strlen(n->key))))
        goto fail;
    for (src = n->first; src; src = src->next)
    {
        if (!(ch = clone1(src)))
            goto fail;
        append(c, ch);
    }
    return c;
fail:
    gj_free(c);
    return NULL;
}

gj *gj_clone(const gj *n)
{
    return n ? clone1(n) : NULL;
}

gj *gj_get(const gj *obj, const char *key)
{
    gj *c;
    if (!obj || obj->type != GJ_OBJ || !key)
        return NULL;
    gj *found = NULL;
    /* the last of repeated keys wins, as in most JSON readers (reports
       of GPUInfo 0.1 to 0.3.0-r1 wrote a screen's "driver" twice) */
    for (c = obj->first; c; c = c->next)
        if (c->key && !strcmp(c->key, key))
            found = c;
    return found;
}

gj *gj_path(const gj *root, const char *dotted)
{
    char part[64];
    const gj *n = root;
    while (n && dotted && *dotted)
    {
        size_t len = strcspn(dotted, ".");
        if (len >= sizeof(part))
            return NULL;
        memcpy(part, dotted, len);
        part[len] = 0;
        n = gj_get(n, part);
        dotted += len;
        if (*dotted == '.')
            dotted++;
    }
    return (gj *)n;
}

const char *gj_sval(const gj *n)
{
    return (n && n->type == GJ_STR) ? n->s : NULL;
}

const char *gj_get_s(const gj *obj, const char *key)
{
    return gj_sval(gj_get(obj, key));
}

int gj_get_i(const gj *obj, const char *key, long long *out)
{
    gj *n = gj_get(obj, key);
    if (!n || (n->type != GJ_INT && n->type != GJ_BOOL))
        return 0;
    if (out)
        *out = n->i;
    return 1;
}

int gj_is_true(const gj *n)
{
    return n && (n->type == GJ_BOOL || n->type == GJ_INT) && n->i != 0;
}

gj *gj_at(const gj *arr, size_t index)
{
    gj *c;
    if (!arr || (arr->type != GJ_ARR && arr->type != GJ_OBJ))
        return NULL;
    for (c = arr->first; c && index; c = c->next)
        index--;
    return c;
}

/*** Writer *****************************************************************/

struct wr
{
    gj_out_fn out;
    void *ud;
    int ok;
    char buf[1024];
    size_t used;
};

static void flush(struct wr *w)
{
    if (w->ok && w->used && !w->out(w->ud, w->buf, w->used))
        w->ok = 0;
    w->used = 0;
}

static void put(struct wr *w, const char *s, size_t n)
{
    while (n && w->ok)
    {
        size_t room = sizeof(w->buf) - w->used, take = n < room ? n : room;
        memcpy(w->buf + w->used, s, take);
        w->used += take;
        s += take;
        n -= take;
        if (w->used == sizeof(w->buf))
            flush(w);
    }
}

static void puts_(struct wr *w, const char *s) { put(w, s, strlen(s)); }

static void put_string(struct wr *w, const char *s)
{
    static const char hex[] = "0123456789abcdef";
    const unsigned char *p = (const unsigned char *)s;
    put(w, "\"", 1);
    for (; *p; p++)
    {
        unsigned char c = *p;
        char esc[7];
        switch (c)
        {
        case '"':  puts_(w, "\\\""); continue;
        case '\\': puts_(w, "\\\\"); continue;
        case '\n': puts_(w, "\\n"); continue;
        case '\r': puts_(w, "\\r"); continue;
        case '\t': puts_(w, "\\t"); continue;
        }
        if (c < 0x20 || c >= 0x7f)
        {
            esc[0] = '\\'; esc[1] = 'u'; esc[2] = '0'; esc[3] = '0';
            esc[4] = hex[c >> 4]; esc[5] = hex[c & 15]; esc[6] = 0;
            put(w, esc, 6);
        }
        else
            put(w, (const char *)p, 1);
    }
    put(w, "\"", 1);
}

static void newline(struct wr *w, int indent, int depth)
{
    int i;
    if (indent <= 0)
        return;
    put(w, "\n", 1);
    for (i = 0; i < indent * depth; i++)
        put(w, " ", 1);
}

static void write_node(struct wr *w, const gj *n, int indent, int depth)
{
    char num[32];
    const gj *c;
    switch (n->type)
    {
    case GJ_NULL: puts_(w, "null"); break;
    case GJ_BOOL: puts_(w, n->i ? "true" : "false"); break;
    case GJ_INT:
        snprintf(num, sizeof(num), "%lld", n->i);
        puts_(w, num);
        break;
    case GJ_REAL: puts_(w, n->s ? n->s : "0"); break;
    case GJ_STR: put_string(w, n->s ? n->s : ""); break;
    case GJ_ARR:
    case GJ_OBJ:
        put(w, n->type == GJ_ARR ? "[" : "{", 1);
        for (c = n->first; c; c = c->next)
        {
            newline(w, indent, depth + 1);
            if (n->type == GJ_OBJ)
            {
                put_string(w, c->key ? c->key : "");
                puts_(w, indent > 0 ? ": " : ":");
            }
            write_node(w, c, indent, depth + 1);
            if (c->next)
                put(w, ",", 1);
        }
        if (n->first)
            newline(w, indent, depth);
        put(w, n->type == GJ_ARR ? "]" : "}", 1);
        break;
    }
}

int gj_write(const gj *n, int indent, gj_out_fn out, void *ud)
{
    struct wr w;
    if (!n || !out)
        return 0;
    w.out = out;
    w.ud = ud;
    w.ok = 1;
    w.used = 0;
    write_node(&w, n, indent, 0);
    if (indent > 0)
        put(&w, "\n", 1);
    flush(&w);
    return w.ok;
}

struct membuf
{
    char *p;
    size_t len, cap;
};

static int mem_out(void *ud, const char *buf, size_t len)
{
    struct membuf *m = ud;
    if (m->len + len + 1 > m->cap)
    {
        size_t cap = m->cap ? m->cap : 4096;
        char *np;
        while (cap < m->len + len + 1)
            cap *= 2;
        if (!(np = realloc(m->p, cap)))
            return 0;
        m->p = np;
        m->cap = cap;
    }
    memcpy(m->p + m->len, buf, len);
    m->len += len;
    m->p[m->len] = 0;
    return 1;
}

char *gj_to_string(const gj *n, int indent, size_t *len)
{
    struct membuf m = { NULL, 0, 0 };
    if (!gj_write(n, indent, mem_out, &m))
    {
        free(m.p);
        return NULL;
    }
    if (!m.p)
        m.p = dupn("", 0);
    if (len)
        *len = m.len;
    return m.p;
}

/*** Parser *****************************************************************/

struct rd
{
    const char *p, *start, *end;
    char *err;
    size_t errlen;
    int failed;
};

static void fail(struct rd *r, const char *what)
{
    if (!r->failed && r->err && r->errlen)
        snprintf(r->err, r->errlen, "%s at byte %lu", what, (unsigned long)(r->p - r->start));
    r->failed = 1;
}

static void skip_ws(struct rd *r)
{
    while (r->p < r->end && (*r->p == ' ' || *r->p == '\t' || *r->p == '\n' || *r->p == '\r'))
        r->p++;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* Returns a malloc'd string; \u00XX gives the byte XX, other code points
   are kept as UTF-8 bytes (they only come from files we did not write). */
static char *parse_string(struct rd *r)
{
    struct membuf m = { NULL, 0, 0 };
    if (r->p >= r->end || *r->p != '"')
    {
        fail(r, "string expected");
        return NULL;
    }
    r->p++;
    while (r->p < r->end && *r->p != '"')
    {
        unsigned char c = (unsigned char)*r->p++;
        char ch[4];
        size_t n = 1;
        if (c < 0x20)
        {
            fail(r, "control character in string");
            goto bad;
        }
        if (c == '\\')
        {
            if (r->p >= r->end)
                break;
            c = (unsigned char)*r->p++;
            switch (c)
            {
            case '"': case '\\': case '/': ch[0] = (char)c; break;
            case 'b': ch[0] = '\b'; break;
            case 'f': ch[0] = '\f'; break;
            case 'n': ch[0] = '\n'; break;
            case 'r': ch[0] = '\r'; break;
            case 't': ch[0] = '\t'; break;
            case 'u':
            {
                unsigned v = 0;
                int k, h;
                if (r->end - r->p < 4)
                {
                    fail(r, "short \\u escape");
                    goto bad;
                }
                for (k = 0; k < 4; k++)
                {
                    if ((h = hexval(r->p[k])) < 0)
                    {
                        fail(r, "bad \\u escape");
                        goto bad;
                    }
                    v = v * 16 + (unsigned)h;
                }
                r->p += 4;
                if (v < 0x100)
                    ch[0] = (char)v;
                else if (v < 0x800)
                {
                    ch[0] = (char)(0xc0 | (v >> 6));
                    ch[1] = (char)(0x80 | (v & 0x3f));
                    n = 2;
                }
                else
                {
                    ch[0] = (char)(0xe0 | (v >> 12));
                    ch[1] = (char)(0x80 | ((v >> 6) & 0x3f));
                    ch[2] = (char)(0x80 | (v & 0x3f));
                    n = 3;
                }
                break;
            }
            default:
                fail(r, "bad escape");
                goto bad;
            }
        }
        else
            ch[0] = (char)c;
        if (!mem_out(&m, ch, n))
        {
            fail(r, "out of memory");
            goto bad;
        }
    }
    if (r->p >= r->end)
    {
        fail(r, "unterminated string");
        goto bad;
    }
    r->p++;
    if (!m.p)
        m.p = dupn("", 0);
    return m.p;
bad:
    free(m.p);
    return NULL;
}

static gj *parse_value(struct rd *r, int depth);

static gj *parse_number(struct rd *r)
{
    const char *s = r->p;
    int real = 0, digits = 0;
    gj *n;
    if (r->p < r->end && *r->p == '-')
        r->p++;
    while (r->p < r->end && *r->p >= '0' && *r->p <= '9')
        r->p++, digits++;
    if (r->p < r->end && *r->p == '.')
    {
        real = 1;
        r->p++;
        while (r->p < r->end && *r->p >= '0' && *r->p <= '9')
            r->p++;
    }
    if (r->p < r->end && (*r->p == 'e' || *r->p == 'E'))
    {
        real = 1;
        r->p++;
        if (r->p < r->end && (*r->p == '+' || *r->p == '-'))
            r->p++;
        while (r->p < r->end && *r->p >= '0' && *r->p <= '9')
            r->p++;
    }
    if (!digits)
    {
        fail(r, "bad number");
        return NULL;
    }
    if (real || digits > 18)
    {
        n = node(GJ_REAL);
        if (n && !(n->s = dupn(s, (size_t)(r->p - s))))
        {
            free(n);
            n = NULL;
        }
    }
    else
    {
        char tmp[24];
        memcpy(tmp, s, (size_t)(r->p - s));
        tmp[r->p - s] = 0;
        n = gj_int(strtoll(tmp, NULL, 10));
    }
    if (!n)
        fail(r, "out of memory");
    return n;
}

static int word(struct rd *r, const char *w)
{
    size_t n = strlen(w);
    if ((size_t)(r->end - r->p) >= n && !memcmp(r->p, w, n))
    {
        r->p += n;
        return 1;
    }
    return 0;
}

static gj *parse_container(struct rd *r, int depth, int isobj)
{
    gj *c = isobj ? gj_obj() : gj_arr();
    char close = isobj ? '}' : ']';
    if (!c)
    {
        fail(r, "out of memory");
        return NULL;
    }
    r->p++;
    skip_ws(r);
    if (r->p < r->end && *r->p == close)
    {
        r->p++;
        return c;
    }
    for (;;)
    {
        char *key = NULL;
        gj *v;
        skip_ws(r);
        if (isobj)
        {
            if (!(key = parse_string(r)))
                goto bad;
            skip_ws(r);
            if (r->p >= r->end || *r->p != ':')
            {
                free(key);
                fail(r, "':' expected");
                goto bad;
            }
            r->p++;
        }
        if (!(v = parse_value(r, depth + 1)))
        {
            free(key);
            goto bad;
        }
        if (isobj)
        {
            gj_set(c, key, v);
            free(key);
        }
        else
            gj_push(c, v);
        skip_ws(r);
        if (r->p < r->end && *r->p == ',')
        {
            r->p++;
            continue;
        }
        if (r->p < r->end && *r->p == close)
        {
            r->p++;
            return c;
        }
        fail(r, isobj ? "',' or '}' expected" : "',' or ']' expected");
        goto bad;
    }
bad:
    gj_free(c);
    return NULL;
}

static gj *parse_value(struct rd *r, int depth)
{
    gj *n = NULL;
    if (depth > GJ_MAX_DEPTH)
    {
        fail(r, "nested too deeply");
        return NULL;
    }
    skip_ws(r);
    if (r->p >= r->end)
    {
        fail(r, "value expected");
        return NULL;
    }
    switch (*r->p)
    {
    case '{': return parse_container(r, depth, 1);
    case '[': return parse_container(r, depth, 0);
    case '"':
    {
        char *s = parse_string(r);
        if (!s)
            return NULL;
        if ((n = node(GJ_STR)))
            n->s = s;
        else
        {
            free(s);
            fail(r, "out of memory");
        }
        return n;
    }
    case 't': if (word(r, "true")) return gj_bool(1); break;
    case 'f': if (word(r, "false")) return gj_bool(0); break;
    case 'n': if (word(r, "null")) return gj_null(); break;
    default:
        if (*r->p == '-' || (*r->p >= '0' && *r->p <= '9'))
            return parse_number(r);
    }
    fail(r, "unexpected character");
    return NULL;
}

gj *gj_parse(const char *text, size_t len, char *err, size_t errlen)
{
    struct rd r;
    gj *n;
    if (err && errlen)
        err[0] = 0;
    if (!text)
        return NULL;
    if (len > GJ_MAX_TEXT)
    {
        if (err && errlen)
            snprintf(err, errlen, "file larger than %u bytes", GJ_MAX_TEXT);
        return NULL;
    }
    r.p = r.start = text;
    r.end = text + len;
    r.err = err;
    r.errlen = errlen;
    r.failed = 0;
    n = parse_value(&r, 0);
    if (n)
    {
        skip_ws(&r);
        if (r.p != r.end)
        {
            fail(&r, "text after the end of the report");
            gj_free(n);
            n = NULL;
        }
    }
    return n;
}

/*
 * GPUInfo: reference specifications from a local text file.
 *
 * The file (Data/gpu-specs.txt beside the program) holds records like
 *
 *   [10de:13c0]
 *   chip: GM204
 *   memory_bus_width: 256 bit
 *   source: NVIDIA product page, retrieved 2026-12-14
 *
 *   [10de:13c0 10de:1131]
 *   board: NVIDIA reference board
 *
 * A record names a PCI vendor:device, and optionally the subsystem
 * vendor:device of one board. A board record adds to or replaces the
 * fields of the chip record. Nothing here is measured: the result is
 * marked as reference data with the sources the file gives.
 */
#include "gpuinfo.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *line_end(const char *p)
{
    while (*p && *p != '\n')
        p++;
    return p;
}

static void trimmed(const char *s, const char *e, char *out, size_t len)
{
    size_t n;
    while (s < e && (*s == ' ' || *s == '\t' || *s == '\r'))
        s++;
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r'))
        e--;
    n = (size_t)(e - s);
    if (n >= len)
        n = len - 1;
    memcpy(out, s, n);
    out[n] = 0;
}

/* "[vvvv:dddd]" or "[vvvv:dddd ssss:tttt]" -> 1 (chip) or 2 (board), 0 if malformed */
static int parse_match(const char *s, unsigned *v, unsigned *d, unsigned *sv, unsigned *sd)
{
    if (sscanf(s, "[%4x:%4x %4x:%4x]", v, d, sv, sd) == 4)
        return 2;
    if (sscanf(s, "[%4x:%4x]", v, d) == 2)
        return 1;
    return 0;
}

static void put_field(gj *fields, const char *key, const char *value)
{
    gj *n;
    for (n = fields->first; n; n = n->next)
    {
        if (n->key && !strcmp(n->key, key))
        {
            free(n->s);
            n->s = strdup(value);
            return;
        }
    }
    gj_set_str(fields, key, value);
}

/* Apply one record's fields if it matches; level 1 chip, 2 board */
static void apply_records(const char *text, gj *res, int want_level, unsigned vendor, unsigned device,
                          unsigned subvendor, unsigned subdevice, int *matched)
{
    const char *p = text;
    int active = 0;
    gj *fields = gj_get(res, "fields"), *sources = gj_get(res, "sources");
    while (*p)
    {
        const char *e = line_end(p);
        char line[1024];
        trimmed(p, e, line, sizeof(line));
        p = *e ? e + 1 : e;
        if (!line[0] || line[0] == '#')
        {
            if (!line[0])
                active = 0;
            continue;
        }
        if (line[0] == '[')
        {
            unsigned v = 0, d = 0, sv = 0, sd = 0;
            int lvl = parse_match(line, &v, &d, &sv, &sd);
            active = lvl == want_level && v == vendor && d == device &&
                     (lvl == 1 || (sv == subvendor && sd == subdevice));
            if (active)
                *matched = want_level;
            continue;
        }
        if (active)
        {
            char *colon = strchr(line, ':');
            char key[48], value[1024];
            const char *k;
            if (!colon)
                continue;
            trimmed(line, colon, key, sizeof(key));
            trimmed(colon + 1, colon + strlen(colon), value, sizeof(value));
            for (k = key; *k; k++)
                if (!isalnum((unsigned char)*k) && *k != '_')
                    break;
            if (!key[0] || *k || !value[0])
                continue;
            if (!strcmp(key, "source"))
                gj_push(sources, gj_str(value));
            else
                put_field(fields, key, value);
        }
    }
}

gj *gi_specdb_lookup(const char *text, unsigned vendor, unsigned device, unsigned subvendor, unsigned subdevice)
{
    gj *res;
    int matched = 0;
    const char *ver;
    if (!text)
        return NULL;
    res = gj_obj();
    gj_set_obj(res, "fields");
    gj_set_arr(res, "sources");
    apply_records(text, res, 1, vendor, device, subvendor, subdevice, &matched);
    apply_records(text, res, 2, vendor, device, subvendor, subdevice, &matched);
    if (!matched)
    {
        gj_free(res);
        return NULL;
    }
    gj_set_str(res, "match", matched == 2 ? "board (subsystem IDs)" : "chip (vendor and device ID; boards may differ)");
    ver = strstr(text, "# version ");
    if (ver)
    {
        char v[40];
        trimmed(ver + 10, line_end(ver), v, sizeof(v));
        gj_set_str(res, "database_version", v);
    }
    return res;
}

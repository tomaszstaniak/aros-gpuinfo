/*
 * GPUInfo: saving and loading reports.
 *
 * A report is written to "<name>.tmp" first; only when that is complete
 * does it replace the old file. A failed save leaves an existing report as
 * it was and says why.
 */
#include "platform.h"
#include "gpuinfo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void dos_error(char *err, size_t errlen, const char *what, const char *path)
{
    char msg[96];
    LONG code = IoErr();
    if (!Fault(code, NULL, (STRPTR)msg, sizeof(msg)))
        snprintf(msg, sizeof(msg), "error %ld", (long)code);
    snprintf(err, errlen, "%s %s: %s", what, path, msg);
}

int gi_save_file(const char *path, const char *data, size_t len, char *err, size_t errlen)
{
    char tmp[300];
    BPTR fh;
    LONG written = 0;
    BOOL ok;
    BPTR old;

    if (strlen(path) + 5 >= sizeof(tmp))
    {
        snprintf(err, errlen, "file name too long");
        return 0;
    }
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (!(fh = Open((CONST_STRPTR)tmp, MODE_NEWFILE)))
    {
        dos_error(err, errlen, "cannot create", tmp);
        return 0;
    }
    while ((size_t)written < len)
    {
        LONG chunk = (LONG)((len - (size_t)written) > 65536 ? 65536 : (len - (size_t)written));
        LONG n = Write(fh, (APTR)(data + written), chunk);
        if (n != chunk)
            break;
        written += n;
    }
    ok = (size_t)written == len;
    if (!ok)
        dos_error(err, errlen, "cannot write", tmp);
    if (!Close(fh) && ok)
    {
        dos_error(err, errlen, "cannot finish", tmp);
        ok = FALSE;
    }
    if (!ok)
    {
        DeleteFile((CONST_STRPTR)tmp);
        return 0;
    }
    /* Replace the old report only now */
    if ((old = Lock((CONST_STRPTR)path, SHARED_LOCK)))
    {
        UnLock(old);
        if (!DeleteFile((CONST_STRPTR)path))
        {
            dos_error(err, errlen, "cannot replace", path);
            DeleteFile((CONST_STRPTR)tmp);
            return 0;
        }
    }
    if (!Rename((CONST_STRPTR)tmp, (CONST_STRPTR)path))
    {
        dos_error(err, errlen, "saved as the temporary file, cannot rename it to", path);
        return 0;
    }
    return 1;
}

char *gi_load_file(const char *path, size_t max, size_t *len, char *err, size_t errlen)
{
    BPTR fh = Open((CONST_STRPTR)path, MODE_OLDFILE);
    char *buf;
    size_t used = 0, cap = 65536;

    if (!fh)
    {
        dos_error(err, errlen, "cannot open", path);
        return NULL;
    }
    if (!(buf = malloc(cap + 1)))
    {
        Close(fh);
        snprintf(err, errlen, "out of memory");
        return NULL;
    }
    for (;;)
    {
        LONG n;
        if (used == cap)
        {
            char *nb;
            if (cap >= max)
            {
                snprintf(err, errlen, "%s is larger than %lu bytes", path, (unsigned long)max);
                free(buf);
                Close(fh);
                return NULL;
            }
            cap *= 2;
            if (!(nb = realloc(buf, cap + 1)))
            {
                free(buf);
                Close(fh);
                snprintf(err, errlen, "out of memory");
                return NULL;
            }
            buf = nb;
        }
        n = Read(fh, buf + used, (LONG)(cap - used));
        if (n < 0)
        {
            dos_error(err, errlen, "cannot read", path);
            free(buf);
            Close(fh);
            return NULL;
        }
        if (n == 0)
            break;
        used += (size_t)n;
    }
    Close(fh);
    buf[used] = 0;
    if (len)
        *len = used;
    return buf;
}

/* The output of GPUInfo SENSORS: {"schema": "gpuinfo-sensors", "sensors": {...}} */
gj *gi_load_sensors(const char *path, char *err, size_t errlen)
{
    size_t len;
    char perr[120];
    char *text = gi_load_file(path, 4u * 1024 * 1024, &len, err, errlen);
    gj *r, *s;
    if (!text)
        return NULL;
    r = gj_parse(text, len, perr, sizeof(perr));
    free(text);
    if (!r || !gj_get_s(r, "schema") || strcmp(gj_get_s(r, "schema"), GI_SENSORS_SCHEMA) || !gj_get(r, "sensors"))
    {
        snprintf(err, errlen, "%s is not a GPUInfo sensor reading%s%s", path, r ? "" : ": ", r ? "" : perr);
        gj_free(r);
        return NULL;
    }
    s = gj_clone(gj_get(r, "sensors"));
    gj_free(r);
    return s;
}

gj *gi_load_report(const char *path, char *err, size_t errlen)
{
    size_t len;
    char perr[120];
    char *text = gi_load_file(path, 16u * 1024 * 1024, &len, err, errlen);
    gj *r;
    const char *schema;
    if (!text)
        return NULL;
    r = gj_parse(text, len, perr, sizeof(perr));
    free(text);
    if (!r)
    {
        snprintf(err, errlen, "%s is not a JSON report: %s", path, perr);
        return NULL;
    }
    schema = gj_get_s(r, "schema");
    if (!schema || strcmp(schema, GI_SCHEMA))
    {
        snprintf(err, errlen, "%s is JSON but not a GPUInfo report (schema \"%s\")", path, schema ? schema : "none");
        gj_free(r);
        return NULL;
    }
    {
        long long v = 0;
        gj_get_i(r, "schema_version", &v);
        if (v > GI_SCHEMA_VERSION)
        {
            /* newer: read what we know, keep the rest; say so */
            gj *w = gj_get(r, "load_notes") ? gj_get(r, "load_notes") : gj_set_arr(r, "load_notes");
            gj_push(w, gj_strf("written by a newer GPUInfo (schema %lld); fields this version does not know are kept but not shown", v));
        }
    }
    return r;
}

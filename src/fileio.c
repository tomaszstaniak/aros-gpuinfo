/*
 * GPUInfo: saving and loading files.
 *
 * A file is written under a temporary name in the same drawer. Only when it
 * is complete does it take the place of the old one, which is renamed first
 * and deleted last. So a save that fails for any reason leaves the old file
 * as it was, and says why.
 *
 * A file that a monitoring session is recording into is never replaced. The
 * recorder closes it between two pieces, so the file system does not protect
 * it. Each recording is therefore announced as a public port that carries the
 * full path, which other running copies of GPUInfo see as well. The port is
 * there before the file is, so two copies that start together never take the
 * same name.
 */
#include "platform.h"
#include "gpuinfo.h"

#include <dos/dosextens.h>
#include <exec/ports.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static void dos_text(LONG code, char *msg, size_t len)
{
    if (!code || !Fault(code, NULL, (STRPTR)msg, len))
        snprintf(msg, len, code ? "error %ld" : "the volume may be full", (long)code);
}

static void dos_error(char *err, size_t errlen, const char *what, const char *path)
{
    char msg[96];
    dos_text(IoErr(), msg, sizeof(msg));
    snprintf(err, errlen, "%s %s: %s", what, path, msg);
}

/* A shared lock without a requester; a file held for a moment by another
   program is asked for again. code: why there is none */
static BPTR quiet_lock(const char *path, LONG *code)
{
    struct Process *me = (struct Process *)FindTask(NULL);
    APTR old = me->pr_WindowPtr;
    BPTR l;
    int i;
    me->pr_WindowPtr = (APTR)-1;
    for (i = 0; !(l = Lock((CONST_STRPTR)path, SHARED_LOCK)) && (*code = IoErr()) == ERROR_OBJECT_IN_USE && i < 10; i++)
        Delay(5);
    me->pr_WindowPtr = old;
    return l;
}

int gi_exists(const char *path, char *err, size_t errlen)
{
    LONG code = 0;
    char msg[96];
    BPTR l = quiet_lock(path, &code);
    if (l)
    {
        UnLock(l);
        return 1;
    }
    if (code == ERROR_OBJECT_IN_USE)
        return 1;
    if (code == ERROR_OBJECT_NOT_FOUND)
        return 0;
    dos_text(code, msg, sizeof(msg));
    snprintf(err, errlen, "%s: %s", path, msg);
    return -1;
}

/*** Files being recorded ****************************************************/

#define MAX_RECORDINGS 8
#define PATH_ROOM 512

struct recording
{
    struct MsgPort port;        /* only its name is used */
    char name[32], path[PATH_ROOM];
};

static void recording_name(char *b, size_t len, int i)
{
    snprintf(b, len, "GPUInfo recording %d", i + 1);
}

/* Volume, drawers and name of a file that need not exist yet; path itself
   when its drawer cannot be found */
static void full_name(const char *path, char *buf, size_t len)
{
    char drawer[PATH_ROOM];
    LONG code;
    BPTR l = quiet_lock(path, &code);
    int ok = 0;
    if (l)
        ok = NameFromLock(l, (STRPTR)buf, (LONG)len) != 0;
    else
    {
        /* not PathPart: "sub//name" is in the drawer above sub, and "sub/" is not */
        size_t n = (size_t)((const char *)FilePart((CONST_STRPTR)path) - path);
        if (n > 1 && path[n - 1] == '/' && path[n - 2] != '/' && path[n - 2] != ':')
            n--;
        if (n < sizeof(drawer))
        {
            memcpy(drawer, path, n);
            drawer[n] = 0;
            if ((l = quiet_lock(drawer, &code)))
                ok = NameFromLock(l, (STRPTR)buf, (LONG)len) && AddPart((STRPTR)buf, FilePart((CONST_STRPTR)path), (LONG)len);
        }
    }
    if (l)
        UnLock(l);
    if (!ok)
        snprintf(buf, len, "%s", path);
}

/* Is a recording announced under this full name? Under Forbid */
static int announced(const char *full)
{
    char name[32];
    int i;
    for (i = 0; i < MAX_RECORDINGS; i++)
    {
        struct recording *r;
        recording_name(name, sizeof(name), i);
        if ((r = (struct recording *)FindPort((CONST_STRPTR)name)) && !strcasecmp(r->path, full))
            return 1;
    }
    return 0;
}

void *gi_recording_begin(const char *path, int *taken, char *err, size_t errlen)
{
    struct recording *r = AllocVec(sizeof(*r), MEMF_PUBLIC | MEMF_CLEAR);
    int i;
    *taken = 0;
    if (!r)
    {
        snprintf(err, errlen, "not enough memory for the recording");
        return NULL;
    }
    full_name(path, r->path, sizeof(r->path));
    r->port.mp_Node.ln_Type = NT_MSGPORT;
    r->port.mp_Node.ln_Name = (APTR)r->name;
    r->port.mp_Flags = PA_IGNORE;
    NEWLIST(&r->port.mp_MsgList);
    Forbid();
    *taken = announced(r->path);
    for (i = 0; i < MAX_RECORDINGS && !*taken; i++)
    {
        recording_name(r->name, sizeof(r->name), i);
        if (!FindPort((CONST_STRPTR)r->name))
        {
            AddPort(&r->port);
            break;
        }
    }
    Permit();
    if (*taken || i == MAX_RECORDINGS)
    {
        if (*taken)
            snprintf(err, errlen, "a session is recording into %s", path);
        else
            snprintf(err, errlen, "%d recordings are running already", MAX_RECORDINGS);
        FreeVec(r);
        return NULL;
    }
    return r;
}

void gi_recording_end(void * recording)
{
    struct recording *r = recording;
    if (!r)
        return;
    Forbid();
    RemPort(&r->port);
    Permit();
    FreeVec(r);
}

/* Is this the file of a recording, however the path was written? */
static int is_recorded(BPTR l)
{
    char mine[PATH_ROOM], other[PATH_ROOM], name[32];
    int i, same = 0;
    if (!NameFromLock(l, (STRPTR)mine, sizeof(mine)))
        mine[0] = 0;
    for (i = 0; i < MAX_RECORDINGS && !same; i++)
    {
        struct recording *r;
        LONG code;
        BPTR o;
        recording_name(name, sizeof(name), i);
        other[0] = 0;
        Forbid();
        if ((r = (struct recording *)FindPort((CONST_STRPTR)name)))
            strcpy(other, r->path);
        Permit();
        if (!other[0])
            continue;
        if (!strcasecmp(mine, other))
            same = 1;
        else if ((o = quiet_lock(other, &code)))
        {
            same = SameLock(l, o) == LOCK_SAME;
            UnLock(o);
        }
    }
    return same;
}

/* May a new file take this place? old: there is one now */
static int may_replace(const char *path, int *old, char *err, size_t errlen)
{
    struct FileInfoBlock *fib;
    LONG code = 0;
    BPTR l = quiet_lock(path, &code);
    int ok = 0;
    *old = 0;
    if (!l && code == ERROR_OBJECT_NOT_FOUND)
    {
        /* a recording may be about to make it */
        char full[PATH_ROOM];
        full_name(path, full, sizeof(full));
        Forbid();
        ok = !announced(full);
        Permit();
        if (!ok)
            snprintf(err, errlen, "a session is recording into %s. Choose another name", path);
        return ok;
    }
    if (!l)
    {
        SetIoErr(code);
        dos_error(err, errlen, "cannot write", path);
        return 0;
    }
    *old = 1;
    if (!(fib = AllocDosObject(DOS_FIB, NULL)) || !Examine(l, fib))
        dos_error(err, errlen, "cannot examine", path);
    else if (fib->fib_DirEntryType > 0)
        snprintf(err, errlen, "%s is a drawer", path);
    else if (fib->fib_Protection & FIBF_DELETE)
        snprintf(err, errlen, "%s is protected from deletion", path);
    else if (is_recorded(l))
        snprintf(err, errlen, "a session is recording into %s. Choose another name", path);
    else
        ok = 1;
    if (fib)
        FreeDosObject(DOS_FIB, fib);
    UnLock(l);
    return ok;
}

/*** Writing *****************************************************************/

/* An unused name next to path */
static int side_name(const char *path, const char *kind, char *buf, size_t len, char *err, size_t errlen)
{
    int dir = (int)((const char *)FilePart((CONST_STRPTR)path) - path), i, is;
    for (i = 1; i < 100; i++)
    {
        int n = snprintf(buf, len, "%.*sgpuinfo-%s-%d.tmp", dir, path, kind, i);
        if (n < 0 || (size_t)n >= len)
        {
            snprintf(err, errlen, "the path is too long");
            return 0;
        }
        if ((is = gi_exists(buf, err, errlen)) <= 0)
            return is == 0;
    }
    snprintf(err, errlen, "too many files left from failed saves (gpuinfo-%s-1.tmp and so on)", kind);
    return 0;
}

int gi_out_begin(struct gi_out *o, const char *path, char *err, size_t errlen)
{
    int old;
    memset(o, 0, sizeof(*o));
    if (strlen(path) >= sizeof(o->path))
    {
        snprintf(err, errlen, "the path is too long");
        return 0;
    }
    strcpy(o->path, path);
    if (!*FilePart((CONST_STRPTR)path))
    {
        snprintf(err, errlen, "a file name is missing");
        return 0;
    }
    if (!may_replace(path, &old, err, errlen) || !side_name(path, "new", o->tmp, sizeof(o->tmp), err, errlen))
        return 0;
    if (!(o->fh = (void *)Open((CONST_STRPTR)o->tmp, MODE_NEWFILE)))
    {
        dos_error(err, errlen, "cannot create a file for", path);
        return 0;
    }
    return 1;
}

int gi_out_write(struct gi_out *o, const char *data, size_t len, char *err, size_t errlen)
{
    while (len)
    {
        LONG chunk = (LONG)(len > 65536 ? 65536 : len);
        SetIoErr(0);
        if (Write((BPTR)o->fh, (APTR)data, chunk) != chunk)
        {
            dos_error(err, errlen, "cannot write", o->path);
            return 0;
        }
        data += chunk;
        len -= (size_t)chunk;
    }
    return 1;
}

/* ok: everything was written, so the file takes its place. Otherwise it goes. */
int gi_out_end(struct gi_out *o, int ok, char *err, size_t errlen)
{
    char aside[sizeof(o->tmp)];
    int old = 0;
    if (!Close((BPTR)o->fh) && ok)
    {
        dos_error(err, errlen, "cannot finish", o->path);
        ok = 0;
    }
    /* asked again: a recording may have begun meanwhile */
    ok = ok && may_replace(o->path, &old, err, errlen);
    if (ok && old)
    {
        ok = side_name(o->path, "old", aside, sizeof(aside), err, errlen);
        if (ok && !Rename((CONST_STRPTR)o->path, (CONST_STRPTR)aside))
        {
            dos_error(err, errlen, "cannot replace", o->path);
            ok = 0;
        }
        old = ok;
    }
    if (ok && !Rename((CONST_STRPTR)o->tmp, (CONST_STRPTR)o->path))
    {
        dos_error(err, errlen, "cannot rename the new file to", o->path);
        ok = 0;
        if (old && !Rename((CONST_STRPTR)aside, (CONST_STRPTR)o->path))
            snprintf(err, errlen, "cannot rename the new file; the old one is now %s", aside);
        old = 0;
    }
    if (ok && old)
        DeleteFile((CONST_STRPTR)aside);
    if (!ok)
        DeleteFile((CONST_STRPTR)o->tmp);
    return ok;
}

int gi_save_file(const char *path, const char *data, size_t len, char *err, size_t errlen)
{
    struct gi_out o;
    if (!gi_out_begin(&o, path, err, errlen))
        return 0;
    return gi_out_end(&o, gi_out_write(&o, data, len, err, errlen), err, errlen);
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
    gj *r;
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
    return r;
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

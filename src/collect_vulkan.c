/*
 * GPUInfo: what the disk says about Vulkan. Files are listed and read;
 * vulkan.library and the drivers are not opened, because opening them loads
 * and starts the driver of the card.
 */
#include "platform.h"
#include "collect.h"
#include "gpuinfo.h"
#include "vulkan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOG_MAX (32L * 1024 * 1024)

/* 1 present, 0 absent, -1 cannot be told (the reason goes into e) */
static int file_state(const char *path, gj *e, LONG *size)
{
    struct FileInfoBlock *fib;
    char err[200];
    BPTR lock;
    int is = gi_exists(path, err, sizeof(err)), ok = -1;
    *size = -1;
    if (is <= 0)
    {
        gj_set_str(e, "status", is ? "unknown" : "absent");
        if (is)
            gj_set_str(e, "reason", err);
        return is;
    }
    if ((lock = Lock((CONST_STRPTR)path, SHARED_LOCK)))
    {
        if ((fib = AllocDosObject(DOS_FIB, NULL)))
        {
            if (Examine(lock, fib))
            {
                if (fib->fib_DirEntryType > 0)
                {
                    gj_set_str(e, "status", "a drawer");
                    ok = 0;
                }
                else
                {
                    *size = (LONG)fib->fib_Size;
                    gj_set_int(e, "size", (long long)fib->fib_Size);
                    gj_set(e, "date", gi_datestamp_str(&fib->fib_Date));
                    ok = 1;
                }
            }
            FreeDosObject(DOS_FIB, fib);
        }
        UnLock(lock);
    }
    if (ok < 0)
    {
        gj_set_str(e, "status", "unknown");
        gj_set_str(e, "reason", "the file could not be examined");
    }
    return ok;
}

static int is_loaded(const char *name, gj *e)
{
    UWORD rev = 0;
    ULONG ver = gi_resident_version(name, &rev);
    if (e)
        gj_set_bool(e, "in_memory", ver != 0);
    if (e && ver)
        gj_set(e, "memory_version", gj_strf("%lu.%u", (unsigned long)ver, (unsigned)rev));
    return ver != 0;
}

static void driver_files(gj *vk)
{
    static const struct { const char *path, *role; } want[] =
    {
        { "LIBS:vulkan.library",          "what programs open" },
        { "DEVS:Drivers/vulkan.hidd",     "base of the Vulkan drivers" },
        { "DEVS:Drivers/compute.hidd",    "list of the cards that can compute" },
        { "DEVS:Drivers/nvgfx.hidd",      "NVIDIA: screen driver" },
        { "DEVS:Drivers/nvk.nvdd",        "NVIDIA: Vulkan" },
        { "DEVS:Drivers/nouveau.nvdd",    "NVIDIA: OpenGL" },
        { "DEVS:Drivers/lavapipe.hidd",   "Vulkan on the processor" }
    };
    gj *list = gj_set_arr(vk, "driver_files");
    size_t i;
    for (i = 0; i < sizeof(want) / sizeof(want[0]); i++)
    {
        const char *name = (const char *)FilePart((CONST_STRPTR)want[i].path);
        gj *e = gj_push(list, gj_obj());
        char ver[96];
        LONG size;
        gj_set_str(e, "name", name);
        gj_set_str(e, "path", want[i].path);
        gj_set_str(e, "role", want[i].role);
        if (file_state(want[i].path, e, &size) > 0)
        {
            gj_set_str(e, "status", size > 0 ? "present" : "empty");
            if (size > 0 && gi_file_version(want[i].path, ver, sizeof(ver), 48L * 1024 * 1024))
                gj_set(e, "version", gi_safe_str(ver, sizeof(ver)));
        }
        is_loaded(name, e);
    }
}

/* 1: read to the end, hex holds the checksum */
static int file_sha256(const char *path, char hex[65])
{
    struct gi_sha256 s;
    BPTR fh = Open((CONST_STRPTR)path, MODE_OLDFILE);
    char *buf = malloc(32768);
    LONG n = -1;
    if (fh && buf)
    {
        gi_sha256_init(&s);
        while ((n = Read(fh, buf, 32768)) > 0)
            gi_sha256_add(&s, buf, (size_t)n);
        if (!n)
            gi_sha256_hex(&s, hex);
    }
    free(buf);
    if (fh)
        Close(fh);
    return n == 0;
}

static void firmware(gj *vk)
{
    gj *fw = gj_set_obj(vk, "firmware"), *list;
    int i, missing = 0, differ = 0, unread = 0;
    gj_set_str(fw, "chip", "GM204");
    gj_set_str(fw, "directory", GI_GM204_DIR);
    gj_set_str(fw, "compared_with", GI_GM204_RELEASE ", SHA-256");
    list = gj_set_arr(fw, "files");
    for (i = 0; i < GI_GM204_FILES; i++)
    {
        gj *e = gj_push(list, gj_obj());
        char path[128], hex[65];
        LONG size;
        int is;
        gj_set_str(e, "name", gi_gm204_files[i].name);
        snprintf(path, sizeof(path), "%s/%s", GI_GM204_DIR, gi_gm204_files[i].name);
        is = file_state(path, e, &size);
        if (is < 0)
            unread++;
        else if (!is)
            missing++;
        else if (!size)
        {
            gj_set_str(e, "status", "empty");
            missing++;
        }
        else if (!file_sha256(path, hex))
        {
            gj_set_str(e, "status", "cannot be read");
            unread++;
        }
        else
        {
            int same = !strcmp(hex, gi_gm204_files[i].sha256);
            gj_set_str(e, "sha256", hex);
            gj_set_str(e, "status", same ? "as released" : "different");
            differ += !same;
        }
    }
    gj_set_int(fw, "missing", missing);
    gj_set_int(fw, "different", differ);
    gj_set_int(fw, "unreadable", unread);
    gj_set(fw, "status", missing == GI_GM204_FILES ? gj_str("absent") : missing || unread ?
           gj_strf("incomplete: %d missing, %d not readable, %d different", missing, unread, differ) : differ ?
           gj_strf("all files present, %d different", differ) : gj_str("all files present, as released"));
}

/* 0 and the reason when the file could not be read to the end */
static int read_text(const char *path, gj *out, char *err, size_t errlen)
{
    struct gi_vktext *t = malloc(sizeof(*t));
    BPTR fh = Open((CONST_STRPTR)path, MODE_OLDFILE);
    char *buf = malloc(32768);
    LONG n = -1, total = 0;
    int ok = 0;
    if (t && buf && fh)
    {
        gi_vktext_begin(t, out);
        while (total < LOG_MAX && (n = Read(fh, buf, 32768)) > 0)
        {
            gi_vktext_add(t, buf, (size_t)n);
            total += n;
        }
        gi_vktext_end(t);
        ok = n == 0;
        if (!ok)
            snprintf(err, errlen, n < 0 ? "a read error stopped it" : "only the first 32 MB were read");
    }
    else
        snprintf(err, errlen, fh ? "out of memory" : "it cannot be opened");
    free(buf);
    free(t);
    if (fh)
        Close(fh);
    return ok;
}

/* nvgfx.hidd writes a log in every start and keeps the one before as .1:
   in SYS:, in T: when SYS: cannot be written, or where NOUVEAU_LOGFILE says */
static int in_ram(const char *path)
{
    BPTR a = Lock((CONST_STRPTR)path, SHARED_LOCK), b = Lock((CONST_STRPTR)"RAM:", SHARED_LOCK);
    int same = a && b && SameDevice(a, b);
    if (a)
        UnLock(a);
    if (b)
        UnLock(b);
    return same;
}

/* Whether nvgfx.hidd has a card. DEVS:Monitors/NVidia loads the module on
   computers without one as well. */
static int drives_card(const gj *report)
{
    const gj *l = gj_get(report, "drivers"), *d;
    for (d = l ? l->first : NULL; d; d = d->next)
        if (gj_get_s(d, "name") && !strcmp(gj_get_s(d, "name"), "NVGfx"))
            return 1;
    return 0;
}

static void driver_log(const gj *report, gj *vk)
{
    gj *log = gj_set_obj(vk, "driver_log");
    char name[128], err[120];
    const char *path = NULL;
    LONG size;
    int running = is_loaded("nvgfx.hidd", NULL), own_t = 0;
    gj_set_bool(log, "this_start", 0);
    if (GetVar((CONST_STRPTR)"NOUVEAU_LOGFILE", (STRPTR)name, sizeof(name), GVF_GLOBAL_ONLY) > 0)
    {
        if (!strcmp(name, "off"))
        {
            gj_set_str(log, "reason", "switched off by NOUVEAU_LOGFILE");
            return;
        }
        path = name;
    }
    else if (gi_exists("T:nouveau.log", err, sizeof(err)) == 1)
    {
        path = "T:nouveau.log";
        own_t = 1;
    }
    else
        path = "SYS:nouveau.log";
    if (gi_exists(path, err, sizeof(err)) != 1)
    {
        gj_set_str(log, "reason", running ? "nvgfx.hidd is in memory but has written no log" : "no log; nvgfx.hidd is not in memory");
        return;
    }
    gj_set_str(log, "path", path);
    if (file_state(path, log, &size) <= 0)
        return;
    gj_remove(log, "status");
    if (!read_text(path, log, err, sizeof(err)))
        gj_put(log, "reason", gj_str(err));
    /* A driver in memory does not prove that it wrote this file: writing may
       have failed, or the variable was changed. T: in RAM is empty at every
       start, so a file there is taken for this start's when the driver has
       a card. */
    if (!running)
    {
        gj_put(log, "written", gj_str("in an earlier start"));
        gj_put(log, "reason", gj_str("not of this start: nvgfx.hidd is not in memory now"));
    }
    else if (own_t && in_ram(path) && drives_card(report))
    {
        gj_put(log, "this_start", gj_bool(1));
        gj_put(log, "written", gj_str("in this start: T: is in RAM and the driver has a card"));
    }
    else
        gj_put(log, "written", gj_str("start not known: the driver does not mark it, and the file may be older or copied"));
}

static void imported(gj *vk, const char *path)
{
    gj *im = gj_set_obj(vk, "imported");
    char err[120];
    LONG size;
    gj_set_str(im, "file", (const char *)FilePart((CONST_STRPTR)path));
    gj_set_str(im, "origin", "given with VULKANLOG; GPUInfo cannot tell when and on which computer it was made");
    if (file_state(path, im, &size) <= 0)
        return;
    if (!read_text(path, im, err, sizeof(err)))
        gj_set_str(im, "reason", err);
}

void gi_collect_vulkan(struct gi_coll *c)
{
    gj *vk = gj_set_obj(c->report, "vulkan");
    gj_set_str(vk, "mode", "passive: files and logs were read, no Vulkan driver was started");
    driver_files(vk);
    firmware(vk);
    driver_log(c->report, vk);
    if (c->opts && c->opts->vulkan_log)
        imported(vk, c->opts->vulkan_log);
}

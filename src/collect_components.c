/*
 * GPUInfo: graphics libraries and drivers, the ones in memory and the ones
 * on disk, each with its own version. A library in memory that differs from
 * the file on disk means the system has not been restarted since an update.
 */
#include "platform.h"
#include "collect.h"
#include "gpuinfo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

extern struct ExecBase *SysBase;

/* The 3D and Vulkan parts nvgfx.hidd (.nvdd) and amdgpu.hidd (.amdd) load */
static int gi_driver_part(const char *n)
{
    size_t len = strlen(n);
    return len > 5 && (!strcasecmp(n + len - 5, ".nvdd") || !strcasecmp(n + len - 5, ".amdd"));
}

/* Names of resident modules worth listing */
static int relevant_name(const char *n)
{
    static const char *const exact[] =
    {
        "graphics.library", "cybergraphics.library", "layers.library", "intuition.library",
        "oop.library", "gl.library", "egl.library", "glu.library", "vulkan.library",
        "gallium.library", "hiddclass.hidd", "pci.hidd", "telemetry.hidd", "gfx.hidd",
        "compute.hidd", NULL
    };
    size_t len = strlen(n);
    int i;
    for (i = 0; exact[i]; i++)
        if (!strcasecmp(n, exact[i]))
            return 1;
    if (!strncasecmp(n, "mesa3dgl", 8) || !strncasecmp(n, "gallium", 7))
        return 1;
    if (gi_driver_part(n))
        return 1;
    /* every HIDD module with a graphics role: name ends in gfx.hidd, or
       known GPU drivers */
    if (len > 5 && !strcasecmp(n + len - 5, ".hidd"))
    {
        static const char *const gpu[] = { "gfx", "virgl", "nvidia", "nouveau", "radeon", "amdgpu",
                                           "intel", "vmware", "vesa", "softpipe", "llvmpipe", "vulkan",
                                           "lavapipe", "zink", "display", NULL };
        for (i = 0; gpu[i]; i++)
        {
            const char *p;
            for (p = n; *p; p++)
                if (!strncasecmp(p, gpu[i], strlen(gpu[i])))
                    return 1;
        }
    }
    return 0;
}

struct resident
{
    char name[48];
    UWORD version, revision;
    char id[80];
};

static void collect_loaded(gj *comp)
{
    gj *list = gj_set_arr(comp, "loaded");
    struct resident *r = malloc(sizeof(*r) * 96);
    struct Node *n;
    int count = 0, i;

    if (!r)
        return;
    Forbid();
    for (n = SysBase->LibList.lh_Head; n->ln_Succ && count < 96; n = n->ln_Succ)
    {
        struct Library *l = (struct Library *)n;
        if (!n->ln_Name || !relevant_name(n->ln_Name))
            continue;
        gi_copy_str(r[count].name, sizeof(r[count].name), n->ln_Name);
        r[count].version = l->lib_Version;
        r[count].revision = l->lib_Revision;
        gi_copy_str(r[count].id, sizeof(r[count].id), (const char *)l->lib_IdString);
        count++;
    }
    Permit();
    for (i = 0; i < count; i++)
    {
        gj *e = gj_push(list, gj_obj());
        gj_set_str(e, "name", r[i].name);
        gj_set(e, "version", gj_strf("%u.%u", (unsigned)r[i].version, (unsigned)r[i].revision));
        if (r[i].id[0])
            gj_set_str(e, "id_string", r[i].id);
    }
    free(r);
}

/* "$VER: name ver.rev (date)" from a file, reading at most max bytes */
int gi_file_version(const char *path, char *out, size_t outlen, long max)
{
    BPTR fh = Open((CONST_STRPTR)path, MODE_OLDFILE);
    char *buf;
    long total = 0;
    int found = 0;
    const size_t chunk = 32768;

    out[0] = 0;
    if (!fh)
        return 0;
    if (!(buf = malloc(chunk + 128)))
    {
        Close(fh);
        return 0;
    }
    memset(buf, 0, 128);
    while (!found && total < max)
    {
        LONG n = Read(fh, buf + 128, (LONG)chunk);
        long i;
        if (n <= 0)
            break;
        /* the first 128 bytes hold the end of the previous chunk */
        for (i = 0; i < n + 128 - 5; i++)
        {
            if (buf[i] == '$' && !memcmp(buf + i, "$VER:", 5))
            {
                long k = i + 5, o = 0;
                while (k < n + 128 && buf[k] == ' ')
                    k++;
                if (k + 80 > n + 128 && total + n < max)
                    break;   /* string runs past the buffer: read on */
                while (k < n + 128 && buf[k] && buf[k] != '\n' && buf[k] != '\r' && o + 1 < (long)outlen)
                    out[o++] = buf[k++];
                out[o] = 0;
                found = o > 0;
                break;
            }
        }
        if (n + 128 >= 128)
            memmove(buf, buf + n, 128);
        total += n;
    }
    free(buf);
    Close(fh);
    return found;
}

/* A DateStamp as "YYYY-MM-DD HH:MM" (days count from 1 January 1978) */
gj *gi_datestamp_str(const struct DateStamp *ds)
{
    static const int mdays[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    long days = ds->ds_Days;
    int y = 1978, m = 0;
    for (;;)
    {
        int leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
        if (days < 365 + leap)
            break;
        days -= 365 + leap;
        y++;
    }
    for (m = 0; m < 12; m++)
    {
        int len = mdays[m] + (m == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0));
        if (days < len)
            break;
        days -= len;
    }
    return gj_strf("%04d-%02d-%02d %02ld:%02ld", y, m + 1, (int)days + 1, (long)(ds->ds_Minute / 60),
                   (long)(ds->ds_Minute % 60));
}

static void add_file(gj *list, const char *dir, const char *name, struct FileInfoBlock *fib)
{
    char path[160], ver[96];
    gj *e;

    snprintf(path, sizeof(path), "%s%s", dir, name);
    e = gj_push(list, gj_obj());
    gj_set_str(e, "path", path);
    gj_set_int(e, "size", (long long)fib->fib_Size);
    gj_set(e, "date", gi_datestamp_str(&fib->fib_Date));
    if (gi_file_version(path, ver, sizeof(ver), 48L * 1024 * 1024))
        gj_set(e, "version", gi_safe_str(ver, sizeof(ver)));
    else
        gj_set(e, "version", gj_null());
}

static int relevant_file(const char *dir, const char *name)
{
    size_t len = strlen(name);
    if (!strcmp(dir, "LIBS:"))
    {
        static const char *const libs[] =
        {
            "gl.library", "egl.library", "glu.library", "vulkan.library", "cybergraphics.library",
            "gallium.library", NULL
        };
        int i;
        for (i = 0; libs[i]; i++)
            if (!strcasecmp(name, libs[i]))
                return 1;
        return !strncasecmp(name, "mesa3dgl", 8) || !strncasecmp(name, "gallium", 7);
    }
    if (!strcmp(dir, "DEVS:Drivers/") && gi_driver_part(name))
        return 1;
    if (!strcmp(dir, "DEVS:Drivers/"))
        return len > 5 && !strcasecmp(name + len - 5, ".hidd") && relevant_name(name);
    return 1;   /* DEVS:Monitors/: every monitor driver */
}

static void scan_dir(gj *list, const char *dir, int *count)
{
    BPTR lock = Lock((CONST_STRPTR)dir, SHARED_LOCK);
    struct FileInfoBlock *fib;
    if (!lock)
        return;
    if ((fib = AllocDosObject(DOS_FIB, NULL)))
    {
        if (Examine(lock, fib))
        {
            while (ExNext(lock, fib) && *count < 96)
            {
                const char *name = (const char *)fib->fib_FileName;
                size_t len = strlen(name);
                if (fib->fib_DirEntryType > 0)
                    continue;
                if (len > 5 && !strcasecmp(name + len - 5, ".info"))
                    continue;
                if (!relevant_file(dir, name))
                    continue;
                add_file(list, dir, name, fib);
                (*count)++;
            }
        }
        FreeDosObject(DOS_FIB, fib);
    }
    UnLock(lock);
}

void gi_collect_components(struct gi_coll *c)
{
    gj *comp = gj_set_obj(c->report, "components");
    gj *files;
    int count = 0;

    collect_loaded(comp);
    files = gj_set_arr(comp, "files");
    scan_dir(files, "LIBS:", &count);
    scan_dir(files, "DEVS:Drivers/", &count);
    scan_dir(files, "DEVS:Monitors/", &count);
    snprintf(c->step_note, sizeof(c->step_note), "%d files", count);
}

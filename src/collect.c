/*
 * GPUInfo: the passive collection.
 *
 * Reads only: no OpenGL, no mode change, no writes to hardware, telemetry
 * or the environment. Every step is timed and recorded in "collection",
 * and a step that finds nothing says why instead of leaving a gap.
 */
#include "platform.h"
#include "collect.h"
#include "gpuinfo.h"

#include <dos/dostags.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

extern struct ExecBase *SysBase;

long gi_now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long)(tv.tv_sec * 1000L + tv.tv_usec / 1000L);
}

ULONG gi_resident_version(const char *name, UWORD *revision)
{
    struct Node *n;
    ULONG version = 0;

    if (revision)
        *revision = 0;
    Forbid();
    n = FindName(&SysBase->LibList, (CONST_STRPTR)name);
    if (n)
    {
        version = ((struct Library *)n)->lib_Version;
        if (revision)
            *revision = ((struct Library *)n)->lib_Revision;
    }
    Permit();
    return version;
}

void gi_log_step(struct gi_coll *c, const char *step, const char *status, long ms, const char *note)
{
    gj *e = gj_push(c->log, gj_obj());
    gj_set_str(e, "step", step);
    gj_set_str(e, "status", status);
    gj_set_int(e, "ms", ms);
    if (note && *note)
        gj_set_str(e, "note", note);
}

/* A measurement: value with unit, source and status */
gj *gi_meas_int(long long value, const char *unit, const char *source)
{
    gj *m = gj_obj();
    gj_set_int(m, "value", value);
    if (unit)
        gj_set_str(m, "unit", unit);
    gj_set_str(m, "status", "ok");
    if (source)
        gj_set_str(m, "source", source);
    return m;
}

gj *gi_meas_none(const char *status, const char *reason, const char *source)
{
    gj *m = gj_obj();
    gj_set(m, "value", gj_null());
    gj_set_str(m, "status", status);
    if (reason)
        gj_set_str(m, "reason", reason);
    if (source)
        gj_set_str(m, "source", source);
    return m;
}

/* Copies a system string, bounded and with control characters replaced */
void gi_copy_str(char *dst, size_t len, const char *src)
{
    size_t i = 0;
    if (!len)
        return;
    if (src)
    {
        for (; src[i] && i + 1 < len; i++)
        {
            unsigned char ch = (unsigned char)src[i];
            dst[i] = (ch < 0x20 || ch == 0x7f) ? ' ' : (char)ch;
        }
    }
    dst[i] = 0;
}

gj *gi_safe_str(const char *src, size_t max)
{
    char buf[256];
    if (!src)
        return gj_null();
    if (max > sizeof(buf))
        max = sizeof(buf);
    gi_copy_str(buf, max, src);
    return gj_str(buf);
}

/*** System ****************************************************************/

static void collect_system(struct gi_coll *c)
{
    gj *sys = gj_set_obj(c->report, "system");
    gj *mem;
    struct Library *ver;
    UWORD rev;
    ULONG v;

    gj_set_str(sys, "arch", "x86_64");
    gj_set_str(sys, "abi", GI_ABI);
    gj_set(sys, "exec", gj_strf("%u.%u", (unsigned)SysBase->LibNode.lib_Version,
                                (unsigned)SysBase->LibNode.lib_Revision));
    if (SysBase->LibNode.lib_IdString)
        gj_set(sys, "exec_id", gi_safe_str((const char *)SysBase->LibNode.lib_IdString, 96));
    if ((ver = OpenLibrary((CONST_STRPTR)"version.library", 0)))
    {
        gj_set(sys, "version_library", gj_strf("%u.%u", (unsigned)ver->lib_Version, (unsigned)ver->lib_Revision));
        CloseLibrary(ver);
    }
    else
        gj_set(sys, "version_library", gj_null());
    v = gi_resident_version("graphics.library", &rev);
    gj_set(sys, "graphics_library", v ? gj_strf("%u.%u", (unsigned)v, (unsigned)rev) : gj_null());
    v = gi_resident_version("intuition.library", &rev);
    gj_set(sys, "intuition_library", v ? gj_strf("%u.%u", (unsigned)v, (unsigned)rev) : gj_null());
    v = gi_resident_version("hiddclass.hidd", &rev);
    gj_set(sys, "hiddclass", v ? gj_strf("%u.%u", (unsigned)v, (unsigned)rev) : gj_null());

    mem = gj_set_obj(sys, "memory");
    gj_set(mem, "free", gi_meas_int((long long)AvailMem(MEMF_ANY), "bytes", "exec AvailMem"));
    gj_set(mem, "largest_block", gi_meas_int((long long)AvailMem(MEMF_ANY | MEMF_LARGEST), "bytes", "exec AvailMem"));
    gj_set(mem, "total", gi_meas_int((long long)AvailMem(MEMF_ANY | MEMF_TOTAL), "bytes", "exec AvailMem"));
}

/*** Environment ***********************************************************/

/* Variables that decide which renderer or driver a program gets */
static const char *const envNames[] =
{
    "SYS/GL", "SYS/GL.default", "SYS/Gallium.default", "SYS/Gallium.vulkan",
    "MESA3DGL_NOSCANOUT", "MESA3DGL_SCANOUT_BUFFERS",
    "GALLIUM_DRIVER", "LIBGL_ALWAYS_SOFTWARE", "MESA_GL_VERSION_OVERRIDE",
    "VK_DRIVER", "VK_PRESENT", "VK_DEBUG", "NOUVEAU_LOGFILE",
    "VirGL-Status", "VirGL-Released", "VirGL-Timeout",
    NULL
};

/* ENVARC: holds what is saved for the next boot; read it as a file, small */
int gi_read_small_file(const char *path, char *buf, size_t len)
{
    BPTR fh;
    LONG n;
    if (!len)
        return 0;
    buf[0] = 0;
    if (!(fh = Open((CONST_STRPTR)path, MODE_OLDFILE)))
        return 0;
    n = Read(fh, buf, (LONG)(len - 1));
    Close(fh);
    if (n < 0)
        return 0;
    buf[n] = 0;
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
        buf[--n] = 0;
    return 1;
}

static void collect_environment(struct gi_coll *c)
{
    gj *arr = gj_set_arr(c->report, "environment");
    int i;

    for (i = 0; envNames[i]; i++)
    {
        char val[256], arc[256], path[96];
        LONG n = GetVar((CONST_STRPTR)envNames[i], (STRPTR)val, sizeof(val), GVF_GLOBAL_ONLY);
        int inEnv = n >= 0;
        int inArc;
        gj *e;

        snprintf(path, sizeof(path), "ENVARC:%s", envNames[i]);
        inArc = gi_read_small_file(path, arc, sizeof(arc));
        if (!inEnv && !inArc)
            continue;
        e = gj_push(arr, gj_obj());
        gj_set_str(e, "name", envNames[i]);
        gj_set(e, "env", inEnv ? gi_safe_str(val, sizeof(val)) : gj_null());
        gj_set(e, "envarc", inArc ? gi_safe_str(arc, sizeof(arc)) : gj_null());
    }
}

/*** VirGL: what the last OpenGL program left in ENV: ***********************/

static void collect_virgl_env(struct gi_coll *c)
{
    gj *vg = gj_set_obj(c->report, "virgl");
    gj *env = gj_set_obj(vg, "env");
    static const char *const names[] = { "VirGL-Status", "VirGL-Released", "VirGL-Timeout", NULL };
    int i, any = 0;

    for (i = 0; names[i]; i++)
    {
        char val[256];
        gj *e;
        LONG n = GetVar((CONST_STRPTR)names[i], (STRPTR)val, sizeof(val), GVF_GLOBAL_ONLY);
        e = gj_set_obj(env, names[i]);
        if (n >= 0)
        {
            gj_set(e, "value", gi_safe_str(val, sizeof(val)));
            gj_set_str(e, "status", "ok");
            any = 1;
        }
        else
        {
            gj_set(e, "value", gj_null());
            gj_set_str(e, "status", "unavailable");
        }
    }
    gj_set_str(vg, "env_scope", "written by the VirGL driver for the last OpenGL program that "
               "started or ended; its age and program are not recorded");
    gj_set_bool(vg, "env_present", any);
    /* "provider" is added by the HW tree walk when virgl.hidd exposes counters */
}

/*** The steps *************************************************************/

struct step
{
    const char *name;
    void (*fn)(struct gi_coll *c);
};

static void step_system(struct gi_coll *c) { collect_system(c); }
static void step_env(struct gi_coll *c) { collect_environment(c); }
static void step_virgl(struct gi_coll *c) { collect_virgl_env(c); }

static const struct step steps[] =
{
    { "system",      step_system },
    { "environment", step_env },
    { "virgl",       step_virgl },
    { "pci",         gi_collect_pci },
    { "hardware",    gi_collect_hw },
    { "screens",     gi_collect_screens },
    { "components",  gi_collect_components },
    { "vulkan",      gi_collect_vulkan },
    { NULL, NULL }
};

void gi_set_incident(gj *report, const struct gi_incident *inc)
{
    gj *old = gj_get(report, "incident"), *n, *prev;
    /* detach an existing one */
    if (old)
    {
        for (prev = NULL, n = report->first; n; prev = n, n = n->next)
        {
            if (n == old)
            {
                if (prev)
                    prev->next = n->next;
                else
                    report->first = n->next;
                if (report->last == n)
                    report->last = prev;
                report->count--;
                n->next = NULL;
                gj_free(n);
                break;
            }
        }
    }
    n = gj_set_obj(report, "incident");
#define NOTE(key, field) gj_set(n, key, (inc && inc->field[0]) ? gj_str(inc->field) : gj_null())
    NOTE("application", application);
    NOTE("application_version", app_version);
    NOTE("symptom", symptom);
    NOTE("steps", steps);
    NOTE("presentation", presentation);
#undef NOTE
}

/* When the sensor values were read: a window that reads them again keeps
   the rest of the snapshot, so the two times differ */
static void stamp_sensors(gj *report, long duration_ms)
{
    gj *s = gj_get(report, "sensors");
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    char when[32];
    if (!s)
        return;
    if (tm && strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", tm))
        gj_put(s, "read_at", gj_str(when));
    if (duration_ms >= 0)
        gj_put(s, "read_duration_ms", gj_int(duration_ms));
}

/*** Sensor values, read in a process of their own ***************************/

#define SENSORS_WAIT_S 10

/* This program's file, when it was started from a Shell; the window starts
   such a process for every report */
static int own_file(char *buf, size_t len)
{
    char name[108];
    if (!Cli() || !GetProgramName((STRPTR)name, sizeof(name)) || !NameFromLock(GetProgramDir(), (STRPTR)buf, (LONG)len))
        return 0;
    return AddPart((STRPTR)buf, FilePart((CONST_STRPTR)name), (LONG)len) != 0;
}

static const char *nz_reason(const gj *set)
{
    const char *r = gj_get_s(gj_get(set, "sensors"), "reason");
    return r ? r : "values read in a process of their own";
}

/* What the report says when nobody answered */
static gj *no_sensors(const char *reason, int objects)
{
    gj *set = gj_obj(), *s = gj_set_obj(set, "sensors");
    gj_set_str(s, "status", "no answer");
    gj_set_str(s, "reason", reason);
    gj_set_int(s, "object_count", objects);
    gj_set_arr(set, "drivers");
    gj_set(set, "virgl_provider", gj_null());
    return set;
}

/* GPUInfo SENSORS writes the set and then the DONEFILE. A driver that never
   answers keeps that process waiting, not this one. The time is counted in
   Delay(), because timesync may move the clock by hours. */
static gj *sensors_apart(const char *prog, int objects)
{
    static unsigned long serial;
    char json[64], ready[64], cmd[600], err[300];
    BPTR in, out;
    gj *set = NULL;
    int i, there = 0;
    serial++;
    snprintf(json, sizeof(json), "T:GPUInfo-first-%08lx-%lu.json", (unsigned long)(IPTR)FindTask(NULL), serial);
    snprintf(ready, sizeof(ready), "T:GPUInfo-first-%08lx-%lu.done", (unsigned long)(IPTR)FindTask(NULL), serial);
    DeleteFile((CONST_STRPTR)json);
    DeleteFile((CONST_STRPTR)ready);
    snprintf(cmd, sizeof(cmd), "\"%s\" SENSORS QUIET REPORT=\"%s\" DONEFILE=\"%s\"", prog, json, ready);
    in = Open((CONST_STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((CONST_STRPTR)"NIL:", MODE_NEWFILE);
    if (SystemTags((CONST_STRPTR)cmd, SYS_Input, (IPTR)in, SYS_Output, (IPTR)out, SYS_Asynch, TRUE, NP_StackSize, 262144,
                   TAG_DONE) == -1)
    {
        if (in)
            Close(in);
        if (out)
            Close(out);
        return no_sensors("the process that reads them could not be started", objects);
    }
    for (i = 0; i < SENSORS_WAIT_S * 25 && !(there = gi_exists(ready, err, sizeof(err)) == 1); i++)
        Delay(2);
    if (!there)
    {
        snprintf(err, sizeof(err), "a sensor driver did not answer within %d seconds", SENSORS_WAIT_S);
        return no_sensors(err, objects);
    }
    set = gi_load_sensors(json, err, sizeof(err));
    DeleteFile((CONST_STRPTR)json);
    DeleteFile((CONST_STRPTR)ready);
    return set ? set : no_sensors("the process that reads them gave no result", objects);
}

gj *gi_collect(const struct gi_options *opts, gi_progress_fn progress, void *ud)
{
    struct gi_coll c;
    gj *tool, *cap;
    long start = gi_now_ms();
    time_t t = time(NULL);
    struct tm *tm = localtime(&t);
    char when[32], prog[300];
    int i;

    memset(&c, 0, sizeof(c));
    c.apart = own_file(prog, sizeof(prog));
    if (!(c.report = gj_obj()))
        return NULL;
    c.opts = opts;
    gj_set_str(c.report, "schema", GI_SCHEMA);
    gj_set_int(c.report, "schema_version", GI_SCHEMA_VERSION);
    tool = gj_set_obj(c.report, "tool");
    gj_set_str(tool, "name", GI_NAME);
    gj_set_str(tool, "version", GI_VERSION);
    gj_set_str(tool, "target", GI_TARGET);
    cap = gj_set_obj(c.report, "capture");
    if (tm && strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S", tm))
        gj_set_str(cap, "time", when);
    else
        gj_set(cap, "time", gj_null());
    gj_set_str(cap, "time_source", "local system clock, time zone not recorded");
    gj_set_str(cap, "entry", (opts && opts->entry) ? opts->entry : "shell");
    gj_set_str(cap, "mode", "passive");
    gi_set_incident(c.report, opts ? &opts->incident : NULL);
    c.log = gj_arr();

    c.hidd_version = gi_resident_version("hiddclass.hidd", &c.hidd_revision);
    c.relations = c.hidd_version > 1 || (c.hidd_version == 1 && c.hidd_revision >= 3);

    for (i = 0; steps[i].name; i++)
    {
        long t0 = gi_now_ms();
        c.step_note[0] = 0;
        c.step_status = "ok";
        if (progress)
            progress(ud, steps[i].name);
        steps[i].fn(&c);
        gi_log_step(&c, steps[i].name, c.step_status, gi_now_ms() - t0, c.step_note);
    }
    if (c.apart && c.nsensors)
    {
        long t0 = gi_now_ms();
        gj *set;
        if (progress)
            progress(ud, "sensors");
        set = sensors_apart(prog, c.nsensors);
        gi_apply_sensor_set(c.report, set);
        gj_remove(gj_get(c.report, "sensors"), "generation");      /* it is the first reading */
        gi_log_step(&c, "sensors", !strcmp(gj_get_s(gj_get(set, "sensors"), "status"), "ok") ? "ok" : "error",
                    gi_now_ms() - t0, nz_reason(set));
        gj_free(set);
    }
    stamp_sensors(c.report, -1);

    gj_set_int(cap, "duration_ms", gi_now_ms() - start);
    gj_set_bool(cap, "relations_supported", c.relations);
    gj_set(c.report, "collection", c.log);
    gi_analyse(c.report);
    return c.report;
}

/* Only the sensors, read again for the window's sensor updates */
gj *gi_collect_sensors(void)
{
    struct gi_coll c;
    gj *set, *drv, *x;
    memset(&c, 0, sizeof(c));
    if (!(c.report = gj_obj()))
        return NULL;
    c.log = gj_arr();
    c.light = 1;
    c.hidd_version = gi_resident_version("hiddclass.hidd", &c.hidd_revision);
    c.relations = c.hidd_version > 1 || (c.hidd_version == 1 && c.hidd_revision >= 3);
    gj_set_obj(c.report, "virgl");     /* so the walk can record the VirGL provider */
    {
        long t0 = gi_now_ms();
        gi_collect_hw(&c);
        stamp_sensors(c.report, gi_now_ms() - t0);
    }
    if (!gj_get(c.report, "sensors"))
    {
        gj_free(c.report);
        gj_free(c.log);
        return NULL;
    }
    /* One consistent set: the sensor objects with their ids, which driver
       exposes which of them, and which one carries the VirGL counters.
       The ids belong to this reading only; gi_apply_sensor_set() maps the
       drivers onto the snapshot's. */
    set = gj_obj();
    gj_put(set, "sensors", gj_clone(gj_get(c.report, "sensors")));
    drv = gj_set_arr(set, "drivers");
    for (x = gj_get(c.report, "drivers") ? gj_get(c.report, "drivers")->first : NULL; x; x = x->next)
    {
        gj *d = gj_push(drv, gj_obj());
        gj_set(d, "id", gj_get_s(x, "id") ? gj_str(gj_get_s(x, "id")) : gj_null());
        gj_set(d, "name", gj_get_s(x, "name") ? gj_str(gj_get_s(x, "name")) : gj_null());
        if (gj_get(x, "pci"))
            gj_put(d, "pci", gj_clone(gj_get(x, "pci")));
        gj_put(d, "exposes", gj_get(x, "exposes") ? gj_clone(gj_get(x, "exposes")) : gj_arr());
    }
    gj_put(set, "virgl_provider", gj_path(c.report, "virgl.provider") ?
           gj_clone(gj_path(c.report, "virgl.provider")) : gj_null());
    gj_free(c.report);
    gj_free(c.log);
    return set;
}

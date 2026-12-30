/*
 * GPUInfo: the program. From Workbench it opens the window; from a Shell it
 * collects and prints or saves a report, compares two, or runs the render
 * test after saving the passive report.
 *
 *   GPUInfo                          text report to the Shell
 *   GPUInfo JSON                     JSON report to the Shell
 *   GPUInfo REPORT=RAM:gpu.txt       text report to a file (JSON with JSON)
 *   GPUInfo APP=... SYMPTOM=... STEPS=... WINDOW|FULLSCREEN
 *   GPUInfo PROBE [REPORT=...]       passive report saved first, then the
 *                                    render test in its own process
 *   GPUInfo PROBE SCANOUT=OFF        the render test with scan-out off
 *                                    (SYSTEM, 3, 2 or OFF)
 *   GPUInfo ALLMODES                 the render test in the current settings,
 *                                    then with scan-out 3, 2 and off when
 *                                    that can show a difference
 *   GPUInfo START=<program> [ARGS=...] [SCANOUT=OFF]
 *                                    starts a program with that setting;
 *                                    only that program sees it
 *   GPUInfo COMPARE=good.json WITH=bad.json
 *   GPUInfo GUI [OPEN=report.json]   the window from a Shell
 *   GPUInfo MONITOR [INTERVAL=ms] [DURATION=s] [CSV=file] [LATENCY]
 *           [ADAPTER=01:00.0] [SESSION=drawer]
 *                                    live monitoring, see mon_shell.c
 *   GPUInfo EDID=monitor.bin [WITH=other.bin] [SERIAL]
 *                                    what a monitor's EDID says, or how two
 *                                    of them differ
 *   GPUInfo VULKANLOG=probe.txt      a report that also reads what VulkanProbe,
 *                                    vkwsi or a program printed into that file
 *
 * Return codes: 0 done, 5 COMPARE found differences, 10 a file could not
 * be read or written, 20 the report could not be made at all.
 */
#include "platform.h"
#include "gpuinfo.h"
#include "probe_run.h"
#include "gui.h"
#include "edid.h"
#include "launch.h"
#include "mon_aros.h"

#include <proto/icon.h>
#include <workbench/startup.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char version_tag[] = "$VER: GPUInfo 0.5 (30.12.2026)";

struct Library *OOPBase;
struct Library *CyberGfxBase;

enum
{
    A_JSON, A_REPORT, A_APP, A_APPVERSION, A_SYMPTOM, A_STEPS, A_WINDOW, A_FULLSCREEN,
    A_PROBE, A_PROBETIMEOUT, A_SCANOUT, A_ALLMODES, A_START, A_ARGS, A_COMPARE, A_WITH, A_OPEN, A_GUI, A_QUIET,
    A_ENTRY, A_DONEFILE, A_CARD, A_SENSORS,
    A_MONITOR, A_INTERVAL, A_DURATION, A_CSV, A_LATENCY, A_ADAPTER, A_SESSION, A_MONWORKER, A_EDID, A_SERIAL, A_VULKANLOG, A_COUNT
};

static const char template_[] =
    "JSON/S,REPORT/K,APP=APPLICATION/K,APPVERSION/K,SYMPTOM/K,STEPS/K,WINDOW/S,FULLSCREEN/S,"
    "PROBE/S,PROBETIMEOUT/K/N,SCANOUT/K,ALLMODES/S,START/K,ARGS/K,COMPARE/K,WITH/K,OPEN/K,GUI/S,QUIET/S,ENTRY/K,"
    "DONEFILE/K,CARD/S,SENSORS/S,"
    "MONITOR/S,INTERVAL/K/N,DURATION/K/N,CSV/K,LATENCY/S,ADAPTER/K,SESSION/K,MONWORKER/K,EDID/K,SERIAL/S,VULKANLOG/K";

static void fill_incident(struct gi_incident *inc, IPTR *a)
{
    memset(inc, 0, sizeof(*inc));
#define CP(dst, idx) if (a[idx]) snprintf(dst, sizeof(dst), "%s", (const char *)a[idx])
    CP(inc->application, A_APP);
    CP(inc->app_version, A_APPVERSION);
    CP(inc->symptom, A_SYMPTOM);
    CP(inc->steps, A_STEPS);
#undef CP
    if (a[A_WINDOW])
        strcpy(inc->presentation, "window");
    else if (a[A_FULLSCREEN])
        strcpy(inc->presentation, "fullscreen");
}

static int emit(const char *text, size_t len, const char *path, int quiet);

/* Only the sensors, as {"sensors": {...}}: the window reads them this way
   in a process of its own, so a slow provider never stops the window */
static int run_sensors(IPTR *a)
{
    gj *r = gj_obj(), *s = gi_collect_sensors();
    char *text;
    size_t len = 0;
    int rc;
    if (!s)
    {
        gj_free(r);
        if (!a[A_QUIET])
            fprintf(stderr, "GPUInfo: the sensors could not be read\n");
        return RETURN_ERROR;
    }
    gj_set_str(r, "schema", GI_SENSORS_SCHEMA);
    gj_set_int(r, "schema_version", 2);
    gj_set_str(r, "tool_version", GI_VERSION);
    /* the whole set: sensors, which driver exposes which, VirGL provider */
    gj_put(r, "sensors", gj_clone(gj_get(s, "sensors")));
    gj_put(r, "drivers", gj_clone(gj_get(s, "drivers")));
    gj_put(r, "virgl_provider", gj_clone(gj_get(s, "virgl_provider")));
    gj_free(s);
    text = gj_to_string(r, 2, &len);
    gj_free(r);
    if (!text)
        return RETURN_FAIL;
    rc = emit(text, len, (const char *)a[A_REPORT], a[A_QUIET] != 0) ? RETURN_OK : RETURN_ERROR;
    free(text);
    return rc;
}

static int emit(const char *text, size_t len, const char *path, int quiet)
{
    char err[200];
    if (path)
    {
        if (!gi_save_file(path, text, len, err, sizeof(err)))
        {
            fprintf(stderr, "GPUInfo: %s\n", err);
            return 0;
        }
        if (!quiet)
            printf("GPUInfo: report saved to %s\n", path);
        return 1;
    }
    fwrite(text, 1, len, stdout);
    fflush(stdout);
    return 1;
}

static int card_only;

static char *render(const gj *r, int json, size_t *len)
{
    if (json)
        return gj_to_string(r, 2, len);
    return card_only ? gi_text_sections(r, (1ul << GI_SEC_CARD) | (1ul << GI_SEC_SUMMARY), len) : gi_text_report(r, len);
}

static int run_compare(IPTR *a)
{
    char err[240];
    gj *good, *bad, *cmp;
    char *out;
    size_t len;
    int rc;
    if (!a[A_WITH])
    {
        fprintf(stderr, "GPUInfo: COMPARE needs WITH=<bad report>\n");
        return RETURN_ERROR;
    }
    if (!(good = gi_load_report((const char *)a[A_COMPARE], err, sizeof(err))))
    {
        fprintf(stderr, "GPUInfo: %s\n", err);
        return RETURN_ERROR;
    }
    if (!(bad = gi_load_report((const char *)a[A_WITH], err, sizeof(err))))
    {
        fprintf(stderr, "GPUInfo: %s\n", err);
        gj_free(good);
        return RETURN_ERROR;
    }
    gi_analyse(good);
    gi_analyse(bad);
    cmp = gi_compare(good, bad);
    out = cmp ? (a[A_JSON] ? gj_to_string(cmp, 2, &len) : gi_compare_text(cmp, &len)) : NULL;
    if (!out)
        rc = RETURN_FAIL;
    else
    {
        const gj *ch = gj_get(cmp, "changes");
        rc = emit(out, len, (const char *)a[A_REPORT], a[A_QUIET] != 0) ?
             ((ch && ch->count) ? RETURN_WARN : RETURN_OK) : RETURN_ERROR;
    }
    free(out);
    gj_free(cmp);
    gj_free(good);
    gj_free(bad);
    return rc;
}

/* An EDID as the display sent it: the raw bytes, as other systems save them */
static unsigned char *load_edid(const char *path, size_t *len)
{
    char err[240], why[160];
    char *d = gi_load_file(path, EDID_MAX, len, err, sizeof(err));
    if (!d)
        fprintf(stderr, "GPUInfo: %s\n", err);
    else if (!edid_check((const unsigned char *)d, *len, why, sizeof(why)))
    {
        fprintf(stderr, "GPUInfo: %s: %s\n", path, why);
        free(d);
        d = NULL;
    }
    return (unsigned char *)d;
}

static void edid_json(void *user, const char *key, const char *group, const char *label, const char *value)
{
    gj *f = gj_push(user, gj_obj());
    gj_set_str(f, "key", key);
    gj_set_str(f, "group", group);
    gj_set_str(f, "label", label);
    gj_set_str(f, "value", value);
}

static int run_edid(IPTR *a)
{
    const char *p = (const char *)a[A_EDID], *q = (const char *)a[A_WITH];
    int serial = a[A_SERIAL] != 0, n = 0, rc = RETURN_ERROR;
    size_t len, len2 = 0, tl = 0;
    unsigned char *d = load_edid(p, &len), *e = NULL;
    char *text = NULL;
    if (!d)
        return RETURN_ERROR;
    if (q && a[A_JSON])
    {
        fprintf(stderr, "GPUInfo: the comparison of two EDIDs is made as text only\n");
        goto end;
    }
    if (q && !(e = load_edid(q, &len2)))
        goto end;
    if (q)
        text = edid_compare(d, len, (const char *)FilePart((CONST_STRPTR)p), e, len2,
                            (const char *)FilePart((CONST_STRPTR)q), serial, &n);
    else if (a[A_JSON])
    {
        gj *r = gj_obj();
        gj_set_str(r, "schema", "gpuinfo-edid");
        gj_set_int(r, "schema_version", 1);
        gj_set_str(r, "tool_version", GI_VERSION);
        gj_set_int(r, "bytes", (long long)len);
        edid_facts(d, len, serial, edid_json, gj_set_arr(r, "facts"));
        text = gj_to_string(r, 2, &tl);
        gj_free(r);
    }
    else
        text = edid_text(d, len, serial);
    if (!text)
        rc = RETURN_FAIL;
    else if (emit(text, strlen(text), (const char *)a[A_REPORT], a[A_QUIET] != 0))
        rc = n ? RETURN_WARN : RETURN_OK;
end:
    free(text);
    free(e);
    free(d);
    return rc;
}

static int run_start(IPTR *a, int mode)
{
    char msg[400];
    if (!gi_launch((const char *)a[A_START], (const char *)a[A_ARGS], mode, msg, sizeof(msg)))
    {
        fprintf(stderr, "GPUInfo: %s\n", msg);
        return RETURN_ERROR;
    }
    if (!a[A_QUIET])
        printf("GPUInfo: %s\n", msg);
    return RETURN_OK;
}

static int run_shell(IPTR *a, int mode)
{
    struct gi_options opts;
    gj *r;
    char *out;
    size_t len;
    int rc = RETURN_OK;
    const char *path = (const char *)a[A_REPORT];

    memset(&opts, 0, sizeof(opts));
    fill_incident(&opts.incident, a);
    /* the window collects through this program and says where it came from */
    opts.entry = (a[A_ENTRY] && !strcmp((const char *)a[A_ENTRY], "workbench")) ? "workbench" : "shell";
    if ((opts.vulkan_log = (const char *)a[A_VULKANLOG]))
    {
        char e2[240];
        if (gi_exists(opts.vulkan_log, e2, sizeof(e2)) != 1)
        {
            fprintf(stderr, "GPUInfo: %s cannot be read\n", opts.vulkan_log);
            return RETURN_ERROR;
        }
    }
    if (!(r = gi_collect(&opts, NULL, NULL)))
    {
        fprintf(stderr, "GPUInfo: out of memory\n");
        return RETURN_FAIL;
    }

    if (a[A_PROBE] || a[A_ALLMODES])
    {
        char err[240], saved[300];
        long timeout = a[A_PROBETIMEOUT] ? *(LONG *)a[A_PROBETIMEOUT] : 90;
        /* The passive report goes to disk before anything opens OpenGL */
        if (!(out = gj_to_string(r, 2, &len)))
            return RETURN_FAIL;
        if (path)
            snprintf(saved, sizeof(saved), "%s", path);
        else
            snprintf(saved, sizeof(saved), "PROGDIR:GPUInfo-passive.json");
        if (!gi_save_file(saved, out, len, err, sizeof(err)))
        {
            snprintf(saved, sizeof(saved), "T:GPUInfo-passive.json");
            if (!gi_save_file(saved, out, len, err, sizeof(err)))
            {
                fprintf(stderr, "GPUInfo: the passive report could not be saved (%s); the render test is not run\n", err);
                free(out);
                gj_free(r);
                return RETURN_ERROR;
            }
        }
        free(out);
        if (!a[A_QUIET])
            printf("GPUInfo: passive report saved to %s; starting the render test (up to %ld s)\n", saved, timeout);
        if (!gi_probe_run(r, timeout, a[A_ALLMODES] ? GI_MODE_SYSTEM : mode, NULL, NULL, err, sizeof(err)))
            fprintf(stderr, "GPUInfo: render test: %s\n", err);
        else if (a[A_ALLMODES])
        {
            char why[300];
            int m;
            if (gi_modes_worth_running(r, why, sizeof(why)))
            {
                for (m = GI_MODE_SCANOUT3; m < GI_MODE_COUNT; m++)
                {
                    if (!a[A_QUIET])
                        printf("GPUInfo: render test, %s\n", gi_mode_label(m));
                    if (!gi_probe_run(r, timeout, m, NULL, NULL, err, sizeof(err)))
                        fprintf(stderr, "GPUInfo: render test (%s): %s\n", gi_mode_label(m), err);
                }
            }
            else
            {
                gj_put(r, "probe_modes_note", gj_strf("Other modes not run: %s.", why));
                if (!a[A_QUIET])
                    printf("GPUInfo: other modes not run: %s.\n", why);
            }
        }
        gi_analyse(r);
    }

    out = render(r, a[A_JSON] != 0, &len);
    if (!out)
        rc = RETURN_FAIL;
    else if (!emit(out, len, path, a[A_QUIET] != 0))
        rc = RETURN_ERROR;
    free(out);
    gj_free(r);
    return rc;
}

int main(int argc, char **argv)
{
    IPTR a[A_COUNT];
    struct RDArgs *rd = NULL;
    int rc = RETURN_OK;

    (void)argv;
    if (!(OOPBase = OpenLibrary((CONST_STRPTR)"oop.library", 0)))
    {
        if (argc)
            fprintf(stderr, "GPUInfo: oop.library is missing\n");
        return RETURN_FAIL;
    }
    CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 0);

    if (argc == 0)
    {
        rc = gi_gui_run("workbench", NULL);
        goto out;
    }
    memset(a, 0, sizeof(a));
    if (!(rd = ReadArgs((CONST_STRPTR)template_, (void *)a, NULL)))
    {
        PrintFault(IoErr(), (CONST_STRPTR)"GPUInfo");
        rc = RETURN_ERROR;
        goto out;
    }
    card_only = a[A_CARD] != 0;
    if (!a[A_GUI] && !a[A_OPEN])
    {
        /* unattended: a missing volume is an error, not a requester */
        ((struct Process *)FindTask(NULL))->pr_WindowPtr = (APTR)-1;
    }
    {
        int mode = GI_MODE_SYSTEM;
#ifdef GI_ABI_V11
        if (a[A_SCANOUT] && !a[A_QUIET])
            fprintf(stderr, "GPUInfo: this system's OpenGL has no scan-out switches; SCANOUT changes nothing here\n");
#endif
        if (a[A_SCANOUT] && (mode = gi_mode_from_key((const char *)a[A_SCANOUT])) < 0)
        {
            fprintf(stderr, "GPUInfo: SCANOUT must be SYSTEM, 3, 2 or OFF\n");
            rc = RETURN_ERROR;
        }
        else if (a[A_GUI] || a[A_OPEN])
            rc = gi_gui_run("shell", (const char *)a[A_OPEN]);
        else if (mode != GI_MODE_SYSTEM && !a[A_START] && !a[A_PROBE])
        {
            fprintf(stderr, "GPUInfo: SCANOUT goes with PROBE or START\n");
            rc = RETURN_ERROR;
        }
        else if (a[A_MONWORKER])
            rc = mon_worker_main((const char *)a[A_MONWORKER]);
        else if (a[A_MONITOR])
        {
            struct mon_shell_args m;
            m.interval = a[A_INTERVAL] ? *(LONG *)a[A_INTERVAL] : 0;
            m.duration = a[A_DURATION] ? *(LONG *)a[A_DURATION] : 0;
            m.latency = a[A_LATENCY] != 0;
            m.quiet = a[A_QUIET] != 0;
            m.csv = (const char *)a[A_CSV];
            m.session = (const char *)a[A_SESSION];
            m.adapter = (const char *)a[A_ADAPTER];
            rc = a[A_INTERVAL] && !m.interval ? RETURN_ERROR : mon_shell(&m);
            if (a[A_INTERVAL] && !m.interval)
                fprintf(stderr, "GPUInfo: INTERVAL must be 250, 500, 1000, 2000 or 5000 (ms)\n");
        }
        else if (a[A_INTERVAL] || a[A_DURATION] || a[A_CSV] || a[A_LATENCY] || a[A_ADAPTER] || a[A_SESSION])
        {
            fprintf(stderr, "GPUInfo: INTERVAL, DURATION, CSV, LATENCY, ADAPTER and SESSION go with MONITOR\n");
            rc = RETURN_ERROR;
        }
        else if (a[A_EDID])
            rc = run_edid(a);
        else if (a[A_SENSORS])
            rc = run_sensors(a);
        else if (a[A_START])
            rc = run_start(a, mode);
        else if (a[A_COMPARE])
            rc = run_compare(a);
        else
            rc = run_shell(a, mode);
    }
    if (rd && a[A_DONEFILE])
    {
        /* written last: the window waits for it */
        char line[32], err[120];
        snprintf(line, sizeof(line), "rc=%d\n", rc);
        gi_save_file((const char *)a[A_DONEFILE], line, strlen(line), err, sizeof(err));
    }
out:
    if (rd)
        FreeArgs(rd);
    if (CyberGfxBase)
        CloseLibrary(CyberGfxBase);
    CloseLibrary(OOPBase);
    return rc;
}

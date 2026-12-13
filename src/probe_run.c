/*
 * GPUInfo: the render test runs as a separate program started through the
 * Shell, so a crash in a GL driver takes down that program and not the
 * report. GPUInfo follows its journal (each step is written before it
 * runs) and reads its result file when the journal says END.
 *
 * A process cannot contain a driver that hangs the whole system; then the
 * passive report saved beforehand is what survives.
 */
#include "platform.h"
#include "gpuinfo.h"
#include "probe_run.h"
#include "collect.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Journal lines into an array; the last step line goes to last */
static gj *journal_lines(const char *text, char *last, size_t lastlen, int *ended)
{
    gj *arr = gj_arr();
    const char *p = text;
    *ended = 0;
    while (p && *p)
    {
        size_t n = strcspn(p, "\n");
        if (n)
        {
            char line[200];
            size_t k = n < sizeof(line) - 1 ? n : sizeof(line) - 1;
            memcpy(line, p, k);
            line[k] = 0;
            if (arr->count < 400)
                gj_push(arr, gj_str(line));
            if (!strncmp(line, "END", 3))
                *ended = 1;
            else
                snprintf(last, lastlen, "%s", line);
        }
        p += n;
        if (*p == '\n')
            p++;
    }
    return arr;
}

int gi_probe_start(struct gi_probe *p, long timeout_s, int mode, char *err, size_t errlen)
{
    char dir[256], probe[300], cmd[800];
    BPTR lock, in, out;
    LONG rc;

    memset(p, 0, sizeof(*p));
    if (mode < 0 || mode >= GI_MODE_COUNT)
        mode = GI_MODE_SYSTEM;
    p->mode = mode;
    if (timeout_s < 5)
        timeout_s = 5;
    if (!NameFromLock(GetProgramDir(), (STRPTR)dir, sizeof(dir)))
    {
        snprintf(err, errlen, "the program's drawer has no name");
        return 0;
    }
    snprintf(probe, sizeof(probe), "%s", dir);
    AddPart((STRPTR)probe, (CONST_STRPTR)"GPUInfoProbe", sizeof(probe));
    if (!(lock = Lock((CONST_STRPTR)probe, SHARED_LOCK)))
    {
        snprintf(err, errlen, "GPUInfoProbe is not in GPUInfo's drawer");
        return 0;
    }
    UnLock(lock);

    snprintf(p->jpath, sizeof(p->jpath), "T:GPUInfo-probe-%08lx.log", (unsigned long)(IPTR)FindTask(NULL));
    snprintf(p->rpath, sizeof(p->rpath), "T:GPUInfo-probe-%08lx.json", (unsigned long)(IPTR)FindTask(NULL));
    DeleteFile((CONST_STRPTR)p->jpath);
    DeleteFile((CONST_STRPTR)p->rpath);
    snprintf(cmd, sizeof(cmd), "\"%s\" RESULT=\"%s\" JOURNAL=\"%s\" SCANOUT=%s", probe, p->rpath, p->jpath,
             gi_mode_key(mode));

    in = Open((CONST_STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((CONST_STRPTR)"NIL:", MODE_NEWFILE);
    rc = SystemTags((CONST_STRPTR)cmd,
                    SYS_Input, (IPTR)in,
                    SYS_Output, (IPTR)out,
                    SYS_Asynch, TRUE,
                    NP_StackSize, 262144,
                    TAG_DONE);
    if (rc == -1)
    {
        if (in)
            Close(in);
        if (out)
            Close(out);
        snprintf(err, errlen, "the render test could not be started");
        return 0;
    }
    p->start_ms = gi_now_ms();
    p->timeout_ms = timeout_s * 1000;
    snprintf(p->last, sizeof(p->last), "starting");
    return 1;
}

int gi_probe_poll(struct gi_probe *p)
{
    char e2[160];
    size_t len;
    char *jtext = gi_load_file(p->jpath, 256 * 1024, &len, e2, sizeof(e2));
    if (jtext)
    {
        gj_free(p->lines);
        p->lines = journal_lines(jtext, p->last, sizeof(p->last), &p->ended);
        free(jtext);
    }
    return p->ended || gi_now_ms() - p->start_ms >= p->timeout_ms;
}

void gi_probe_finish(struct gi_probe *p, gj *report, int cancelled)
{
    char e2[160], val[200];
    size_t len;
    char *rtext;
    gj *result = NULL, *r, *cap;

    gi_probe_poll(p);
    rtext = gi_load_file(p->rpath, 1024 * 1024, &len, e2, sizeof(e2));
    if (rtext)
        result = gj_parse(rtext, len, e2, sizeof(e2));
    free(rtext);
    if (result && result->type != GJ_OBJ)
    {
        gj_free(result);
        result = NULL;
    }
    r = result ? result : gj_obj();
    if (!p->ended)
    {
        gj_put(r, "status", gj_str("incomplete"));
        gj_put(r, "last_step", gj_str(p->last[0] ? p->last : "(nothing logged)"));
        gj_put(r, "incomplete_reason", gj_str(cancelled ?
               "the wait was cancelled; the test may still be running" :
               "no END in the journal within the time limit: the test crashed, hangs, or is still running"));
    }
    else if (!gj_get_s(r, "status"))
        gj_put(r, "status", gj_str("incomplete"));
    gj_put(r, "journal", p->lines ? p->lines : gj_arr());
    p->lines = NULL;
    gj_put(r, "waited_ms", gj_int(gi_now_ms() - p->start_ms));
    if (GetVar((CONST_STRPTR)"VirGL-Status", (STRPTR)val, sizeof(val), GVF_GLOBAL_ONLY) >= 0)
        gj_put(r, "virgl_status_after", gj_str(val));
    if (p->mode == GI_MODE_SYSTEM)
        gj_put(report, "probe", r);
    else
    {
        gj *modes = gj_get(report, "probe_modes"), *x, *prev = NULL;
        if (!modes || modes->type != GJ_ARR)
            modes = gj_put(report, "probe_modes", gj_arr());
        gj_put(r, "mode", gj_str(gi_mode_key(p->mode)));
        /* one run per mode: a new run replaces the old one in place */
        for (x = modes->first; x; prev = x, x = x->next)
        {
            const char *m = gj_get_s(x, "mode");
            if (m && !strcmp(m, gi_mode_key(p->mode)))
            {
                r->next = x->next;
                if (prev)
                    prev->next = r;
                else
                    modes->first = r;
                if (modes->last == x)
                    modes->last = r;
                x->next = NULL;
                gj_free(x);
                break;
            }
        }
        if (!x)
            gj_push(modes, r);
    }
    if ((cap = gj_get(report, "capture")))
        gj_put(cap, "probe_run", gj_bool(1));
    if (p->ended)
    {
        DeleteFile((CONST_STRPTR)p->jpath);
        DeleteFile((CONST_STRPTR)p->rpath);
    }
}

int gi_probe_run(gj *report, long timeout_s, int mode, gi_probe_progress_fn progress, void *ud, char *err,
                 size_t errlen)
{
    struct gi_probe p;
    int cancelled = 0;
    if (!gi_probe_start(&p, timeout_s, mode, err, errlen))
        return 0;
    for (;;)
    {
        Delay(10);
        if (gi_probe_poll(&p))
            break;
        if (progress && progress(ud, p.last))
        {
            cancelled = 1;
            break;
        }
    }
    gi_probe_finish(&p, report, cancelled);
    return 1;
}

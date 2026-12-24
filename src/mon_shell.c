/*
 * GPUInfo: monitoring from a Shell.
 *
 *   GPUInfo MONITOR [INTERVAL=1000] [DURATION=300] [CSV=RAM:gpu.csv]
 *           [LATENCY] [ADAPTER=01:00.0] [SESSION=Work:hdmi] [QUIET]
 *
 * SESSION records into its drawer, so it does not go with CSV.
 * One line per reading. Ctrl-C ends the session in order: the CSV file is
 * completed and the summary printed. Ctrl-E sets a mark, as Ctrl+Alt+M
 * does in any program.
 */
#include "mon_aros.h"
#include "collect.h"
#include "gpuinfo.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int program(char *buf, size_t len)
{
    char name[108];
    if (!NameFromLock(GetProgramDir(), (STRPTR)buf, (LONG)len) || !GetProgramName((STRPTR)name, sizeof(name)))
        return 0;
    AddPart((STRPTR)buf, FilePart((CONST_STRPTR)name), (LONG)len);
    return 1;
}

static int shown(const struct mon_series *s, const char *card)
{
    if (s->status != MON_OK && s->status != MON_STALE)
        return 0;
    if (card && *card && *s->card && *s->card != '?' && strcmp(s->card, card))
        return 0;
    switch (s->role)
    {
    case MON_R_TEMP: case MON_R_POWER: case MON_R_VOLT: case MON_R_FAN_RPM: case MON_R_VRAM_PCT: case MON_R_PCIE_GEN:
    case MON_R_PCIE_WIDTH: case MON_R_VBLANK: case MON_R_CPU: case MON_R_MEMFREE: case MON_R_DELAY_MAX:
    case MON_R_DELAY_AVG: case MON_R_GPULOAD: case MON_R_GPUCLOCK:
        return 1;
    default:
        return 0;
    }
}

static void print_row(void)
{
    char b[1400], when[40], v[40];
    static char card[24];
    size_t n;
    int i;
    ObtainSemaphoreShared(&mon.sem);
    mon_clock_text(&mon.wall, mon.d.now_ms, when, sizeof(when));
    n = (size_t)snprintf(b, sizeof(b), "%.8s", when + 11);
    card[0] = 0;
    for (i = 0; i < mon.d.nseries && n < sizeof(b) - 1; i++)
    {
        const struct mon_series *s = &mon.d.s[i];
        if (!shown(s, mon.cfg.card))
            continue;
        if (*s->card && strcmp(s->card, card))
        {
            n += (size_t)snprintf(b + n, sizeof(b) - n, " | %s", *s->card == '?' ? "unassigned" : s->card);
            snprintf(card, sizeof(card), "%s", s->card);
            if (n >= sizeof(b))
                break;
        }
        if (s->status == MON_STALE)
            snprintf(v, sizeof(v), "no answer");
        else
            mon_format(v, sizeof(v), s->unit, s->cur);
        n += (size_t)snprintf(b + n, sizeof(b) - n, ", %s %s",
                              s->role == MON_R_DELAY_MAX ? "delay max" : s->role == MON_R_DELAY_AVG ? "avg" :
                              s->role == MON_R_CPU && !strcmp(s->key, "sys/cpu") ? "CPU" :
                              s->role == MON_R_MEMFREE ? "free" : s->role == MON_R_PCIE_GEN ? "PCIe" :
                              s->role == MON_R_PCIE_WIDTH ? "" : s->role == MON_R_VRAM_PCT ? "VRAM" : s->label, v);
    }
    ReleaseSemaphore(&mon.sem);
    printf("%s\n", b);
    fflush(stdout);
}

int mon_shell(const struct mon_shell_args *a)
{
    struct mon_config cfg;
    char err[300], set[300], told[200] = "";
    BYTE sig = AllocSignal(-1);
    ULONG rowsig = sig >= 0 ? 1UL << sig : SIGBREAKF_CTRL_F;
    unsigned long rows = 0;
    int rc = RETURN_OK, asked = 0, first = 1;
    mon_ticks start = 0;
    char *text;
    size_t len;

    memset(&cfg, 0, sizeof(cfg));
    cfg.interval_ms = a->interval ? a->interval : 1000;
    cfg.period_ms = MON_PERIOD_MS;
    cfg.delay_only = a->latency;
    set[0] = 0;
    if (!mon_interval_valid(cfg.interval_ms))
    {
        fprintf(stderr, "GPUInfo: INTERVAL must be 250, 500, 1000, 2000 or 5000 (ms)\n");
        rc = RETURN_ERROR;
        goto out;
    }
    if (a->duration < 0)
    {
        fprintf(stderr, "GPUInfo: DURATION is in seconds\n");
        rc = RETURN_ERROR;
        goto out;
    }
    if (a->session && a->csv)
    {
        fprintf(stderr, "GPUInfo: SESSION records into its own drawer; give either SESSION or CSV\n");
        rc = RETURN_ERROR;
        goto out;
    }
    if (a->adapter)
        snprintf(cfg.card, sizeof(cfg.card), "%s", a->adapter);
    if (!program(cfg.prog, sizeof(cfg.prog)))
    {
        fprintf(stderr, "GPUInfo: the program's own file was not found\n");
        rc = RETURN_ERROR;
        goto out;
    }
    if (a->session)
    {
        struct gi_options opts;
        gj *r;
        int ok;
        memset(&opts, 0, sizeof(opts));
        opts.entry = "shell";
        r = gi_collect(&opts, NULL, NULL);
        if (cfg.card[0] && r)
        {
            const gj *c = gj_path(r, "pci.display_controllers");
            for (c = c ? c->first : NULL; c; c = c->next)
                if (gj_get_s(c, "address") && !strcmp(gj_get_s(c, "address"), cfg.card))
                    break;
            if (!c)
            {
                fprintf(stderr, "GPUInfo: there is no graphics card at %s\n", cfg.card);
                gj_free(r);
                rc = RETURN_ERROR;
                goto out;
            }
        }
        snprintf(err, sizeof(err), "out of memory");
        ok = r && mon_new_drawer(a->session, set, sizeof(set), err, sizeof(err)) && mon_save_set(set, r, 0, err, sizeof(err));
        gj_free(r);
        if (!ok)
        {
            fprintf(stderr, "GPUInfo: %s\n", err);
            rc = RETURN_ERROR;
            goto out;
        }
        snprintf(cfg.csv, sizeof(cfg.csv), "%s", set);
        if (!AddPart((STRPTR)cfg.csv, (CONST_STRPTR)"monitor.csv", sizeof(cfg.csv)))
        {
            fprintf(stderr, "GPUInfo: the path is too long\n");
            rc = RETURN_ERROR;
            goto out;
        }
    }
    if (a->csv && !(cfg.claim = mon_claim_name(a->csv, cfg.csv, sizeof(cfg.csv), err, sizeof(err))))
    {
        fprintf(stderr, "GPUInfo: %s\n", err);
        rc = RETURN_ERROR;
        goto out;
    }

    if (!mon_session_start(&cfg, FindTask(NULL), rowsig, err, sizeof(err)))
    {
        fprintf(stderr, "GPUInfo: %s\n", err);
        rc = RETURN_ERROR;
        goto out;
    }
    while (mon.state != MON_ST_IDLE)
    {
        ULONG got = Wait(rowsig | SIGBREAKF_CTRL_C | SIGBREAKF_CTRL_E);
        if (first && mon.state == MON_ST_RUNNING)
        {
            first = 0;
            start = mon_now();
            if (!a->quiet)
            {
                if (cfg.csv[0])
                    printf("GPUInfo: writing %s\n", cfg.csv);
                printf("GPUInfo: monitoring every %ld ms%s%s. Ctrl-C ends it, Ctrl-E%s%s sets a mark.\n", cfg.interval_ms,
                       cfg.delay_only ? ", wake-up delays and system only" : "", a->duration ? ", for the time given" : "",
                       mon.hotkey[0] ? " or " : "", mon.hotkey);
                fflush(stdout);
            }
        }
        if (got & SIGBREAKF_CTRL_E)
            mon_session_mark(NULL);
        if (mon.rows_seen != rows)
        {
            rows = mon.rows_seen;
            if (!a->quiet && !asked)
                print_row();
        }
        if (strcmp(told, mon.status))
        {
            /* once per kind of trouble, not once per second */
            if (mon.status[0] && strncmp(told, mon.status, 24))
                fprintf(stderr, "GPUInfo: %s\n", mon.status);
            snprintf(told, sizeof(told), "%s", mon.status);
        }
        if (!asked && ((got & SIGBREAKF_CTRL_C) ||
                       (a->duration && !first &&
                        (double)(mon_now() - start) / mon_clk.per_us >= a->duration * 1e6)))
        {
            asked = 1;
            mon_session_ask_stop();
        }
    }
    mon_session_wait();
    if (!mon.rows_seen)
    {
        fprintf(stderr, "GPUInfo: %s\n", mon.status[0] ? mon.status : "no reading was made");
        rc = RETURN_ERROR;
    }
    else if (mon.csv_dropped)
        rc = RETURN_WARN;
    if (set[0] && !mon_save_set(set, NULL, 0, err, sizeof(err)))
    {
        fprintf(stderr, "GPUInfo: %s\n", err);
        rc = RETURN_ERROR;
    }
    if (!a->quiet && mon.rows_seen && (text = mon_session_summary(&len)))
    {
        printf("\n");
        fwrite(text, 1, len, stdout);
        fflush(stdout);
        free(text);
        if (set[0])
            printf("\nGPUInfo: the session is in %s\n", set);
    }
out:
    mon_session_free();
    if (sig >= 0)
        FreeSignal(sig);
    return rc;
}

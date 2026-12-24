/*
 * GPUInfo: the monitoring session.
 *
 * A process of its own makes one row per step. It takes the wake-up delays
 * the measuring task has left, reads the few values that cost nothing
 * (free memory, exec's counters) and copies what the reading processes
 * have published. It waits for them at most a sixth of a second, and only
 * as long as the last reading was answered; a driver that hangs therefore
 * leaves its values stale and nothing else.
 */
#include "mon_aros.h"
#include "collect.h"
#include "gpuinfo.h"

#include <devices/timer.h>
#include <dos/dostags.h>
#include <libraries/commodities.h>
#include <proto/alib.h>
#include <proto/commodities.h>
#ifndef GI_ABI_V11
#include <resources/task.h>
#include <proto/task.h>
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct mon_session mon;
struct Library *CxBase;
#ifndef GI_ABI_V11
APTR TaskResBase;
#endif

long mon_history_rows = MON_HISTORY_MS / 250 + 1;     /* a test shortens it to see the history go round */
#define ROWS mon_history_rows
#define ROW_SAMPLES 1024
#define NEW_EVENT_MS 20         /* delays from here on get a CSV line of their own */
#define EVENTS_PER_ROW 20

static struct
{
    struct Task *client, *task;
    ULONG client_sig, cmd_sig, work_sig;
    volatile int stop, reset;
    volatile int marks;
    char mark_text[80];
    volatile long new_interval;
    struct SignalSemaphore marksem;
    mon_ticks t0;
    double eclock_gap, uptime_gap;  /* us between the processor's counter and timer.device's clocks */
    int eclock_known;
    struct mon_share *share[MON_KINDS];
    int step[MON_KINDS];        /* rows until the next reading */
    int warned[MON_KINDS];
    struct mon_csv csv;
    int header_done, csv_on;
    double woke_prev;
    struct mon_delay_row row;
    ULONG disp, disp_known;
    double disp_t;
    struct { long long value; mon_ticks at; int have; } last[MON_KINDS][MON_MAX_CHAN];
    int placeholders, told[MON_KINDS];
    int got[MON_KINDS];         /* the reading process has answered in this session */
    unsigned long marks_made;
    char line[24000];
} E;

static double ms_of(mon_ticks t)
{
    return t >= E.t0 ? (double)(t - E.t0) / mon_clk.per_us / 1000 : -((double)(E.t0 - t) / mon_clk.per_us / 1000);
}

static double now_ms(void)
{
    return ms_of(mon_now());
}

/*** Writing ****************************************************************/

static void csv_put(int len)
{
    if (len > 0 && E.csv_on && !mon_file_put(E.line, (size_t)len))
        mon.csv_dropped++;
}

/* Into the list and, once the header is out, into the file. The session's
   semaphore is held. */
static void event(double t, int type, double value, double part, const char *text)
{
    mon_event_add(&mon.d, t, type, value, part, text);
    if (E.csv_on && E.header_done)
        csv_put(mon_csv_event(&E.csv, &mon.d, &mon.wall, mon.cfg.card,
                              mon_event_at(&mon.d, mon_event_count(&mon.d) - 1), E.line, sizeof(E.line)));
}

/*** Series *****************************************************************/

static struct mon_series *series(const char *key, const char *card, const char *label, const char *source, int src,
                                 int role, int unit)
{
    int before = mon.d.nseries, i, k;
    /* a placeholder for "nobody reports this" becomes the real thing */
    if (role != MON_R_NONE && mon_find(&mon.d, key) < 0)
        for (i = 0; i < mon.d.nseries; i++)
        {
            struct mon_series *s = &mon.d.s[i];
            if (s->role == role && !strcmp(s->card, card) && !strncmp(s->key, "none/", 5))
            {
                snprintf(s->key, sizeof(s->key), "%s", key);
                snprintf(s->label, sizeof(s->label), "%s", label);
                snprintf(s->source, sizeof(s->source), "%s", source);
                s->src = src;
                s->unit = unit;
                return s;
            }
        }
    i = mon_series(&mon.d, key, card, label, source, src, role, unit);
    if (i < 0)
        return NULL;
    if (i == before)
    {
        double *h = AllocVec(ROWS * (sizeof(double) + 1), MEMF_ANY);
        for (k = 0; h && k < ROWS; k++)
            h[k] = NAN;
        mon.d.s[i].hist = h;
        if ((mon.d.s[i].state = h ? (unsigned char *)(h + ROWS) : NULL))
            memset(mon.d.s[i].state, MON_ROW_ABSENT, ROWS);
        /* two sensors of one kind on one card: say which is which */
        for (k = 0; k < i; k++)
            if (!strcmp(mon.d.s[k].card, card) && !strcmp(mon.d.s[k].label, mon.d.s[i].label))
            {
                char l[80];
                int n = 2, j;
                for (j = 0; j < k; j++)
                    n += !strcmp(mon.d.s[j].card, card) && !strncmp(mon.d.s[j].label, label, strlen(label));
                snprintf(l, sizeof(l), "%.56s (%d)", label, n);
                for (j = 0; j < i; j++)
                    if (!strcmp(mon.d.s[j].label, l) && !strcmp(mon.d.s[j].card, card))
                    {
                        snprintf(l, sizeof(l), "%.56s (%d)", label, ++n);
                        j = -1;
                    }
                snprintf(mon.d.s[i].label, sizeof(mon.d.s[i].label), "%.63s", l);
                break;
            }
        if (E.header_done)
        {
            char t[96];
            snprintf(t, sizeof(t), "%.80s%s", mon.d.s[i].label, " appeared");
            event(mon.d.now_ms, MON_EV_NEW, 0, 0, t);
        }
    }
    return &mon.d.s[i];
}

static void system_value(const char *key, const char *label, const char *source, int role, int unit, double v, double t)
{
    struct mon_series *s = series(key, "", label, source, MON_SRC_SYSTEM, role, unit);
    if (s)
    {
        s->hold_ms = mon.cfg.interval_ms * 1.8;
        mon_value(s, v, t);
    }
}

/*** Processor and memory ***************************************************/

/* A kernel for several processors. What processor.resource gives there is
   no load: mainline counts its idle task as work, so an idle system shows
   100 %. But the kernel measures the share of every task once a second, and
   what the idle task of a processor did not get was used. */
#ifndef GI_ABI_V11
static struct Task *idle_task[16];
static int nidle;

static void find_idle_tasks(void)
{
    struct TaskList *l;
    struct Task *t;
    nidle = 0;
    if (!(TaskResBase = OpenResource((CONST_STRPTR)"task.resource")) || !(l = LockTaskList(LTF_ALL)))
        return;
    while ((t = NextTaskEntry(l, LTF_ALL)) && nidle < 16)
        if (t->tc_Node.ln_Pri == -128 && t->tc_Node.ln_Name && strstr((const char *)t->tc_Node.ln_Name, "Idle"))
            idle_task[nidle++] = t;
    UnLockTaskList(l, LTF_ALL);
}

static int processors_load(double *avg, double *top)
{
    double sum = 0, max = 0;
    int i;
    for (i = 0; i < nidle; i++)
    {
        ULONG use = 0;
        struct TagItem q[] = { { TaskTag_CPUUsage, (IPTR)&use }, { TAG_DONE, 0 } };
        double p;
        QueryTaskTagList(idle_task[i], q);
        p = 100 - use / 4294967295.0 * 100;
        sum += p;
        if (p > max)
            max = p;
    }
    if (!nidle)
        return 0;
    *avg = sum / nidle;
    *top = max;
    return nidle;
}
#else
static void find_idle_tasks(void)
{
}

static int processors_load(double *avg, double *top)
{
    (void)avg; (void)top;
    return 0;
}
#endif

static void read_system(double t)
{
    ULONG disp = SysBase->DispCount;
    if (mon_delay_state_valid())
    {
        if (E.row.span_us > 0)
        {
            snprintf(mon.cpu_source, sizeof(mon.cpu_source), "state of the running task, sampled every %ld ms",
                     mon.cfg.period_ms);
            system_value("sys/cpu", "Processor load", mon.cpu_source, MON_R_CPU, MON_U_PERCENT,
                         E.row.busy_us / E.row.span_us * 100, t);
        }
    }
    else
    {
        double avg = 0, top = 0;
        int n = processors_load(&avg, &top);
        if (n)
        {
            snprintf(mon.cpu_source, sizeof(mon.cpu_source), "share the idle tasks did not get, %d processor%s, renewed every second",
                     n, n == 1 ? "" : "s");
            system_value("sys/cpu", "Processor load", mon.cpu_source, MON_R_CPU, MON_U_PERCENT, avg, t);
            if (n > 1)
                system_value("sys/cpumax", "Load of the busiest processor", mon.cpu_source, MON_R_CPU, MON_U_PERCENT,
                             top, t);
        }
        else
        {
            struct mon_series *s = series("sys/cpu", "", "Processor load", "", MON_SRC_SYSTEM, MON_R_CPU, MON_U_PERCENT);
            if (s)
                mon_no_value(s, MON_UNAVAILABLE, "this kernel does not tell it");
        }
    }
    system_value("sys/memfree", "Free memory", "exec AvailMem", MON_R_MEMFREE, MON_U_BYTES,
                 (double)AvailMem(MEMF_ANY), t);
    if (!E.disp_known)
        series("sys/dispatch", "", "Task switches", "exec DispCount, difference over time", MON_SRC_SYSTEM, MON_R_DISPATCH,
               MON_U_PER_S);
    else if (t > E.disp_t)
        system_value("sys/dispatch", "Task switches", "exec DispCount, difference over time", MON_R_DISPATCH, MON_U_PER_S,
                     (double)(ULONG)(disp - E.disp) * 1000 / (t - E.disp_t), t);
    E.disp = disp;
    E.disp_t = t;
    E.disp_known = 1;
}

/*** Delays *****************************************************************/

static void delay_value(const char *key, const char *label, int role, double us, double t)
{
    struct mon_series *s = series(key, "", label, "GPUInfo measuring task", MON_SRC_DELAY, role, MON_U_MS);
    if (s)
    {
        s->hold_ms = mon.cfg.interval_ms * 1.8;
        mon_value(s, us / 1000, t);
    }
}

static void read_delays(double t)
{
    struct mon_raw_wake r;
    int shown = 0;
    unsigned long lost;
    mon_delay_row_reset(&E.row);
    while (mon_delay_get(&r))
    {
        struct mon_wake w;
        double late;
        w.due = ms_of(r.due) * 1000;
        w.timer = ms_of(r.timer) * 1000;
        w.woke = ms_of(r.woke) * 1000;
        w.prev = E.woke_prev;
        w.busy = r.busy;
        w.task = r.task[0] ? r.task : NULL;
        w.missed = r.missed;
        E.woke_prev = w.woke;
        mon_delay_add(&mon.d, &E.row, &w);
        late = (w.woke - w.due) / 1000;
        if (late >= NEW_EVENT_MS && shown < EVENTS_PER_ROW)
        {
            event(w.due / 1000, MON_EV_DELAY, late, (w.timer - w.due) / 1000, r.busy ? r.task : "");
            shown++;
        }
    }
    if ((lost = mon_delay_lost()))
        mon.d.delay.lost += lost;
    if (!E.row.n)
        return;
    delay_value("delay/max", "Largest wake-up delay", MON_R_DELAY_MAX, E.row.max, t);
    delay_value("delay/avg", "Average wake-up delay", MON_R_DELAY_AVG, E.row.sum / E.row.n, t);
    delay_value("delay/timer", "Largest delay, timer part", MON_R_TIMER_MAX, E.row.timer_max, t);
}

/* timer.device has two clocks: the time since the start, and the EClock,
   which follows the system time when that is set. Both against the
   processor's counter since the last row tell a changed system time from
   time that timer.device lost. Steps below 40 ms are not reported. */
static void compare_clocks(double t)
{
    double now = t * 1000, up, ec, set, lost;
    char b[96];
    if (!mon_clk.tsc)
        return;
    now = (double)(mon_now() - E.t0) / mon_clk.per_us;
    ec = (double)mon_eclock_us() - now;
    up = (double)mon_uptime_us() - now;
    if (E.eclock_known)
    {
        lost = up - E.uptime_gap;
        set = ec - E.eclock_gap - lost;
        if (fabs(set) > 40000)
        {
            snprintf(b, sizeof(b), "the system time was changed by %+.0f ms", set / 1000);
            event(t, MON_EV_CLOCK, 0, 0, b);
        }
        if (fabs(lost) > 40000)
        {
            snprintf(b, sizeof(b), "timer.device's clock is off by %+.0f ms against the processor's counter", lost / 1000);
            event(t, MON_EV_CLOCK, 0, 0, b);
        }
    }
    E.eclock_gap = ec;
    E.uptime_gap = up;
    E.eclock_known = 1;
}

/*** The reading processes **************************************************/

static struct mon_share *kept[MON_KINDS];   /* still waiting for a driver from an earlier session */

static void start_reader(int kind)
{
    struct mon_share *s = kept[kind];
    char cmd[400];
    BPTR in, out;
    kept[kind] = NULL;
    if (s)
    {
        Forbid();
        if (s->worker_gone)
        {
            Permit();
            FreeVec(s);
            s = NULL;
        }
        else
        {
            /* it has not come back yet: no second one is started */
            s->quit = 0;
            s->client = FindTask(NULL);
            s->client_sig = E.work_sig;
            Permit();
            E.share[kind] = s;
            return;
        }
    }
    if (!(s = AllocVec(sizeof(*s), MEMF_PUBLIC | MEMF_CLEAR)))
        return;
    InitSemaphore(&s->sem);
    s->self = s;
    s->kind = kind;
    s->client = FindTask(NULL);
    s->client_sig = E.work_sig;
    s->per_us = mon_clk.per_us;
    s->tsc = mon_clk.tsc;
    s->asked = 1;
    s->started = mon_now();
    snprintf(s->busy_with, sizeof(s->busy_with), "start of the reading process");
    s->magic = MON_SHARE_MAGIC;
    snprintf(cmd, sizeof(cmd), "\"%s\" MONWORKER=%llx", mon.cfg.prog, (unsigned long long)(IPTR)s);
    in = Open((CONST_STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((CONST_STRPTR)"NIL:", MODE_NEWFILE);
    if (SystemTags((CONST_STRPTR)cmd, SYS_Input, (IPTR)in, SYS_Output, (IPTR)out, SYS_Asynch, TRUE, NP_StackSize, 131072,
                   NP_Priority, 0, TAG_DONE) == -1)
    {
        if (in)
            Close(in);
        if (out)
            Close(out);
        FreeVec(s);
        return;
    }
    E.share[kind] = s;
}

static void ask(int kind)
{
    struct mon_share *s = E.share[kind];
    if (!s || s->asked != s->answered)
        return;
    s->started = mon_now();
    s->asked++;
    Forbid();
    if (s->worker)
        Signal(s->worker, s->worker_sig);
    Permit();
}

static int waiting_for(void)
{
    int k;
    for (k = 0; k < MON_KINDS; k++)
        if (E.share[k] && E.share[k]->asked != E.share[k]->answered && !E.warned[k])
            return 1;
    return 0;
}

static void end_readers(void)
{
    int k, i, left;
    for (k = 0; k < MON_KINDS; k++)
        if (E.share[k])
        {
            E.share[k]->quit = 1;
            Forbid();
            if (E.share[k]->worker)
                Signal(E.share[k]->worker, E.share[k]->worker_sig);
            Permit();
        }
    for (i = 0; i < 25; i++)
    {
        for (left = 0, k = 0; k < MON_KINDS; k++)
            left += E.share[k] && !E.share[k]->worker_gone;
        if (!left)
            break;
        Delay(2);
    }
    for (k = 0; k < MON_KINDS; k++)
    {
        struct mon_share *s = E.share[k];
        if (!s)
            continue;
        E.share[k] = NULL;
        Forbid();
        s->client = NULL;
        if (s->worker_gone)
        {
            Permit();
            FreeVec(s);
        }
        else
        {
            Permit();
            kept[k] = s;
        }
    }
}

/* A reader that never came back keeps its share; it frees it if it ever does */
static void abandon_readers(void)
{
    int k;
    for (k = 0; k < MON_KINDS; k++)
    {
        struct mon_share *s = kept[k];
        int gone;
        kept[k] = NULL;
        if (!s)
            continue;
        Forbid();
        gone = s->worker_gone;
        s->client_gone = 1;
        s->quit = 1;
        Permit();
        if (gone)
            FreeVec(s);
    }
}

static void take_channel(int kind, int i, const struct mon_chan *c, double t, int late, const char *late_why)
{
    int src = kind == MON_KIND_CARD ? MON_SRC_CARD : MON_SRC_SENSOR, fresh, before;
    double hold = mon.cfg.interval_ms * (mon.every[kind] + 0.8);
    struct mon_series *s = NULL, *rs = NULL;
    char key[128], label[64];

    if (c->status == MON_WAITING)
        return;
    fresh = c->status == MON_OK && c->at != E.last[kind][i].at;
    if (!(c->flags & MON_CH_RATE))
    {
        if (!(s = series(c->key, c->card, c->label, c->source, src, c->role, c->unit)))
            return;
        s->hold_ms = hold;
        if (c->limit >= 0)
            s->limit = (double)c->limit;
    }
    if (c->flags & (MON_CH_COUNTER | MON_CH_RATE))
    {
        int only = c->flags & MON_CH_RATE;
        snprintf(key, sizeof(key), "%.118s/rate", c->key);
        snprintf(label, sizeof(label), only ? "%s" : "%.52s, increase", c->label);
        if ((rs = series(key, c->card, label, c->source, src, only ? c->role : MON_R_RATE,
                         only ? c->unit : MON_U_PER_S)))
            rs->hold_ms = hold;
    }
    before = s ? s->status : rs ? rs->status : MON_WAITING;
    if (late || c->status != MON_OK)
    {
        int st = late && c->status == MON_OK ? MON_STALE : c->status;
        const char *why = late && c->status == MON_OK ? late_why : c->reason;
        if (s)
            mon_no_value(s, st, why);
        if (rs)
            mon_no_value(rs, st, why);
        if (before == MON_OK && (st == MON_LOST || st == MON_STALE))
        {
            char b[96];
            snprintf(b, sizeof(b), "%s%s%.60s", c->card, *c->card ? " " : "", s ? s->label : rs ? rs->label : "");
            event(t, st == MON_LOST ? MON_EV_LOST : MON_EV_STALE, 0, 0, b);
        }
        if (c->status == MON_LOST)
            E.last[kind][i].have = 0;       /* a counter starts again when it comes back */
        return;
    }
    if (!fresh)
        return;
    if (before == MON_LOST || before == MON_STALE)
    {
        char b[96];
        snprintf(b, sizeof(b), "%s%s%.60s", c->card, *c->card ? " " : "", s ? s->label : rs ? rs->label : "");
        event(t, MON_EV_BACK, 0, 0, b);
    }
    if (s)
        mon_value(s, (double)c->value, t);
    if (rs)
    {
        double us = (double)(c->at - E.last[kind][i].at) / mon_clk.per_us;
        /* a counter that went back was started again: no increase */
        if (E.last[kind][i].have && us > 0 && c->value >= E.last[kind][i].value)
            mon_value(rs, (double)(c->value - E.last[kind][i].value) * 1e6 / us, t);
    }
    if (s && c->role == MON_R_VRAM_USED && c->limit > 0)
    {
        snprintf(key, sizeof(key), "%.118s/percent", c->key);
        if ((rs = series(key, c->card, "Video memory in use", c->source, src, MON_R_VRAM_PCT, MON_U_PERCENT)))
        {
            rs->hold_ms = hold;
            mon_value(rs, (double)c->value * 100 / c->limit, t);
        }
    }
    E.last[kind][i].value = c->value;
    E.last[kind][i].at = c->at;
    E.last[kind][i].have = 1;
}

static struct mon_chan chans[MON_MAX_CHAN];

static void read_shares(double t)
{
    int k, i, n;
    for (k = 0; k < MON_KINDS; k++)
    {
        struct mon_share *s = E.share[k];
        char busy[96], why[120];
        double age;
        int late;
        if (!s)
            continue;
        ObtainSemaphore(&s->sem);
        n = s->nchan;
        memcpy(chans, s->chan, n * sizeof(chans[0]));
        memcpy(busy, s->busy_with, sizeof(busy));
        mon.read_ms[k] = s->read_ms;
        if (k == MON_KIND_CARD)
        {
            mon.ncards = s->ncards;
            memcpy(mon.cards, s->cards, sizeof(mon.cards));
        }
        ReleaseSemaphore(&s->sem);
        /* a source that takes long is read less often */
        mon.every[k] = mon_read_every(mon.cfg.interval_ms, mon.read_ms[k]);
        if (s->asked == s->answered)
        {
            late = 0;
            E.got[k] = 1;
            if (E.warned[k])
            {
                E.warned[k] = 0;
                mon.status[0] = 0;
            }
        }
        else
        {
            age = (double)(mon_now() - s->started) / mon_clk.per_us / 1000;
            late = age > 2000 && age > mon.read_ms[k] * 4;
            if (late)
            {
                snprintf(why, sizeof(why), "no answer for %.0f s: %.80s", age / 1000, busy);
                snprintf(mon.status, sizeof(mon.status), "A driver has not answered for %.0f s (%s). The other values go on.",
                         age / 1000, busy);
                E.warned[k] = 1;
            }
        }
        for (i = 0; i < n; i++)
            take_channel(k, i, &chans[i], t, late, why);
    }
}

/* What is known about a source that nobody could be asked about yet:
   0 it has answered, 1 it has not, 2 its process was not started */
static int unheard(int kind)
{
    return E.got[kind] ? 0 : E.share[kind] ? 1 : 2;
}

/* What a card could have and nobody reports, with the reason: missing is
   shown as missing. As long as a source has not answered, "nobody reports
   it" is not known, and that is said instead. */
static void add_placeholders(void)
{
    static const struct
    {
        int kind, role, unit;
        const char *label, *why;
    } want[] =
    {
        { MON_KIND_SENSORS, MON_R_TEMP,      MON_U_CELSIUS, "GPU temperature",   "no sensor in the system declares this card" },
        { MON_KIND_SENSORS, MON_R_POWER,     MON_U_WATTS,   "Board power",       "no sensor in the system declares this card" },
        { MON_KIND_SENSORS, MON_R_VOLT,      MON_U_VOLTS,   "Core voltage",      "no sensor in the system declares this card" },
        { MON_KIND_SENSORS, MON_R_FAN_RPM,   MON_U_RPM,     "Fan speed",         "no sensor in the system declares this card" },
        { MON_KIND_CARD,    MON_R_VRAM_USED, MON_U_BYTES,   "Video memory used", "no driver that declares this card reports its memory" },
        { MON_KIND_SENSORS, MON_R_GPULOAD,   MON_U_PERCENT, "GPU load",          "no AROS driver publishes it" },
        { MON_KIND_SENSORS, MON_R_GPUCLOCK,  MON_U_HZ,      "GPU clock",         "no AROS driver publishes it" },
        { MON_KIND_CARD,    MON_R_MEMCLOCK,  MON_U_HZ,      "Memory clock",      "no AROS driver publishes it" },
#if GI_HAVE_DISPLAY_CLASS
        { MON_KIND_CARD,    MON_R_VBLANK,    MON_U_HZ,      "Frames shown",      "no driver that declares this card counts frames" },
#else
        { MON_KIND_CARD,    MON_R_VBLANK,    MON_U_HZ,      "Frames shown",      "this system has no frame counter" },
#endif
    };
    int c, i, k, how, changed = 0;
    if (!mon.ncards)
        return;
    for (k = 0; k < MON_KINDS; k++)
        changed |= E.told[k] != unheard(k);
    if (E.placeholders && !changed)
        return;
    for (k = 0; k < MON_KINDS; k++)
        if (E.share[k] && E.share[k]->asked != E.share[k]->answered && !E.warned[k])
            return;
    E.placeholders = 1;
    for (k = 0; k < MON_KINDS; k++)
        E.told[k] = unheard(k);
    for (c = 0; c < mon.ncards; c++)
        for (i = 0; i < (int)(sizeof(want) / sizeof(want[0])); i++)
        {
            char key[64];
            struct mon_series *s;
            for (k = 0; k < mon.d.nseries; k++)
                if (mon.d.s[k].role == want[i].role && !strcmp(mon.d.s[k].card, mon.cards[c].addr) &&
                    strncmp(mon.d.s[k].key, "none/", 5))
                    break;
            if (k < mon.d.nseries)
                continue;
            snprintf(key, sizeof(key), "none/%s/%d", mon.cards[c].addr, want[i].role);
            s = series(key, mon.cards[c].addr, want[i].label, "", MON_SRC_SENSOR, MON_R_NONE, want[i].unit);
            if (s)
            {
                s->role = want[i].role;
                how = E.told[want[i].kind];
                if (how == 1)
                    mon_no_value(s, MON_STALE, "the driver has not answered since the session started");
                else
                    mon_no_value(s, MON_UNAVAILABLE,
                                 how ? "the process that reads it could not be started" : want[i].why);
            }
        }
}

/*** One step ***************************************************************/

static void take_marks(double t)
{
    char text[80];
    int n;
    ObtainSemaphore(&E.marksem);
    n = E.marks;
    E.marks = 0;
    snprintf(text, sizeof(text), "%s", E.mark_text);
    E.mark_text[0] = 0;
    ReleaseSemaphore(&E.marksem);
    while (n-- > 0)
    {
        char b[96];
        E.marks_made++;
        if (*text)
            snprintf(b, sizeof(b), "Mark %lu: %s", E.marks_made, text);
        else
            snprintf(b, sizeof(b), "Mark %lu", E.marks_made);
        event(t, MON_EV_MARK, 0, 0, b);
        text[0] = 0;
    }
}

static void write_header(double t)
{
    char b[200];
    size_t n;
    int i;
    E.header_done = 1;
    if (E.csv_on)
        csv_put(mon_csv_header(&E.csv, &mon.d, mon.cfg.card, E.line, sizeof(E.line)));
    n = (size_t)snprintf(b, sizeof(b), "GPUInfo " GI_VERSION " " GI_TARGET);
    for (i = 0; i < mon.ncards && n < sizeof(b); i++)
        n += (size_t)snprintf(b + n, sizeof(b) - n, ", %s is %s", mon.cards[i].addr, mon.cards[i].ids);
    event(t, MON_EV_START, 0, 0, b);
}

static void one_row(void)
{
    double t = now_ms();
    int k;
    ObtainSemaphore(&mon.sem);
    mon.d.now_ms = t;
    read_delays(t);
    read_system(t);
    read_shares(t);
    add_placeholders();
    if (!E.header_done)
        write_header(t);
    compare_clocks(t);
    mon_delay_keep(&E.row, &mon.d.row);
    if (E.csv_on)
    {
        char e[200];
        static unsigned long told;
        csv_put(mon_csv_row(&E.csv, &mon.d, &mon.wall, mon.cfg.card, t, &mon.d.row, E.line, sizeof(E.line)));
        if (mon_file_error(e, sizeof(e)))
        {
            snprintf(mon.status, sizeof(mon.status), "%.150s. Measuring goes on; writing is tried again.", e);
            told = mon.csv_dropped + 1;
        }
        else if (told)
        {
            char b[96];
            mon.status[0] = 0;
            snprintf(b, sizeof(b), "the file is written again, %lu rows lost", mon.csv_dropped);
            told = 0;
            event(t, MON_EV_FILE, 0, 0, b);
        }
    }
    mon_row(&mon.d, t);
    mon.rows_seen++;
    ReleaseSemaphore(&mon.sem);
    for (k = 0; k < MON_KINDS; k++)
        if (E.step[k] > 0)
            E.step[k]--;
}

static void tell_client(void)
{
    if (E.client)
        Signal(E.client, E.client_sig);
}

/*** The hot key ************************************************************/

static struct MsgPort *cxport;
static CxObj *broker;

static void hotkey_open(void)
{
    static struct NewBroker nb =
    {
        NB_VERSION, (STRPTR)"GPUInfo monitoring", (STRPTR)"GPUInfo: mark a moment", (STRPTR)"Ctrl Alt M sets a mark",
        NBU_UNIQUE, 0, 0, 0, 0
    };
    CxObj *key;
    mon.hotkey[0] = 0;
    if (!(CxBase = OpenLibrary((CONST_STRPTR)"commodities.library", 37)))
        return;
    if ((cxport = CreateMsgPort()))
    {
        nb.nb_Port = cxport;
        if ((broker = CxBroker(&nb, NULL)))
        {
            if ((key = HotKey((STRPTR)"rawkey ctrl alt m", cxport, 1)))
            {
                AttachCxObj(broker, key);
                if (!CxObjError(broker) && !CxObjError(key))
                {
                    ActivateCxObj(broker, TRUE);
                    snprintf(mon.hotkey, sizeof(mon.hotkey), "Ctrl+Alt+M");
                }
            }
        }
    }
}

static void hotkey_close(void)
{
    struct Message *m;
    if (broker)
        DeleteCxObjAll(broker);
    broker = NULL;
    if (cxport)
    {
        while ((m = GetMsg(cxport)))
            ReplyMsg(m);
        DeleteMsgPort(cxport);
    }
    cxport = NULL;
    if (CxBase)
        CloseLibrary(CxBase);
    CxBase = NULL;
}

/*** The process ************************************************************/

static void session_process(void)
{
    BYTE cs = AllocSignal(-1), ws = AllocSignal(-1);
    struct MsgPort *port = CreateMsgPort();
    struct timerequest *tr = port ? (struct timerequest *)CreateIORequest(port, sizeof(*tr)) : NULL;
    int timer = tr && !OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest *)tr, 0);
    int running = 0, k, was_paused = 0;
    void *claim = mon.cfg.claim;
    char err[200];
    double next;
    ULONG psig = port ? 1UL << port->mp_SigBit : 0, xsig;

    ((struct Process *)FindTask(NULL))->pr_WindowPtr = (APTR)-1;
    E.task = FindTask(NULL);
    err[0] = 0;
    if (cs < 0 || ws < 0 || !timer)
        snprintf(err, sizeof(err), "the session could not be started (timer.device or signals)");
    else
    {
        E.cmd_sig = 1UL << cs;
        E.work_sig = 1UL << ws;
        if (mon.cfg.csv[0] && !mon_file_start(mon.cfg.csv, claim, err, sizeof(err)))
            claim = NULL;
        else
        {
            if ((E.csv_on = mon.cfg.csv[0] != 0))
                claim = NULL;
            running = mon_delay_start(mon.cfg.period_ms, err, sizeof(err));
        }
    }
    if (!running)
    {
        snprintf(mon.status, sizeof(mon.status), "%s", err);
        goto end;
    }
    find_idle_tasks();
    hotkey_open();
    xsig = cxport ? 1UL << cxport->mp_SigBit : 0;
    if (!mon.cfg.delay_only)
        for (k = 0; k < MON_KINDS; k++)
        {
            start_reader(k);
            if (!E.share[k])
                snprintf(mon.status, sizeof(mon.status), "The process that reads the %s could not be started. "
                         "The other values go on.", k == MON_KIND_CARD ? "cards" : "sensors");
        }
    /* The first reading finds the sensors; the columns are set after it */
    for (k = 0; k < 30 && waiting_for() && !E.stop; k++)
        Delay(5);
    {
        struct mon_raw_wake w;
        while (mon_delay_get(&w))   /* taken while the readers were starting */
            ;
    }
    mon.state = MON_ST_RUNNING;
    tell_client();
    next = now_ms() + mon.cfg.interval_ms;
    while (!E.stop)
    {
        double now = now_ms(), wait = next - now;
        ULONG got;
        if (wait < 1)
            wait = 1;
        tr->tr_node.io_Command = TR_ADDREQUEST;
        tr->tr_time.tv_secs = (ULONG)(wait / 1000);
        tr->tr_time.tv_micro = (ULONG)(fmod(wait, 1000) * 1000);
        SetSignal(0, psig);     /* an aborted request leaves its signal set */
        SendIO((struct IORequest *)tr);
        got = Wait(psig | E.cmd_sig | xsig);
        if (!CheckIO((struct IORequest *)tr))
            AbortIO((struct IORequest *)tr);
        WaitIO((struct IORequest *)tr);
        if (got & xsig)
        {
            CxMsg *m;
            while ((m = (CxMsg *)GetMsg(cxport)))
            {
                int hit = CxMsgType(m) == CXM_IEVENT;
                ReplyMsg((struct Message *)m);
                if (hit)
                    mon_session_mark(NULL);
            }
        }
        if (E.new_interval)
        {
            char b[96];
            ObtainSemaphore(&mon.sem);
            mon.cfg.interval_ms = E.new_interval;
            E.new_interval = 0;
            snprintf(b, sizeof(b), "sampling every %ld ms", mon.cfg.interval_ms);
            event(now_ms(), MON_EV_INTERVAL, 0, 0, b);
            ReleaseSemaphore(&mon.sem);
            next = now_ms() + mon.cfg.interval_ms;
        }
        if (E.reset)
        {
            E.reset = 0;
            ObtainSemaphore(&mon.sem);
            mon.d.now_ms = now_ms();
            mon_reset_stats(&mon.d);
            event(mon.d.now_ms, MON_EV_RESET, 0, 0, "statistics start again");
            ReleaseSemaphore(&mon.sem);
        }
        if (E.marks)
        {
            ObtainSemaphore(&mon.sem);
            take_marks(now_ms());
            ReleaseSemaphore(&mon.sem);
            mon_file_flush();
            tell_client();
        }
        if ((mon.state == MON_ST_PAUSED) != was_paused)
        {
            struct mon_raw_wake w;
            was_paused = !was_paused;
            if (was_paused)
            {
                mon_delay_pause(1);
                one_row();                  /* what was measured until now */
            }
            ObtainSemaphore(&mon.sem);
            mon_row_gap(&mon.d, now_ms());
            event(now_ms(), was_paused ? MON_EV_PAUSE : MON_EV_RESUME, 0, 0, was_paused ? "paused" : "resumed");
            ReleaseSemaphore(&mon.sem);
            if (!was_paused)
            {
                while (mon_delay_get(&w))
                    ;
                E.woke_prev = -1;
                E.disp_known = 0;
                E.eclock_known = 0;
                memset(E.last, 0, sizeof(E.last));
                mon_delay_pause(0);
                next = now_ms() + mon.cfg.interval_ms;
            }
            mon_file_flush();
            tell_client();
        }
        if (was_paused)
        {
            next = now_ms() + 1000;
            continue;
        }
        now = now_ms();
        if (now + 1 < next)
            continue;
        next += mon.cfg.interval_ms;
        if (next <= now)
            next = now + mon.cfg.interval_ms;
        /* ask, and give the readers a moment so that their values belong to this row */
        for (k = 0; k < MON_KINDS; k++)
            if (E.share[k] && E.step[k] <= 0)
            {
                ask(k);
                E.step[k] = mon.every[k];
            }
        if (waiting_for())
        {
            double until = now + (mon.cfg.interval_ms < 600 ? mon.cfg.interval_ms / 3 : 160);
            while (waiting_for() && (wait = until - now_ms()) > 0)
            {
                tr->tr_node.io_Command = TR_ADDREQUEST;
                tr->tr_time.tv_secs = 0;
                tr->tr_time.tv_micro = (ULONG)(wait * 1000);
                SetSignal(0, psig);     /* an aborted request leaves its signal set */
                SendIO((struct IORequest *)tr);
                Wait(psig | E.work_sig);
                if (!CheckIO((struct IORequest *)tr))
                    AbortIO((struct IORequest *)tr);
                WaitIO((struct IORequest *)tr);
            }
        }
        one_row();
        tell_client();
    }
    mon.state = MON_ST_STOPPING;
    if (!was_paused)
    {
        mon_delay_pause(1);
        one_row();      /* short, but the delays since the last row count */
    }
    ObtainSemaphore(&mon.sem);
    take_marks(now_ms());
    mon.d.now_ms = now_ms();
    event(mon.d.now_ms, MON_EV_STOP, 0, 0, "stopped");
    ReleaseSemaphore(&mon.sem);
end:
    gi_recording_end(claim);
    mon.cfg.claim = NULL;
    hotkey_close();
    end_readers();
    if (running)
        mon_delay_stop();
    if (E.csv_on)
    {
        char e[200];
        int bad;
        mon.csv_dropped += mon_file_stop();
        bad = mon_file_error(e, sizeof(e));
        if (bad)
        {
            snprintf(mon.status, sizeof(mon.status), "The CSV file is incomplete. %.150s", e);
            snprintf(mon.csv_error, sizeof(mon.csv_error), "%s", e);
        }
    }
    if (timer)
        CloseDevice((struct IORequest *)tr);
    if (tr)
        DeleteIORequest((struct IORequest *)tr);
    if (port)
        DeleteMsgPort(port);
    Forbid();
    mon.state = MON_ST_IDLE;
    tell_client();
    /* Forbid ends with the process, so the program's code stays until then */
}

/*** For the window and the Shell *******************************************/

static void free_history(void)
{
    int i;
    if (mon.d.s)
        for (i = 0; i < mon.d.nseries; i++)
            if (mon.d.s[i].hist)
                FreeVec(mon.d.s[i].hist);
    if (mon.d.s)
        FreeVec(mon.d.s);
    if (mon.d.t)
        FreeVec(mon.d.t);
    if (mon.d.kept)
        FreeVec(mon.d.kept);
    if (mon.d.ev)
        FreeVec(mon.d.ev);
    if (E.row.us)
        FreeVec(E.row.us);
    E.row.us = NULL;
    memset(&mon.d, 0, sizeof(mon.d));
}

static void init_once(void)
{
    static int done;
    Forbid();
    if (!done)
    {
        InitSemaphore(&mon.sem);
        InitSemaphore(&E.marksem);
        done = 1;
    }
    Permit();
}

static int not_started(const struct mon_config *cfg)
{
    gi_recording_end(cfg->claim);
    mon.state = MON_ST_IDLE;
    return 0;
}

int mon_session_start(const struct mon_config *cfg, struct Task *client, ULONG sig, char *err, size_t len)
{
    struct DateStamp ds;
    int idle;
    init_once();
    /* looked at and taken in one step: of two that start together one wins */
    Forbid();
    if ((idle = mon.state == MON_ST_IDLE))
    {
        mon.state = MON_ST_STARTING;
        E.task = NULL;
    }
    Permit();
    if (!idle)
    {
        gi_recording_end(cfg->claim);
        snprintf(err, len, "monitoring is running already");
        return 0;
    }
    if (!mon_clock_init(err, len))
        return not_started(cfg);
    ObtainSemaphore(&mon.sem);
    free_history();
    {
        struct SignalSemaphore keep = E.marksem;
        memset(&E, 0, sizeof(E));
        E.marksem = keep;
    }
    mon.cfg = *cfg;
    mon.status[0] = mon.cpu_source[0] = mon.hotkey[0] = 0;
    mon.csv_dropped = 0;
    mon.csv_error[0] = 0;
    mon.rows_seen = 0;
    mon.ncards = 0;
    mon.every[0] = mon.every[1] = 1;
    mon.read_ms[0] = mon.read_ms[1] = 0;
    mon.d.s = AllocVec(MON_MAX_SERIES * sizeof(*mon.d.s), MEMF_ANY | MEMF_CLEAR);
    mon.d.ev = AllocVec(MON_MAX_EVENTS * sizeof(*mon.d.ev), MEMF_ANY | MEMF_CLEAR);
    mon.d.t = AllocVec(ROWS * sizeof(double), MEMF_ANY | MEMF_CLEAR);
    mon.d.kept = AllocVec(ROWS * sizeof(*mon.d.kept), MEMF_ANY | MEMF_CLEAR);
    E.row.us = AllocVec(ROW_SAMPLES * sizeof(float), MEMF_ANY);
    E.row.cap = ROW_SAMPLES;
    mon.d.rows = ROWS;
    if (!mon.d.s || !mon.d.ev || !mon.d.t || !mon.d.kept || !E.row.us)
    {
        free_history();
        ReleaseSemaphore(&mon.sem);
        snprintf(err, len, "not enough memory for the history");
        return not_started(cfg);
    }
    ReleaseSemaphore(&mon.sem);
    E.client = client;
    E.client_sig = sig;
    E.woke_prev = -1;
    DateStamp(&ds);
    E.t0 = mon_now();
    mon.wall.days = ds.ds_Days;
    mon.wall.ms = ds.ds_Minute * 60000L + ds.ds_Tick * 20L;
    if (!CreateNewProcTags(NP_Entry, (IPTR)session_process, NP_Name, (IPTR)"GPUInfo monitoring", NP_Priority, 1,
                           NP_StackSize, 131072, NP_Input, 0, NP_Output, 0, NP_CloseInput, FALSE, NP_CloseOutput, FALSE,
                           TAG_DONE))
    {
        snprintf(err, len, "the monitoring process could not be started");
        return not_started(cfg);
    }
    return 1;
}

static void command(void)
{
    if (mon.state != MON_ST_IDLE && E.task && E.cmd_sig)
        Signal(E.task, E.cmd_sig);
}

void mon_session_pause(int on)
{
    if (on && mon.state == MON_ST_RUNNING)
        mon.state = MON_ST_PAUSED;
    else if (!on && mon.state == MON_ST_PAUSED)
        mon.state = MON_ST_RUNNING;
    command();
}

void mon_session_reset(void)
{
    E.reset = 1;
    command();
}

void mon_session_mark(const char *text)
{
    if (mon.state != MON_ST_RUNNING && mon.state != MON_ST_PAUSED)
        return;
    ObtainSemaphore(&E.marksem);
    E.marks++;
    if (text)
        snprintf(E.mark_text, sizeof(E.mark_text), "%s", text);
    ReleaseSemaphore(&E.marksem);
    command();
}

void mon_session_interval(long ms)
{
    if (mon.state == MON_ST_IDLE || !mon_interval_valid(ms) || ms == mon.cfg.interval_ms)
        return;
    E.new_interval = ms;
    command();
}

void mon_session_ask_stop(void)
{
    if (mon.state == MON_ST_IDLE)
        return;
    E.stop = 1;
    command();
}

void mon_session_wait(void)
{
    while (mon.state != MON_ST_IDLE)
    {
        command();
        Delay(2);
    }
}

void mon_session_free(void)
{
    if (mon.state != MON_ST_IDLE)
    {
        mon_session_ask_stop();
        mon_session_wait();
    }
    free_history();
    abandon_readers();
    mon_clock_exit();
}

char *mon_session_summary(size_t *len)
{
    struct mon_session_info i;
    static char notes[400];
    char *t;
    int k;
    size_t n = 0;
    static const char *const names[MON_KINDS] = { "Cards read", "Sensors read" };
    memset(&i, 0, sizeof(i));
    init_once();
    if (!mon.d.s)
        return NULL;
    ObtainSemaphoreShared(&mon.sem);
    notes[0] = 0;
    for (k = 0; k < MON_KINDS && !mon.cfg.delay_only; k++)
        if (E.got[k])
            n += (size_t)snprintf(notes + n, sizeof(notes) - n, "%-18s every %ld ms, the last reading took %.2f ms\n",
                                  names[k], mon.cfg.interval_ms * mon.every[k], mon.read_ms[k]);
        else
            n += (size_t)snprintf(notes + n, sizeof(notes) - n, "%-18s never, there was no answer\n", names[k]);
    i.wall = mon.wall;
    i.interval_ms = mon.cfg.interval_ms;
    i.period_ms = mon.cfg.period_ms;
    i.card = mon.cfg.card;
    i.clock = mon_clk.text;
    i.csv = mon.cfg.csv;
    i.csv_dropped = mon.csv_dropped;
    i.csv_error = mon.csv_error;
    i.version = GI_VERSION;
    i.target = GI_TARGET;
    i.notes = notes;
    i.priority = MON_DELAY_PRI;
    t = mon.d.s ? mon_summary(&mon.d, &i, len) : NULL;
    ReleaseSemaphore(&mon.sem);
    return t;
}

/*** Files made afterwards **************************************************/

int mon_unused_name(const char *path, char *buf, size_t len, char *err, size_t errlen)
{
    int n, is;
    for (n = 1; n < 1000; n++)
    {
        if (!mon_name_numbered(path, n, buf, len))
        {
            snprintf(err, errlen, strlen(path) + 5 >= len ? "the path is too long" : "a file name is missing");
            return 0;
        }
        if ((is = gi_exists(buf, err, errlen)) < 0)
            return 0;
        if (!is)
            return 1;
    }
    snprintf(err, errlen, "%.200s and its numbers up to 999 are in use", path);
    buf[0] = 0;
    return 0;
}

void *mon_claim_name(const char *path, char *buf, size_t len, char *err, size_t errlen)
{
    int n, is, taken;
    void *claim;
    for (n = 1; n < 1000; n++)
    {
        if (!mon_name_numbered(path, n, buf, len))
        {
            snprintf(err, errlen, strlen(path) + 5 >= len ? "the path is too long" : "a file name is missing");
            return NULL;
        }
        /* first the name, then the look at the volume: the other way round
           somebody could take it in between */
        if (!(claim = gi_recording_begin(buf, &taken, err, errlen)))
        {
            if (taken)
                continue;
            return NULL;
        }
        if (!(is = gi_exists(buf, err, errlen)))
            return claim;
        gi_recording_end(claim);
        if (is < 0)
            return NULL;
    }
    snprintf(err, errlen, "%.200s and its numbers up to 999 are in use", path);
    buf[0] = 0;
    return NULL;
}

int mon_new_drawer(const char *path, char *buf, size_t len, char *err, size_t errlen)
{
    char msg[96];
    int n;
    for (n = 1; n < 1000; n++)
    {
        BPTR l;
        LONG code;
        if (!mon_name_numbered(path, n, buf, len))
        {
            snprintf(err, errlen, strlen(path) + 5 >= len ? "the path is too long" : "a drawer name is missing");
            return 0;
        }
        /* fails when the name exists, so nobody else can have made it */
        if ((l = CreateDir((CONST_STRPTR)buf)))
        {
            UnLock(l);
            return 1;
        }
        code = IoErr();
        if (code != ERROR_OBJECT_EXISTS && gi_exists(buf, err, errlen) <= 0)
        {
            if (!code || !Fault(code, NULL, (STRPTR)msg, sizeof(msg)))
                snprintf(msg, sizeof(msg), "error %ld", (long)code);
            snprintf(err, errlen, "cannot make the drawer %.200s: %.90s", buf, msg);
            return 0;
        }
    }
    snprintf(err, errlen, "%.200s and its numbers up to 999 are in use", path);
    buf[0] = 0;
    return 0;
}

/* A copy of the history that stands still: only the rows in use, oldest
   first, in one block. NULL: no memory */
static APTR copy_history(struct mon_data *v)
{
    unsigned long n, first, part;
    size_t size;
    UBYTE *block, *p;
    int i;
    ObtainSemaphoreShared(&mon.sem);
    n = mon.d.used;
    first = (mon.d.head + mon.d.rows - n) % (mon.d.rows ? mon.d.rows : 1);
    part = mon.d.rows - first < n ? mon.d.rows - first : n;
    size = mon.d.nseries * sizeof(*mon.d.s) + MON_MAX_EVENTS * sizeof(*mon.d.ev) +
           n * (sizeof(double) + sizeof(*mon.d.kept) + mon.d.nseries * (sizeof(double) + 1)) + 64;
    if ((block = p = AllocVec(size, MEMF_ANY)))
    {
#define COPY(to, from, item) \
        (to) = (APTR)p; \
        CopyMem((from) + first, p, part * (item)); \
        CopyMem((from), p + part * (item), (n - part) * (item)); \
        p += n * (item)
        *v = mon.d;
        v->s = (APTR)p;
        CopyMem(mon.d.s, p, mon.d.nseries * sizeof(*mon.d.s));
        p += mon.d.nseries * sizeof(*mon.d.s);
        v->ev = (APTR)p;
        CopyMem(mon.d.ev, p, MON_MAX_EVENTS * sizeof(*mon.d.ev));
        p += MON_MAX_EVENTS * sizeof(*mon.d.ev);
        COPY(v->t, mon.d.t, sizeof(double));
        for (i = 0; i < v->nseries; i++)
            if (mon.d.s[i].hist)
            {
                COPY(v->s[i].hist, mon.d.s[i].hist, sizeof(double));
            }
        COPY(v->kept, mon.d.kept, sizeof(*mon.d.kept));
        for (i = 0; i < v->nseries; i++)
            if (mon.d.s[i].state)
            {
                COPY(v->s[i].state, mon.d.s[i].state, 1);
            }
#undef COPY
        v->rows = n ? n : 1;
        v->used = n;
        v->head = 0;
    }
    ReleaseSemaphore(&mon.sem);
    return block;
}

struct export
{
    struct gi_out out;
    char *err;
    size_t errlen, used;
    char piece[32768];
};

static int export_flush(struct export *x)
{
    size_t n = x->used;
    x->used = 0;
    return gi_out_write(&x->out, x->piece, n, x->err, x->errlen);
}

static int export_put(void *user, const char *text, size_t len)
{
    struct export *x = user;
    if (x->used + len > sizeof(x->piece) && !export_flush(x))
        return 0;
    memcpy(x->piece + x->used, text, len);      /* a line is shorter than a piece */
    x->used += len;
    return 1;
}

int mon_session_export(const char *path, char *err, size_t len)
{
    static struct mon_data view;
    static char b[24000];
    struct export *x;
    APTR block = NULL;
    int ok = 0;
    if (!mon.d.s)
    {
        snprintf(err, len, "there is no history yet");
        return 0;
    }
    if (!(x = AllocVec(sizeof(*x), MEMF_ANY)) || !(block = copy_history(&view)))
        snprintf(err, len, "not enough memory for a copy of the history");
    else
    {
        x->err = err;
        x->errlen = len;
        x->used = 0;
        if (gi_out_begin(&x->out, path, err, len))
        {
            snprintf(err, len, "a line of the history is too long");
            ok = mon_csv_history(&view, &mon.wall, mon.cfg.card, export_put, x, b, sizeof(b)) && export_flush(x);
            if ((ok = gi_out_end(&x->out, ok, err, len)))
                err[0] = 0;
        }
    }
    if (block)
        FreeVec(block);
    if (x)
        FreeVec(x);
    return ok;
}

int mon_save_set(const char *drawer, const gj *report, int with_csv, char *err, size_t len)
{
    char path[400];
    char *text;
    size_t n = 0;
    BPTR l;
    int ok = 1, is = gi_exists(drawer, err, len);
    if (is < 0)
        return 0;
    if (!is)
    {
        if (!(l = CreateDir((CONST_STRPTR)drawer)))
        {
            snprintf(err, len, "cannot make the drawer %s", drawer);
            return 0;
        }
        UnLock(l);
    }
    /* what is said when a text could not be made */
    snprintf(err, len, "out of memory");
#define IN(name) (snprintf(path, sizeof(path), "%s", drawer), AddPart((STRPTR)path, (CONST_STRPTR)(name), sizeof(path)), path)
    if (report)
    {
        text = gj_to_string(report, 2, &n);
        ok = text && gi_save_file(IN("report.json"), text, n, err, len);
        free(text);
        if (ok)
        {
            text = gi_text_report(report, &n);
            ok = text && gi_save_file(IN("report.txt"), text, n, err, len);
            free(text);
        }
    }
    if (ok && with_csv)
        ok = mon_session_export(IN("monitor.csv"), err, len);
    if (ok && mon.d.s)
    {
        text = mon_session_summary(&n);
        ok = text && gi_save_file(IN("summary.txt"), text, n, err, len);
        free(text);
    }
#undef IN
    return ok;
}

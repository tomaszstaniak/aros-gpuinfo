/*
 * GPUInfo: live monitoring: statistics, history, graph columns, CSV and
 * the session summary. Nothing here is specific to AROS; the host tests
 * run all of it.
 */
#include "monitor.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const int mon_threshold_ms[MON_THRESHOLDS] = { 10, 20, 50, 100, 250, 500 };
const long mon_intervals[] = { 250, 500, 1000, 2000, 5000, 0 };

int mon_interval_valid(long ms)
{
    int i;
    for (i = 0; mon_intervals[i]; i++)
        if (mon_intervals[i] == ms)
            return 1;
    return 0;
}

const char *mon_status_name(int st)
{
    static const char *const n[] = { "waiting", "ok", "stale", "lost", "unavailable" };
    return st >= 0 && st <= MON_UNAVAILABLE ? n[st] : "?";
}

const char *mon_event_name(int t)
{
    static const char *const n[] = { "delay", "mark", "start", "pause", "resume", "reset", "stop", "lost", "back",
                                     "stale", "new", "clock", "file", "interval" };
    return t >= 0 && t <= MON_EV_INTERVAL ? n[t] : "?";
}

static void copy(char *d, size_t len, const char *s)
{
    snprintf(d, len, "%s", s ? s : "");
}

/*** Distribution ***********************************************************/

void mon_dist_reset(struct mon_dist *d)
{
    memset(d, 0, sizeof(*d));
}

static int dist_slot(double us)
{
    int e, k;
    double m;
    if (us < 1.0)
        return 0;
    m = frexp(us, &e);              /* us = m * 2^e, 0.5 <= m < 1 */
    k = (e - 1) * MON_HIST_SUB + (int)((m - 0.5) * 2 * MON_HIST_SUB);
    return k < MON_HIST_OCT * MON_HIST_SUB ? k : MON_HIST_OCT * MON_HIST_SUB - 1;
}

void mon_dist_add(struct mon_dist *d, double us)
{
    if (us < 0)
        us = 0;
    d->n[dist_slot(us)]++;
    d->count++;
    d->sum += us;
    if (us > d->max)
        d->max = us;
}

double mon_dist_percentile(const struct mon_dist *d, double pct)
{
    unsigned long want, seen = 0;
    int i;
    if (!d->count)
        return -1;
    want = (unsigned long)ceil(d->count * pct / 100.0);
    if (want < 1)
        want = 1;
    for (i = 0; i < MON_HIST_OCT * MON_HIST_SUB; i++)
    {
        seen += d->n[i];
        if (seen >= want)
        {
            /* upper edge of the step, never above the largest sample */
            double hi = ldexp(1.0 + (double)(i % MON_HIST_SUB + 1) / MON_HIST_SUB, i / MON_HIST_SUB);
            return hi < d->max ? hi : d->max;
        }
    }
    return d->max;
}

/*** Series *****************************************************************/

static void series_reset(struct mon_series *s)
{
    s->min = s->max = s->sum = 0;
    s->count = 0;
}

void mon_reset_stats(struct mon_data *d)
{
    int i;
    for (i = 0; i < d->nseries; i++)
        series_reset(&d->s[i]);
    memset(&d->delay, 0, sizeof(d->delay));
    memset(&d->tasks, 0, sizeof(d->tasks));
    d->stats_since_ms = d->now_ms;
}

int mon_find(const struct mon_data *d, const char *key)
{
    int i;
    for (i = 0; i < d->nseries; i++)
        if (!strcmp(d->s[i].key, key))
            return i;
    return -1;
}

int mon_series(struct mon_data *d, const char *key, const char *card, const char *label, const char *source, int src,
               int role, int unit)
{
    int i = mon_find(d, key);
    struct mon_series *s;
    if (i >= 0)
        return i;
    if (d->nseries >= MON_MAX_SERIES)
        return -1;
    s = &d->s[d->nseries];
    memset(s, 0, sizeof(*s));
    copy(s->key, sizeof(s->key), key);
    copy(s->card, sizeof(s->card), card);
    copy(s->label, sizeof(s->label), label);
    copy(s->source, sizeof(s->source), source);
    s->src = src;
    s->role = role;
    s->unit = unit;
    s->status = MON_WAITING;
    s->last_ok_ms = -1;
    s->limit = -1;
    return d->nseries++;
}

void mon_value(struct mon_series *s, double v, double t)
{
    s->cur = v;
    s->status = MON_OK;
    s->reason[0] = 0;
    s->last_ok_ms = t;
    s->fresh = 1;
    if (!s->count || v < s->min)
        s->min = v;
    if (!s->count || v > s->max)
        s->max = v;
    s->sum += v;
    s->count++;
}

void mon_no_value(struct mon_series *s, int status, const char *reason)
{
    s->status = status;
    copy(s->reason, sizeof(s->reason), reason);
}

static void row_put(struct mon_data *d, double t, int gap)
{
    int i;
    if (!d->rows)
        return;
    d->now_ms = t;
    d->t[d->head] = t;
    for (i = 0; i < d->nseries; i++)
    {
        struct mon_series *s = &d->s[i];
        /* a slower source's last reading stands until its next one is due */
        int show = !gap && s->status == MON_OK && s->last_ok_ms >= 0 && (s->fresh || t - s->last_ok_ms <= s->hold_ms);
        if (s->hist)
            s->hist[d->head] = show ? s->cur : NAN;
        if (s->state)
            s->state[d->head] = (unsigned char)(s->status | (s->fresh && !gap ? MON_ROW_FRESH : 0));
    }
    if (d->kept)
    {
        d->row.gap = (unsigned char)gap;
        d->kept[d->head] = d->row;
    }
    memset(&d->row, 0, sizeof(d->row));
    d->head = (d->head + 1) % d->rows;
    if (d->used < d->rows)
        d->used++;
    d->total_rows++;
}

void mon_row(struct mon_data *d, double t)
{
    int i;
    row_put(d, t, 0);
    for (i = 0; i < d->nseries; i++)
        d->s[i].fresh = 0;
}

void mon_row_gap(struct mon_data *d, double t)
{
    row_put(d, t, 1);
}

void mon_event_add(struct mon_data *d, double t, int type, double value, double part, const char *text)
{
    struct mon_event *e = &d->ev[d->ev_total % MON_MAX_EVENTS];
    e->t_ms = t;
    e->type = type;
    e->value = value;
    e->part = part;
    copy(e->text, sizeof(e->text), text);
    d->ev_total++;
}

unsigned long mon_event_count(const struct mon_data *d)
{
    return d->ev_total < MON_MAX_EVENTS ? d->ev_total : MON_MAX_EVENTS;
}

const struct mon_event *mon_event_at(const struct mon_data *d, unsigned long i)
{
    unsigned long n = mon_event_count(d);
    return i < n ? &d->ev[(d->ev_total - n + i) % MON_MAX_EVENTS] : NULL;
}

/*** Wake-up delays *********************************************************/

void mon_delay_row_reset(struct mon_delay_row *r)
{
    float *us = r->us;
    unsigned long cap = r->cap;
    memset(r, 0, sizeof(*r));
    r->us = us;
    r->cap = cap;
}

static void top_delay(struct mon_delay_stats *s, double t_ms, double ms, double part, const char *task)
{
    int i = s->ntop;
    if (ms < mon_threshold_ms[0] || (i == MON_TOP_DELAYS && ms <= s->top[i - 1].value))
        return;
    if (i == MON_TOP_DELAYS)
        i--;
    else
        s->ntop++;
    while (i > 0 && s->top[i - 1].value < ms)
    {
        s->top[i] = s->top[i - 1];
        i--;
    }
    memset(&s->top[i], 0, sizeof(s->top[i]));
    s->top[i].t_ms = t_ms;
    s->top[i].type = MON_EV_DELAY;
    s->top[i].value = ms;
    s->top[i].part = part;
    copy(s->top[i].text, sizeof(s->top[i].text), task ? task : "");
}

static void task_seen(struct mon_tasks *k, const char *name, int busy)
{
    int i;
    char n[MON_TASK_NAME];
    k->total++;
    if (!busy)
    {
        k->idle++;
        return;
    }
    copy(n, sizeof(n), name);
    for (i = 0; i < k->nt; i++)
        if (!strcmp(k->t[i].name, n))
        {
            k->t[i].n++;
            return;
        }
    if (k->nt == MON_MAX_TASKS)
    {
        k->other++;
        return;
    }
    copy(k->t[i].name, sizeof(k->t[i].name), n);
    k->t[i].n = 1;
    k->nt++;
}

int mon_task_rank(const struct mon_data *d, int rank)
{
    const struct mon_tasks *k = &d->tasks;
    int i, j;
    for (i = 0; i < k->nt; i++)
    {
        int before = 0;
        for (j = 0; j < k->nt; j++)
            before += k->t[j].n > k->t[i].n || (k->t[j].n == k->t[i].n && j < i);
        if (before == rank)
            return i;
    }
    return -1;
}

void mon_delay_add(struct mon_data *d, struct mon_delay_row *r, const struct mon_wake *w)
{
    double late = w->woke - w->due, part = w->timer - w->due;
    int i;
    if (late < 0)
        late = 0;
    if (part < 0)
        part = 0;
    if (part > late)
        part = late;
    mon_dist_add(&d->delay.dist, late);
    if (part > d->delay.timer_max)
        d->delay.timer_max = part;
    d->delay.missed += w->missed;
    r->missed += w->missed;
    for (i = 0; i < MON_THRESHOLDS; i++)
        if (late > mon_threshold_ms[i] * 1000.0)
        {
            d->delay.over[i]++;
            r->over[i]++;
        }
    if (w->task)
        task_seen(&d->tasks, w->task, w->busy);
    top_delay(&d->delay, w->due / 1000, late / 1000, part / 1000, w->task && w->busy ? w->task : "");
    if (r->us && r->n < r->cap)
        r->us[r->n] = (float)late;
    r->n++;
    r->sum += late;
    if (late > r->max)
        r->max = late;
    if (part > r->timer_max)
        r->timer_max = part;
    /* The processor's time since the last wake-up: whoever kept this task
       from running after the timer's answer was running itself; before the
       answer the state found at that moment stands for the time */
    if (w->prev >= 0 && w->woke > w->prev)
    {
        double before = w->timer - w->prev, after = w->woke - w->timer;
        r->span_us += w->woke - w->prev;
        if (before > 0 && w->busy)
            r->busy_us += before;
        if (after > 0)
            r->busy_us += after;
    }
}

static int cmp_float(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

double mon_delay_row_percentile(struct mon_delay_row *r, double pct)
{
    unsigned long n = r->n < r->cap ? r->n : r->cap, k;
    if (!r->us || !n)
        return -1;
    qsort(r->us, n, sizeof(float), cmp_float);
    k = (unsigned long)ceil(n * pct / 100.0);
    return r->us[k ? k - 1 : 0];
}

static unsigned short most(unsigned long n)
{
    return n > 65535 ? 65535 : (unsigned short)n;
}

void mon_delay_keep(struct mon_delay_row *r, struct mon_delay_kept *k)
{
    int i;
    memset(k, 0, sizeof(*k));
    if (!r->n)
        return;
    k->n = most(r->n);
    k->missed = most(r->missed);
    for (i = 0; i < MON_THRESHOLDS; i++)
        k->over[i] = most(r->over[i]);
    k->avg = (float)(r->sum / r->n);
    k->p95 = (float)mon_delay_row_percentile(r, 95);
    k->p99 = (float)mon_delay_row_percentile(r, 99);
    k->max = (float)r->max;
    k->timer_max = (float)r->timer_max;
}

/*** History ****************************************************************/

double mon_row_time(const struct mon_data *d, long i)
{
    return d->t[(d->head + d->rows - d->used + (unsigned long)i) % d->rows];
}

double mon_row_value(const struct mon_data *d, int series, long i)
{
    const struct mon_series *s = &d->s[series];
    return s->hist ? s->hist[(d->head + d->rows - d->used + (unsigned long)i) % d->rows] : NAN;
}

/* First row at or after t */
static long lower_row(const struct mon_data *d, double t)
{
    long lo = 0, hi = (long)d->used;
    while (lo < hi)
    {
        long m = lo + (hi - lo) / 2;
        if (mon_row_time(d, m) < t)
            lo = m + 1;
        else
            hi = m;
    }
    return lo;
}

long mon_row_at(const struct mon_data *d, double t)
{
    long i;
    if (!d->used)
        return -1;
    i = lower_row(d, t);
    if (i >= (long)d->used)
        return (long)d->used - 1;
    if (i > 0 && t - mon_row_time(d, i - 1) < mon_row_time(d, i) - t)
        i--;
    return i;
}

int mon_columns(const struct mon_data *d, int series, double t0, double t1, int width, float *lo, float *hi,
                unsigned char *have)
{
    long i;
    int x, filled = 0, lastx = -1;
    memset(have, 0, (size_t)width);
    if (width < 1 || t1 <= t0 || !d->used)
        return 0;
    i = lower_row(d, t0);
    if (i > 0)
        i--;                        /* the reading that still stands at the left edge */
    for (; i < (long)d->used; i++)
    {
        double t = mon_row_time(d, i);
        float v = (float)mon_row_value(d, series, i);
        if (t >= t1)
            break;
        x = t < t0 ? -1 : (int)((t - t0) / (t1 - t0) * width);
        if (x >= width)
            x = width - 1;
        /* between two rows the earlier value stands */
        if (lastx >= -1 && i > 0)
        {
            float p = (float)mon_row_value(d, series, i - 1);
            int k;
            if (!isnan(p) && !isnan(v))
                for (k = lastx + 1; k < x; k++)
                    if (k >= 0 && !have[k])
                    {
                        lo[k] = hi[k] = p;
                        have[k] = 2;
                    }
        }
        if (x >= 0 && !isnan(v))
        {
            if (have[x] != 1)
            {
                lo[x] = hi[x] = v;
                have[x] = 1;
            }
            else
            {
                if (v < lo[x])
                    lo[x] = v;
                if (v > hi[x])
                    hi[x] = v;
            }
        }
        lastx = x;
    }
    for (x = 0; x < width; x++)
        filled += have[x] != 0;
    return filled;
}

void mon_scale(int unit, double lo, double hi, double *from, double *to)
{
    double span, m, p;
    if (unit == MON_U_PERCENT)
    {
        *from = 0;
        *to = hi > 100 ? hi : 100;
        return;
    }
    if (unit == MON_U_PCIE_GEN)
    {
        *from = 0;
        *to = hi > 5 ? 7 : 5;
        return;
    }
    if (unit == MON_U_LANES)
    {
        *from = 0;
        *to = hi > 16 ? 32 : 16;
        return;
    }
    /* times, rates and counts start at zero; temperatures, voltages and
       memory show their own range, or a change would be a flat line */
    if (unit == MON_U_MS || unit == MON_U_PER_S || unit == MON_U_RPM || lo < 0)
        lo = lo < 0 ? lo : 0;
    span = hi - lo;
    m = fabs(hi) * 0.02;
    if (span < m)
    {
        double mid = (hi + lo) / 2;
        span = m;
        if (lo != 0)
            lo = mid - span / 2;
        hi = lo + span;
    }
    if (span <= 0)
        span = 1;
    p = pow(10, floor(log10(span)));
    p = span / p > 5 ? p : span / p > 2 ? p / 2 : p / 5;
    *from = floor(lo / p + 1e-9) * p;
    *to = ceil(hi / p - 1e-9) * p;
    if (*to <= *from)
        *to = *from + p;
}

/*** Names ******************************************************************/

/* A driver's figure for how busy the GPU as a whole is; not that of its
   memory controller, video or copy engines */
static int is_gpu_load(const char *hw, const char *entry)
{
    static const char *const part[] = { "Mem", "Video", "Copy", "Enc", "Dec", "Bus", NULL };
    int i;
    if (!entry || (!strstr(entry, "Load") && !strstr(entry, "Busy")))
        return 0;
    for (i = 0; part[i]; i++)
        if (strstr(entry, part[i]))
            return 0;
    return strstr(entry, "GPU") || (hw && strstr(hw, "GPU"));
}

int mon_role_of(const char *hw, const char *entry, int unit)
{
    switch (unit)
    {
    case MON_U_CELSIUS: case MON_U_CELSIUS + MON_U_MILLI: return MON_R_TEMP;
    case MON_U_WATTS: case MON_U_WATTS + MON_U_MILLI: return MON_R_POWER;
    case MON_U_VOLTS: case MON_U_VOLTS + MON_U_MILLI: return MON_R_VOLT;
    case MON_U_RPM: return MON_R_FAN_RPM;
    case MON_U_PERCENT:
        if (entry && (strstr(entry, "Duty") || strstr(entry, "Fan")))
            return MON_R_FAN_DUTY;
        if (hw && strstr(hw, "Fan"))
            return MON_R_FAN_DUTY;
        if (is_gpu_load(hw, entry))
            return MON_R_GPULOAD;
        return MON_R_NONE;
    default: return MON_R_NONE;
    }
}

void mon_label_of(int role, const char *hw, const char *entry, char *buf, size_t len)
{
    const char *n = NULL;
    if (!entry)
        entry = "?";
    if (!hw)
        hw = "";
    switch (role)
    {
    case MON_R_TEMP:
        if (!strcmp(entry, "Temperature") || !strcmp(entry, "Current"))
            n = strstr(hw, "GPU") ? "GPU temperature" : NULL;
        break;
    case MON_R_FAN_RPM: if (!strcmp(entry, "Speed")) n = "Fan speed"; break;
    case MON_R_FAN_DUTY: if (!strcmp(entry, "Duty")) n = "Fan duty"; break;
    default: break;
    }
    if (n)
        snprintf(buf, len, "%s", n);
    else if (*hw && (!strcmp(entry, "Temperature") || !strcmp(entry, "Current") || !strcmp(entry, "Speed") ||
                     !strcmp(entry, "Duty")))
        snprintf(buf, len, "%s: %s", hw, entry);
    else
        snprintf(buf, len, "%s", entry);
}

int mon_counter_kind(const char *entry)
{
    static const char *const fixed[] = { "Counter set", "Driver started", "Live contexts", "Live resources", NULL };
    int i;
    for (i = 0; fixed[i]; i++)
        if (entry && !strcmp(entry, fixed[i]))
            return 0;
    return 1;
}

static double display(int unit, double v)
{
    return unit >= MON_U_CELSIUS + MON_U_MILLI && unit <= MON_U_WATTS + MON_U_MILLI ? v / 1000 : v;
}

const char *mon_unit_text(int unit)
{
    switch (unit)
    {
    case MON_U_PERCENT: return "%";
    case MON_U_RPM: return "rpm";
    case MON_U_CELSIUS: case MON_U_CELSIUS + MON_U_MILLI: return "C";
    case MON_U_VOLTS: case MON_U_VOLTS + MON_U_MILLI: return "V";
    case MON_U_AMPS: case MON_U_AMPS + MON_U_MILLI: return "A";
    case MON_U_WATTS: case MON_U_WATTS + MON_U_MILLI: return "W";
    case MON_U_BYTES: return "bytes";
    case MON_U_MS: return "ms";
    case MON_U_PER_S: return "per s";
    case MON_U_HZ: return "Hz";
    case MON_U_PCIE_GEN: return "";         /* the label says it */
    case MON_U_LANES: return "lanes";
    default: return "";
    }
}

void mon_format(char *buf, size_t len, int unit, double v)
{
    double x = display(unit, v);
    switch (unit)
    {
    case MON_U_PERCENT: snprintf(buf, len, "%.0f %%", x); break;
    case MON_U_RPM: snprintf(buf, len, "%.0f rpm", x); break;
    case MON_U_CELSIUS: case MON_U_CELSIUS + MON_U_MILLI: snprintf(buf, len, "%.1f C", x); break;
    case MON_U_VOLTS: case MON_U_VOLTS + MON_U_MILLI: snprintf(buf, len, "%.3f V", x); break;
    case MON_U_AMPS: case MON_U_AMPS + MON_U_MILLI: snprintf(buf, len, "%.2f A", x); break;
    case MON_U_WATTS: case MON_U_WATTS + MON_U_MILLI: snprintf(buf, len, "%.1f W", x); break;
    case MON_U_BYTES:
        if (x >= 1024.0 * 1024 * 1024)
            snprintf(buf, len, "%.2f GiB", x / (1024.0 * 1024 * 1024));
        else if (x >= 1024.0 * 1024)
            snprintf(buf, len, "%.1f MiB", x / (1024.0 * 1024));
        else
            snprintf(buf, len, "%.0f KiB", x / 1024);
        break;
    case MON_U_MS: snprintf(buf, len, x < 10 ? "%.2f ms" : x < 100 ? "%.1f ms" : "%.0f ms", x); break;
    case MON_U_PER_S: snprintf(buf, len, x < 10 && x != floor(x) ? "%.1f /s" : "%.0f /s", x); break;
    case MON_U_HZ: snprintf(buf, len, x >= 1e6 ? "%.0f MHz" : "%.2f Hz", x >= 1e6 ? x / 1e6 : x); break;
    case MON_U_PCIE_GEN: snprintf(buf, len, x == floor(x) ? "Gen%.0f" : "Gen%.1f", x); break;
    case MON_U_LANES: snprintf(buf, len, x == floor(x) ? "x%.0f" : "x%.1f", x); break;
    default: snprintf(buf, len, x == floor(x) ? "%.0f" : "%.1f", x); break;
    }
}

void mon_format_span(char *buf, size_t len, double ms)
{
    long s = (long)(ms / 1000);
    if (s < 0)
        s = 0;
    if (s >= 3600)
        snprintf(buf, len, "%ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
    else
        snprintf(buf, len, "%ld:%02ld", s / 60, s % 60);
}

/* A source may use 2 % of the time at most: a reading of 40 ms every 2 s */
int mon_read_every(long interval, double read_ms)
{
    /* at most a twentieth of the time goes into reading, but nothing is
       read less than about twice a minute */
    int n = (int)ceil(read_ms * 20 / interval), most = (int)(30000 / interval);
    return n < 1 ? 1 : n > most ? most : n;
}

/*** CSV ********************************************************************/

struct out
{
    char *p;
    size_t len, n;
    int full;
};

static void put(struct out *o, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void put(struct out *o, const char *fmt, ...)
{
    va_list ap;
    int k;
    if (o->full)
        return;
    va_start(ap, fmt);
    k = vsnprintf(o->p + o->n, o->len - o->n, fmt, ap);
    va_end(ap);
    if (k < 0 || (size_t)k >= o->len - o->n)
        o->full = 1;
    else
        o->n += (size_t)k;
}

/* A text field, always quoted; control characters become spaces */
static void put_text(struct out *o, const char *s)
{
    put(o, "\"");
    for (; s && *s; s++)
    {
        if (*s == '"')
            put(o, "\"\"");
        else
            put(o, "%c", (unsigned char)*s < 0x20 ? ' ' : *s);
    }
    put(o, "\"");
}

/* Finished text, or 0 and an untouched first byte when it did not fit */
static int done(struct out *o)
{
    if (o->full)
    {
        o->p[0] = 0;
        return 0;
    }
    return (int)o->n;
}

void mon_clock_text(const struct mon_wallclock *w, double t, char *buf, size_t len)
{
    /* civil date from days since 1978-01-01 */
    double total = w->ms + floor(t);
    long add = (long)floor(total / 86400000.0);
    long ms = (long)(total - add * 86400000.0);
    long z = w->days + add + 2922 + 719468;     /* 1978-01-01 is day 2922 after 1970-01-01 */
    long era, doe, yoe, doy, mp, d, m, y;
    era = z / 146097;
    doe = z - era * 146097;
    yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    y = yoe + era * 400;
    doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2)
        y++;
    snprintf(buf, len, "%04ld-%02ld-%02ld %02ld:%02ld:%02ld.%03ld", y, m, d, ms / 3600000, ms / 60000 % 60,
             ms / 1000 % 60, ms % 1000);
}

static int in_view(const struct mon_series *s, const char *card)
{
    /* the system, the card chosen, and what no card was declared for */
    return !card || !*card || !*s->card || *s->card == '?' || !strcmp(s->card, card);
}

int mon_csv_header(struct mon_csv *c, const struct mon_data *d, const char *card, char *buf, size_t len)
{
    struct out o = { buf, len, 0, 0 };
    int i;
    c->ncol = 0;
    put(&o, "record,time,elapsed_ms,card,delay_samples,delay_avg_ms,delay_p95_ms,delay_p99_ms,delay_max_ms,"
        "delay_timer_part_max_ms");
    for (i = 0; i < MON_THRESHOLDS; i++)
        put(&o, ",delays_over_%d_ms", mon_threshold_ms[i]);
    put(&o, ",missed_periods");
    for (i = 0; i < d->nseries; i++)
    {
        const struct mon_series *s = &d->s[i];
        char name[160];
        const char *u = mon_unit_text(s->unit);
        if (s->src == MON_SRC_DELAY || s->status == MON_UNAVAILABLE || !in_view(s, card))
            continue;
        c->col[c->ncol++] = i;
        snprintf(name, sizeof(name), "%s%s%s%s%s%s", *s->card == '?' ? "unassigned" : s->card, *s->card ? " " : "",
                 s->label, *u ? " [" : "", u, *u ? "]" : "");
        put(&o, ",");
        put_text(&o, name);
    }
    put(&o, ",other,not_ok,event,event_value_ms,event_timer_part_ms,note\r\n");
    return done(&o);
}

static int has_column(const struct mon_csv *c, int series)
{
    int i;
    for (i = 0; i < c->ncol; i++)
        if (c->col[i] == series)
            return 1;
    return 0;
}

static void csv_begin(struct out *o, const char *record, const struct mon_wallclock *w, const char *card, double t)
{
    char when[40];
    mon_clock_text(w, t, when, sizeof(when));
    put(o, "%s,%s,%.1f,%s", record, when, t, card && *card ? card : "all");
}

static void put_value(struct out *o, int unit, double v)
{
    double x = display(unit, v);
    if (x == floor(x) && fabs(x) < 1e15)
        put(o, ",%.0f", x);
    else
        put(o, ",%.3f", x);
}

int mon_csv_row(const struct mon_csv *c, const struct mon_data *d, const struct mon_wallclock *w, const char *card,
                double t, const struct mon_delay_kept *r, char *buf, size_t len)
{
    struct out o = { buf, len, 0, 0 };
    char bad[600], other[1600];
    size_t bn = 0, on = 0;
    int i;
    csv_begin(&o, "sample", w, card, t);
    if (r && r->n)
    {
        put(&o, ",%d,%.3f,%.3f,%.3f,%.3f,%.3f", r->n, r->avg / 1000, r->p95 / 1000, r->p99 / 1000, r->max / 1000,
            r->timer_max / 1000);
        for (i = 0; i < MON_THRESHOLDS; i++)
            put(&o, ",%d", r->over[i]);
        put(&o, ",%d", r->missed);
    }
    else
    {
        put(&o, ",%s,,,,,", r ? "0" : "");
        for (i = 0; i < MON_THRESHOLDS + 1; i++)
            put(&o, ",");
    }
    bad[0] = 0;
    for (i = 0; i < c->ncol; i++)
    {
        const struct mon_series *s = &d->s[c->col[i]];
        if (s->fresh && s->status == MON_OK)
        {
            put_value(&o, s->unit, s->cur);
            continue;
        }
        put(&o, ",");
        if (s->status != MON_OK && bn < sizeof(bad) - 1)
        {
            int k = snprintf(bad + bn, sizeof(bad) - bn, "%s%s%s%s=%s", bn ? "; " : "", *s->card ? s->card : "",
                             *s->card ? " " : "", s->label, mon_status_name(s->status));
            bn += k > 0 ? (size_t)k : 0;
        }
    }
    /* series that appeared after the header was written */
    other[0] = 0;
    for (i = 0; i < d->nseries; i++)
    {
        const struct mon_series *s = &d->s[i];
        const char *u = mon_unit_text(s->unit);
        int k;
        if (!s->fresh || s->status != MON_OK || s->src == MON_SRC_DELAY || !in_view(s, card) || has_column(c, i) ||
            on >= sizeof(other) - 1)
            continue;
        k = snprintf(other + on, sizeof(other) - on, "%s%s%s%s%s%s%s=%.10g", on ? "; " : "",
                     *s->card == '?' ? "unassigned" : s->card, *s->card ? " " : "", s->label, *u ? " [" : "", u,
                     *u ? "]" : "", display(s->unit, s->cur));
        on += k > 0 ? (size_t)k : 0;
    }
    put(&o, ",");
    put_text(&o, other);
    put(&o, ",");
    put_text(&o, bad);
    put(&o, ",,,,\r\n");
    return done(&o);
}

int mon_csv_event(const struct mon_csv *c, const struct mon_data *d, const struct mon_wallclock *w, const char *card,
                  const struct mon_event *e, char *buf, size_t len)
{
    struct out o = { buf, len, 0, 0 };
    int i;
    (void)d;
    csv_begin(&o, "event", w, card, e->t_ms);
    for (i = 0; i < 6 + MON_THRESHOLDS + 1 + c->ncol + 2; i++)
        put(&o, ",");
    put(&o, ",%s,", mon_event_name(e->type));
    if (e->type == MON_EV_DELAY)
        put(&o, "%.3f,%.3f,", e->value, e->part);
    else
        put(&o, ",,");
    put_text(&o, e->text);
    put(&o, "\r\n");
    return done(&o);
}

/* Series i as it was in a row */
static void row_state(struct mon_data *d, int i, long row)
{
    struct mon_series *s = &d->s[i];
    unsigned char st = MON_ROW_ABSENT;
    if (s->state)
        st = s->state[(d->head + d->rows - d->used + (unsigned long)row) % d->rows];
    s->fresh = !(st & MON_ROW_ABSENT) && (st & MON_ROW_FRESH);
    s->status = st & MON_ROW_ABSENT ? MON_OK : st & 0x3f;
    s->cur = mon_row_value(d, i, row);
}

int mon_csv_history(struct mon_data *d, const struct mon_wallclock *w, const char *card, mon_put write, void *user,
                    char *buf, size_t len)
{
    struct mon_csv c;
    unsigned long e = 0, ne = mon_event_count(d);
    long i, n = (long)d->used;
    int k, j;
    /* a reading that is not available now may have been earlier */
    for (j = 0; j < d->nseries; j++)
        if (d->s[j].status == MON_UNAVAILABLE)
            for (i = 0; i < n; i++)
            {
                row_state(d, j, i);
                if (d->s[j].fresh && d->s[j].status == MON_OK)
                    break;
                d->s[j].status = MON_UNAVAILABLE;
            }
    if (!(k = mon_csv_header(&c, d, card, buf, len)) || !write(user, buf, (size_t)k))
        return 0;
    for (i = 0; i <= n; i++)
    {
        double t = i < n ? mon_row_time(d, i) : INFINITY;
        const struct mon_delay_kept *r;
        for (; e < ne && mon_event_at(d, e)->t_ms <= t; e++)
            if (!(k = mon_csv_event(&c, d, w, card, mon_event_at(d, e), buf, len)) || !write(user, buf, (size_t)k))
                return 0;
        if (i == n)
            break;
        r = d->kept ? &d->kept[(d->head + d->rows - d->used + (unsigned long)i) % d->rows] : NULL;
        if (r && r->gap)
            continue;
        for (j = 0; j < d->nseries; j++)
            row_state(d, j, i);
        if (!(k = mon_csv_row(&c, d, w, card, t, r, buf, len)) || !write(user, buf, (size_t)k))
            return 0;
    }
    return 1;
}

int mon_name_numbered(const char *path, int n, char *buf, size_t len)
{
    size_t end = strlen(path), file, dot, i;
    int k;
    if (end > 1 && path[end - 1] == '/' && path[end - 2] != '/' && path[end - 2] != ':')
        end--;                      /* "Work:hdmi/" is the drawer Work:hdmi */
    for (file = end; file > 0 && path[file - 1] != '/' && path[file - 1] != ':'; file--)
        ;
    if (file == end)
        return 0;
    for (dot = end, i = file + 1; i < end; i++)
        if (path[i] == '.')
            dot = i;
    if (n < 2)
        k = snprintf(buf, len, "%.*s", (int)end, path);
    else
        k = snprintf(buf, len, "%.*s-%d%.*s", (int)dot, path, n, (int)(end - dot), path + dot);
    if (k > 0 && (size_t)k < len)
        return 1;
    if (len)
        buf[0] = 0;
    return 0;
}

/*** Summary ****************************************************************/

struct text
{
    char *p;
    size_t n, cap;
};

static void line(struct text *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void line(struct text *t, const char *fmt, ...)
{
    char b[600];
    int k;
    va_list ap;
    va_start(ap, fmt);
    k = vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    if (k < 0)
        return;
    if ((size_t)k >= sizeof(b))
        k = sizeof(b) - 1;
    if (t->n + (size_t)k + 1 > t->cap)
    {
        size_t cap = (t->cap ? t->cap * 2 : 8192) + (size_t)k;
        char *np = realloc(t->p, cap);
        if (!np)
            return;
        t->p = np;
        t->cap = cap;
    }
    memcpy(t->p + t->n, b, (size_t)k + 1);
    t->n += (size_t)k;
}

char *mon_summary(const struct mon_data *d, const struct mon_session_info *i, size_t *len)
{
    struct text t = { NULL, 0, 0 };
    char when[40], span[24], a[4][40];
    const struct mon_delay_stats *q = &d->delay;
    int k, any;
    unsigned long n;

    line(&t, "GPUInfo %s (%s), monitoring session\n\n", i->version, i->target);
    mon_clock_text(&i->wall, 0, when, sizeof(when));
    line(&t, "Started            %s\n", when);
    mon_clock_text(&i->wall, d->now_ms, when, sizeof(when));
    line(&t, "Ended              %s\n", when);
    mon_format_span(span, sizeof(span), d->now_ms);
    line(&t, "Length             %s\n", span);
    if (d->stats_since_ms > 0)
    {
        mon_clock_text(&i->wall, d->stats_since_ms, when, sizeof(when));
        line(&t, "Statistics since   %s\n", when);
    }
    line(&t, "Card               %s\n", i->card && *i->card ? i->card : "all");
    line(&t, "Sampling           every %ld ms, %lu rows\n", i->interval_ms, d->total_rows);
    line(&t, "Clock              %s\n", i->clock ? i->clock : "?");
    if (i->csv && *i->csv)
        line(&t, "CSV                %s%s\n", i->csv, i->csv_dropped || (i->csv_error && *i->csv_error) ? " (incomplete)" : "");
    if (i->csv_dropped)
        line(&t, "CSV rows lost      %lu\n", i->csv_dropped);
    if (i->csv_error && *i->csv_error)
        line(&t, "CSV error          %s\n", i->csv_error);
    if (i->notes && *i->notes)
        line(&t, "%s", i->notes);

    line(&t, "\nWake-up delays\n");
    line(&t, "  A task of priority %d asks timer.device to wake it every %ld ms. The delay is the time from the planned\n"
         "  moment until the task runs. It has many possible causes. The timer part ends when GPUInfo's\n"
         "  software interrupt sees the timer's answer; it does not tell what held the answer up.\n",
         i->priority, i->period_ms);
    if (!q->dist.count)
        line(&t, "  No samples.\n");
    else
    {
        line(&t, "  Samples          %lu\n", q->dist.count);
        line(&t, "  Average          %.3f ms\n", q->dist.sum / q->dist.count / 1000);
        line(&t, "  95th percentile  %.3f ms\n", mon_dist_percentile(&q->dist, 95) / 1000);
        line(&t, "  99th percentile  %.3f ms\n", mon_dist_percentile(&q->dist, 99) / 1000);
        line(&t, "  Largest          %.3f ms\n", q->dist.max / 1000);
        line(&t, "  Largest timer part: %.3f ms\n", q->timer_max / 1000);
        for (k = 0; k < MON_THRESHOLDS; k++)
            line(&t, "  Over %3d ms      %lu\n", mon_threshold_ms[k], q->over[k]);
        line(&t, "  Missed periods   %lu\n", q->missed);
        if (q->lost)
            line(&t, "  Samples lost in GPUInfo: %lu\n", q->lost);
    }
    if (q->ntop)
    {
        line(&t, "\nLargest delays\n  %-24s %10s %14s   %s\n", "Time", "Delay", "Timer part",
             d->tasks.total ? "Task seen at the timer's answer" : "");
        for (k = 0; k < q->ntop; k++)
        {
            mon_clock_text(&i->wall, q->top[k].t_ms, when, sizeof(when));
            line(&t, "  %-24s %7.1f ms %11.1f ms   %s\n", when, q->top[k].value, q->top[k].part, q->top[k].text);
        }
    }
    if (d->tasks.total)
    {
        double all = d->tasks.total / 100.0;
        line(&t, "\nTasks seen at the timer's answers (%lu samples, not processor time)\n  %-32s %6.1f %%\n", d->tasks.total, "nothing, processor idle",
             d->tasks.idle / all);
        for (k = 0; k < 12 && (any = mon_task_rank(d, k)) >= 0; k++)
            line(&t, "  %-32s %6.1f %%\n", d->tasks.t[any].name, d->tasks.t[any].n / all);
    }

    line(&t, "\nReadings\n  %-40s %12s %12s %12s %8s  %s\n", "", "Minimum", "Average", "Maximum", "Count", "Source");
    for (k = 0; k < d->nseries; k++)
    {
        const struct mon_series *s = &d->s[k];
        char name[96];
        if (!s->count || !in_view(s, i->card))
            continue;
        snprintf(name, sizeof(name), "%s%s%s", *s->card == '?' ? "unassigned" : s->card, *s->card ? " " : "", s->label);
        mon_format(a[0], sizeof(a[0]), s->unit, s->min);
        mon_format(a[1], sizeof(a[1]), s->unit, s->sum / s->count);
        mon_format(a[2], sizeof(a[2]), s->unit, s->max);
        line(&t, "  %-40s %12s %12s %12s %8lu  %s\n", name, a[0], a[1], a[2], s->count, s->source);
    }
    for (any = 0, k = 0; k < d->nseries; k++)
    {
        const struct mon_series *s = &d->s[k];
        if (s->status == MON_OK || !in_view(s, i->card))
            continue;
        if (!any++)
            line(&t, "\nNot read at the end\n");
        line(&t, "  %s%s%-30s %s: %s\n", *s->card == '?' ? "unassigned" : s->card, *s->card ? " " : "", s->label,
             mon_status_name(s->status), *s->reason ? s->reason : "no reading yet");
    }

    for (any = 0, n = 0; n < mon_event_count(d); n++)
    {
        const struct mon_event *e = mon_event_at(d, n);
        if (e->type == MON_EV_DELAY)
            continue;
        if (!any++)
            line(&t, "\nEvents\n");
        mon_clock_text(&i->wall, e->t_ms, when, sizeof(when));
        line(&t, "  %-24s %-9s %s\n", when, mon_event_name(e->type), e->text);
    }
    line(&t, "\nValues that change at the same time need not have the same cause.\n");
    if (len)
        *len = t.n;
    return t.p;
}

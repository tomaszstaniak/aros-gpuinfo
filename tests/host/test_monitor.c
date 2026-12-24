/*
 * GPUInfo: host tests of the monitoring core (src/monitor.c).
 */
#include "monitor.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(cond, what) do { checks++; if (!(cond)) { failures++; printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)
#define NEAR(a, b, eps) (fabs((a) - (b)) <= (eps))

static struct mon_data D;

static void begin(unsigned long rows)
{
    int i;
    if (D.s)
        for (i = 0; i < D.nseries; i++)
        {
            free(D.s[i].hist);
            free(D.s[i].state);
        }
    free(D.s); free(D.t); free(D.ev); free(D.kept);
    memset(&D, 0, sizeof(D));
    D.s = calloc(MON_MAX_SERIES, sizeof(*D.s));
    D.ev = calloc(MON_MAX_EVENTS, sizeof(*D.ev));
    D.t = calloc(rows, sizeof(double));
    D.kept = calloc(rows, sizeof(*D.kept));
    D.rows = rows;
}

static struct mon_series *add(const char *key, const char *card, const char *label, int unit)
{
    int n = D.nseries, i = mon_series(&D, key, card, label, "test", MON_SRC_SENSOR, MON_R_NONE, unit);
    unsigned long k;
    if (i == n)
    {
        D.s[i].hist = malloc(D.rows * sizeof(double));
        D.s[i].state = malloc(D.rows);
        memset(D.s[i].state, MON_ROW_ABSENT, D.rows);
        for (k = 0; k < D.rows; k++)
            D.s[i].hist[k] = NAN;
    }
    D.s[i].hold_ms = 1500;
    return &D.s[i];
}

static void test_dist(void)
{
    static struct mon_dist d;
    int i;
    mon_dist_reset(&d);
    CHECK(mon_dist_percentile(&d, 95) < 0, "no samples: no percentile");
    for (i = 1; i <= 10000; i++)
        mon_dist_add(&d, i);
    CHECK(NEAR(mon_dist_percentile(&d, 50), 5000, 200), "median within 4 %");
    CHECK(NEAR(mon_dist_percentile(&d, 95), 9500, 330), "P95 within 3.5 %");
    CHECK(NEAR(mon_dist_percentile(&d, 99), 9900, 350), "P99 within 3.5 %");
    CHECK(mon_dist_percentile(&d, 100) == 10000, "P100 is the largest sample");
    mon_dist_add(&d, 5e9);
    CHECK(d.max == 5e9 && mon_dist_percentile(&d, 100) <= 5e9, "a very long delay is kept");
    mon_dist_reset(&d);
    mon_dist_add(&d, 0.2);
    CHECK(mon_dist_percentile(&d, 99) == 0.2, "below 1 us");
}

static void test_series(void)
{
    struct mon_series *s;
    float lo[8], hi[8];
    unsigned char have[8];
    int i;
    begin(16);
    s = add("a", "01:00.0", "GPU temperature", 9);
    CHECK(mon_series(&D, "a", "", "", "", 0, 0, 0) == 0 && D.nseries == 1, "the same key is the same series");
    mon_no_value(s, MON_UNAVAILABLE, "no sensor");
    mon_row(&D, 0);
    CHECK(s->count == 0 && isnan(mon_row_value(&D, 0, 0)), "missing is a gap, not zero");
    mon_value(s, 0, 1000);
    mon_row(&D, 1000);
    CHECK(s->count == 1 && s->min == 0 && mon_row_value(&D, 0, 1) == 0, "a real zero is a value");
    mon_value(s, 50000, 2000);
    mon_row(&D, 2000);
    CHECK(s->min == 0 && s->max == 50000 && s->sum / s->count == 25000, "minimum, maximum, average");
    mon_row(&D, 3000);
    CHECK(s->count == 2 && mon_row_value(&D, 0, 3) == 50000, "a slower source's value stands, counted once");
    mon_row(&D, 4000);
    CHECK(isnan(mon_row_value(&D, 0, 4)), "it does not stand for ever");
    mon_no_value(s, MON_LOST, "gone");
    mon_row(&D, 5000);
    CHECK(isnan(mon_row_value(&D, 0, 5)) && s->last_ok_ms == 2000, "a lost sensor leaves a gap and keeps its last time");
    mon_value(s, 40000, 6000);
    mon_row(&D, 6000);
    CHECK(s->status == MON_OK && !*s->reason && s->count == 3, "a sensor that comes back continues");
    for (i = 7; i < 40; i++)
    {
        mon_value(s, i, i * 1000);
        mon_row(&D, i * 1000);
    }
    CHECK(D.used == 16 && D.total_rows == 40 && mon_row_time(&D, 0) == 24000 && mon_row_time(&D, 15) == 39000, "ring");
    CHECK(mon_row_at(&D, 30400) == 6 && mon_row_at(&D, 30600) == 7 && mon_row_at(&D, 1e9) == 15 &&
          mon_row_at(&D, -5) == 0, "nearest row");
    mon_reset_stats(&D);
    CHECK(s->count == 0 && D.used == 16 && D.stats_since_ms == 39000, "reset keeps the history");
    mon_value(s, -3, 40000);
    CHECK(s->min == -3 && s->max == -3, "first value after a reset sets both");
    i = mon_columns(&D, 0, 24000, 40000, 8, lo, hi, have);
    CHECK(i == 8 && lo[0] == 24 && hi[0] == 25 && lo[7] == 38 && hi[7] == 39, "columns");
}

static void test_spikes(void)
{
    static float lo[600], hi[600];
    static unsigned char have[600];
    int i, x, seen = 0, w;
    struct mon_series *s;
    begin(14400);
    s = add("d", "", "Largest delay", MON_U_MS);
    for (i = 0; i < 14400; i++)
    {
        mon_value(s, i == 7003 ? 340 : 0.1, i * 250.0);
        mon_row(&D, i * 250.0);
    }
    for (w = 7; w <= 600; w += 97)
    {
        mon_columns(&D, 0, 0, 3600000, w, lo, hi, have);
        for (seen = 0, x = 0; x < w; x++)
            seen += hi[x] == 340;
        CHECK(seen == 1, "one high row among 14400 stays visible at every width");
    }
    /* few rows on many pixels: the value stands, no invented slopes */
    mon_columns(&D, 0, 0, 10000, 400, lo, hi, have);
    CHECK(have[0] == 1 && have[5] == 2 && NEAR(lo[5], 0.1, 1e-6), "between rows the value stands");
    begin(100);
    s = add("g", "", "x", MON_U_MS);
    for (i = 0; i < 40; i++)
    {
        if (i == 20)
            mon_row_gap(&D, 20000);
        else
        {
            mon_value(s, 1, i * 1000);
            mon_row(&D, i * 1000);
        }
    }
    mon_columns(&D, 0, 0, 40000, 400, lo, hi, have);
    CHECK(have[195] == 0 && have[205] == 0 && have[185] && have[215], "a pause is a gap in the graph");
}

static void test_delays(void)
{
    static float us[4];
    struct mon_delay_row r;
    struct mon_wake w;
    int i;
    begin(10);
    memset(&r, 0, sizeof(r));
    r.us = us;
    r.cap = 4;
    memset(&w, 0, sizeof(w));
    w.prev = -1;
    w.due = 10000; w.timer = 10050; w.woke = 10100;
    mon_delay_add(&D, &r, &w);
    CHECK(r.n == 1 && r.max == 100 && r.timer_max == 50 && r.span_us == 0, "first wake-up");
    /* idle, on time */
    w.prev = 10100; w.due = 20000; w.timer = 20010; w.woke = 20020; w.busy = 0;
    mon_delay_add(&D, &r, &w);
    CHECK(NEAR(r.span_us, 9920, 1) && NEAR(r.busy_us, 10, 1), "idle time is not busy");
    /* the timer answers in time, the task runs 340 ms later */
    w.task = "AHI mixer"; w.prev = 20020; w.due = 30000; w.timer = 30010; w.woke = 370000; w.busy = 1; w.missed = 33;
    mon_delay_add(&D, &r, &w);
    CHECK(D.tasks.total == 1 && D.tasks.idle == 0 && mon_task_rank(&D, 0) == 0 && !strcmp(D.tasks.t[0].name, "AHI mixer") &&
          !strcmp(D.delay.top[0].text, "AHI mixer"), "the running task is kept");
    CHECK(D.delay.over[0] == 1 && D.delay.over[4] == 1 && D.delay.over[5] == 0 && D.delay.missed == 33, "thresholds");
    CHECK(D.delay.ntop == 1 && NEAR(D.delay.top[0].value, 340, .1) && NEAR(D.delay.top[0].part, .01, .001) &&
          D.delay.top[0].t_ms == 30, "largest delay with its time");
    CHECK(r.busy_us > 349000, "a delayed task means a busy processor");
    CHECK(NEAR(mon_delay_row_percentile(&r, 99), 340000, 1) && mon_delay_row_percentile(&r, 50) == 100, "row percentiles");
    for (i = 0; i < 100; i++)
    {
        w.due = 1e6 + i * 1e5; w.prev = -1; w.missed = 0;
        w.timer = w.woke = w.due + (i * 37 % 100) * 1000 + 11000;
        mon_delay_add(&D, &r, &w);
    }
    CHECK(D.delay.ntop == MON_TOP_DELAYS, "the list has its limit");
    for (i = 1; i < D.delay.ntop; i++)
        CHECK(D.delay.top[i - 1].value >= D.delay.top[i].value, "largest first");
    CHECK(NEAR(D.delay.top[0].value, 340, .1) && NEAR(D.delay.top[1].value, 110, .1) && NEAR(D.delay.top[31].value, 80, .1), "kept the right ones");
    CHECK(r.n == 103, "more samples than room for percentiles");
    mon_delay_row_reset(&r);
    CHECK(r.us == us && r.cap == 4 && r.n == 0, "row reset");
}

static int fields(const char *p)
{
    int n = 1, q = 0;
    for (; *p && *p != '\r'; p++)
    {
        if (*p == '"')
            q = !q;
        else if (*p == ',' && !q)
            n++;
    }
    return n;
}

static void test_csv(void)
{
    struct mon_csv c;
    struct mon_wallclock w = { 17887, 45134000 };       /* 2026-12-22 12:32:14 */
    char h[4000], b[4000], when[40];
    struct mon_series *s, *u;
    static float us[8];
    struct mon_delay_row r;
    struct mon_delay_kept kept;
    struct mon_wake k;
    struct mon_event e;
    begin(10);
    mon_clock_text(&w, 1340, when, sizeof(when));
    CHECK(!strcmp(when, "2026-12-22 12:32:15.340"), when);
    mon_clock_text(&w, 86400000.0 * 10, when, sizeof(when));
    CHECK(!strcmp(when, "2027-01-01 12:32:14.000"), when);
    w.days = 0; w.ms = 0;
    mon_clock_text(&w, 0, when, sizeof(when));
    CHECK(!strcmp(when, "1978-01-01 00:00:00.000"), when);
    w.days = 8094; w.ms = 86399999;
    mon_clock_text(&w, 0, when, sizeof(when));
    CHECK(!strcmp(when, "2000-02-29 23:59:59.999"), when);
    mon_clock_text(&w, 1, when, sizeof(when));
    CHECK(!strcmp(when, "2000-03-01 00:00:00.000"), when);

    s = add("t", "01:00.0", "GPU temperature", 9);
    u = add("p", "01:00.0", "Board \"Power\"", 12);
    add("x", "02:00.0", "Other card", 9);
    mon_no_value(add("n", "01:00.0", "GPU load", 3), MON_UNAVAILABLE, "no driver publishes it");
    add("m", "", "Free memory", MON_U_BYTES);
    CHECK(mon_csv_header(&c, &D, "01:00.0", h, sizeof(h)) > 0, "header");
    CHECK(strstr(h, "\"01:00.0 GPU temperature [C]\"") && strstr(h, "\"Free memory [bytes]\""), "column names have card and unit");
    CHECK(!strstr(h, "Other card") && !strstr(h, "GPU load"), "no column for another card or an unavailable value");
    CHECK(strstr(h, "Board \"\"Power\"\"") != NULL, "quotes are doubled");
    mon_value(add("late", "?", "Submits", MON_U_RAW), 77, 1000);     /* after the header */
    mon_value(s, 54500, 1000);
    mon_value(&D.s[4], 1234567890123.0, 1000);
    mon_no_value(u, MON_STALE, "no answer for 5 s");
    memset(&r, 0, sizeof(r)); r.us = us; r.cap = 8;
    memset(&k, 0, sizeof(k)); k.prev = -1; k.due = 0; k.timer = 100; k.woke = 250;
    mon_delay_add(&D, &r, &k);
    mon_delay_keep(&r, &kept);
    CHECK(mon_csv_row(&c, &D, &w, "01:00.0", 1000, &kept, b, sizeof(b)) > 0, "row");
    CHECK(fields(h) == fields(b), "a row has as many fields as the header");
    CHECK(strstr(b, ",54.500,,1234567890123,") != NULL, "values; a stale one is empty");
    CHECK(strstr(b, "Board \"\"Power\"\"=stale") != NULL, "and named");
    CHECK(strstr(b, "\"unassigned Submits=77\"") != NULL, "a series newer than the header goes to the column other");
    CHECK(strstr(b, ",1,0.250,0.250,0.250,0.250,0.100,0,") != NULL, "delay statistics");
    mon_row(&D, 1000);
    CHECK(mon_csv_row(&c, &D, &w, "01:00.0", 1250, NULL, b, sizeof(b)) > 0 && fields(h) == fields(b), "row without delays");
    CHECK(!strstr(b, "54.500"), "an old reading is not written again");
    memset(&e, 0, sizeof(e));
    e.type = MON_EV_DELAY; e.t_ms = 1500; e.value = 340; e.part = 0.2;
    strcpy(e.text, "a, \"b\"\n");
    CHECK(mon_csv_event(&c, &D, &w, "01:00.0", &e, b, sizeof(b)) > 0 && fields(h) == fields(b), "event row");
    CHECK(strstr(b, ",delay,340.000,0.200,\"a, \"\"b\"\" \"\r\n") != NULL, "event values and text");
    CHECK(mon_csv_row(&c, &D, &w, "", 1, NULL, b, 40) == 0 && !b[0], "a row that does not fit is refused whole");
}

/* What a recording gets and what the history gives afterwards must be the
   same lines, also after the ring has gone round */
static char live[400000], again[400000];
static size_t nlive, nagain;
static int put_again(void *user, const char *t, size_t n)
{
    (void)user;
    memcpy(again + nagain, t, n);
    nagain += n;
    again[nagain] = 0;
    return 1;
}
static int refuse(void *user, const char *t, size_t n)
{
    (void)t; (void)n;
    return --*(int *)user > 0;
}

static void test_history(unsigned long rows, int steps)
{
    static struct mon_csv c;
    struct mon_wallclock w = { 17887, 45134000 };
    static float us[64];
    char b[4000], first[40], *from;
    struct mon_series *mem, *temp, *late = NULL;
    struct mon_delay_row r;
    int i, k, stop = 5;
    begin(rows);
    memset(&r, 0, sizeof(r)); r.us = us; r.cap = 64;
    mem = add("m", "", "Free memory", MON_U_BYTES);
    temp = add("t", "01:00.0", "GPU temperature", 9);
    nlive = nagain = 0;
    nlive += (size_t)mon_csv_header(&c, &D, "", live, sizeof(live));
    for (i = 0; i < steps; i++)
    {
        double t = i * 250.0 + .3;
        for (k = 0; k < 25; k++)
        {
            struct mon_wake q;
            memset(&q, 0, sizeof(q));
            q.prev = -1;
            q.due = t * 1000 - 250000 + k * 10000;
            q.timer = q.due + 700 + (i * 37 + k * 91) % 997;
            q.woke = q.timer + 113.7 * (k % 7) + (i % 23 == 5 && k == 3 ? 61234.5 : 0);
            q.missed = i % 23 == 5 && k == 3 ? 6 : 0;
            mon_delay_add(&D, &r, &q);
        }
        if (i % 23 == 5)
        {
            mon_event_add(&D, t - 100, MON_EV_DELAY, 61.2, .8, "some task");
            nlive += (size_t)mon_csv_event(&c, &D, &w, "", mon_event_at(&D, mon_event_count(&D) - 1), live + nlive, 4000);
        }
        mon_value(mem, 2095704208.0 + i, t);        /* more digits than a float has */
        if (i % 40 < 20)
            mon_value(temp, 50000 + i * 7, t);
        else if (i % 40 < 30)
            mon_no_value(temp, MON_STALE, "x");
        else
            mon_no_value(temp, MON_LOST, "x");
        mon_delay_keep(&r, &D.row);
        nlive += (size_t)mon_csv_row(&c, &D, &w, "", t, &D.row, live + nlive, 4000);
        mon_row(&D, t);
        mon_delay_row_reset(&r);
        if (i % 50 == 49)
        {
            mon_row_gap(&D, t + 1);
            mon_event_add(&D, t + 1, MON_EV_PAUSE, 0, 0, "paused");
            nlive += (size_t)mon_csv_event(&c, &D, &w, "", mon_event_at(&D, mon_event_count(&D) - 1), live + nlive, 4000);
        }
    }
    CHECK(mon_csv_history(&D, &w, "", put_again, NULL, b, sizeof(b)), "history as CSV");
    CHECK(!strncmp(live, again, (size_t)(strchr(live, '\n') - live)), "the same columns");
    /* from the first sample kept on the text is the same */
    from = strstr(again, "\nsample");
    snprintf(first, sizeof(first), "%.38s", from ? from : "none");
    CHECK(from && strstr(live, first) && !strcmp(strstr(live, first), from), "the same lines as the recording");
    CHECK(!mon_csv_history(&D, &w, "", refuse, &stop, b, sizeof(b)) && !stop, "stops when writing fails");

    /* a reading that came later has a column, empty before that */
    late = add("l", "02:00.0", "Fan speed", 5);
    mon_value(late, 1234, steps * 250.0);
    mon_row(&D, steps * 250.0);
    mon_no_value(late, MON_UNAVAILABLE, "gone");
    mon_row(&D, steps * 250.0 + 250);
    nagain = 0;
    CHECK(mon_csv_history(&D, &w, "", put_again, NULL, b, sizeof(b)) && strstr(again, "02:00.0 Fan speed") &&
          strstr(again, ",1234,"), "a reading that is unavailable now but was read is in the file");
    CHECK(strstr(again, "Fan speed=unavailable") && !strstr(again, "Fan speed=waiting"), "its state");
    for (from = again, i = 0; (from = strchr(from, '\n')) && from[1]; from++, i++)
        if (fields(from + 1) != fields(again))
            break;
    CHECK(from && !from[1], "all lines have the same number of fields");
}

static void test_names(void)
{
    char b[24];
    CHECK(mon_name_numbered("RAM:gpu.csv", 1, b, sizeof(b)) && !strcmp(b, "RAM:gpu.csv"), b);
    CHECK(mon_name_numbered("RAM:gpu.csv", 2, b, sizeof(b)) && !strcmp(b, "RAM:gpu-2.csv"), b);
    CHECK(mon_name_numbered("Work:a.b/gpu", 12, b, sizeof(b)) && !strcmp(b, "Work:a.b/gpu-12"), b);
    CHECK(mon_name_numbered("Work:.gpu", 3, b, sizeof(b)) && !strcmp(b, "Work:.gpu-3"), b);
    CHECK(mon_name_numbered("Work:hdmi/", 1, b, sizeof(b)) && !strcmp(b, "Work:hdmi"), b);
    CHECK(mon_name_numbered("Work:hdmi/", 2, b, sizeof(b)) && !strcmp(b, "Work:hdmi-2"), b);
    CHECK(!mon_name_numbered("Work:", 1, b, sizeof(b)) && !mon_name_numbered("Work:a//", 1, b, sizeof(b)) &&
          !mon_name_numbered("", 1, b, sizeof(b)), "no file name");
    CHECK(mon_name_numbered("Work:1234567890123.csv", 1, b, sizeof(b)), "fits");
    CHECK(!mon_name_numbered("Work:1234567890123.csv", 2, b, sizeof(b)) && !b[0], "a number that does not fit is no name");
    CHECK(!mon_name_numbered("Work:12345678901234567890.csv", 1, b, sizeof(b)), "too long, not shortened");
}

static void test_text(void)
{
    char b[64];
    double a, z;
    struct mon_session_info i;
    char *t;
    size_t len = 0;
    mon_format(b, sizeof(b), 9, 54500); CHECK(!strcmp(b, "54.5 C"), b);
    mon_format(b, sizeof(b), 10, 1062); CHECK(!strcmp(b, "1.062 V"), b);
    mon_format(b, sizeof(b), 12, 195140); CHECK(!strcmp(b, "195.1 W"), b);
    mon_format(b, sizeof(b), MON_U_BYTES, 4294967296.0); CHECK(!strcmp(b, "4.00 GiB"), b);
    mon_format(b, sizeof(b), MON_U_PCIE_GEN, 3); CHECK(!strcmp(b, "Gen3"), b);
    mon_format(b, sizeof(b), MON_U_MS, 340); CHECK(!strcmp(b, "340 ms"), b);
    mon_format_span(b, sizeof(b), 3723000); CHECK(!strcmp(b, "1:02:03"), b);
    mon_scale(MON_U_PERCENT, 3, 40, &a, &z); CHECK(a == 0 && z == 100, "percent scale");
    mon_scale(MON_U_MS, 0.1, 340, &a, &z); CHECK(a == 0 && z >= 340 && z <= 400, "delay scale from zero");
    mon_scale(9, 54000, 57000, &a, &z); CHECK(a <= 54000 && z >= 57000 && a > 40000, "temperature scale shows the change");
    mon_scale(9, 0, 0, &a, &z); CHECK(z > a, "a scale is never empty");
    mon_scale(9, 54000, 54000, &a, &z); CHECK(a <= 54000 && z >= 54000 && z > a, "scale of a constant");
    CHECK(mon_role_of("GPU Load", "GPU Load", 3) == MON_R_GPULOAD && mon_role_of("GPU Engines", "Load", 3) == MON_R_GPULOAD &&
          mon_role_of("GPU Engines", "Memory Load", 3) == MON_R_NONE && mon_role_of("CPU", "Load", 3) == MON_R_NONE,
          "a driver's GPU load is recognised");
    CHECK(mon_role_of("GPU Fan", "Duty", 3) == MON_R_FAN_DUTY && mon_role_of("x", "Load", 3) == MON_R_NONE, "roles");
    mon_label_of(MON_R_TEMP, "GPU Thermal Zone", "Temperature", b, sizeof(b)); CHECK(!strcmp(b, "GPU temperature"), b);
    mon_label_of(MON_R_TEMP, "ACPI Thermal Zone", "Temperature", b, sizeof(b)); CHECK(!strcmp(b, "ACPI Thermal Zone: Temperature"), b);
    CHECK(mon_counter_kind("Submits") == 1 && mon_counter_kind("Live contexts") == 0, "counters");
    CHECK(mon_read_every(1000, 0.5) == 1 && mon_read_every(1000, 40) == 1 && mon_read_every(250, 40) == 4 &&
          mon_read_every(1000, 640) == 13 && mon_read_every(1000, 9000) == 30, "slow sources are read less often");
    CHECK(mon_interval_valid(250) && !mon_interval_valid(300) && !mon_interval_valid(0), "intervals");
    memset(&i, 0, sizeof(i));
    i.version = "0"; i.target = "host"; i.interval_ms = 1000; i.period_ms = 10; i.card = "01:00.0";
    begin(4);
    t = mon_summary(&D, &i, &len);
    CHECK(t && len == strlen(t) && strstr(t, "No samples"), "summary of an empty session");
    free(t);
    mon_value(add("t", "01:00.0", "GPU temperature", 9), 40000, 0);
    mon_no_value(add("q", "01:00.0", "Fan speed", 4), MON_LOST, "the sensor is gone");
    mon_event_add(&D, 5000, MON_EV_MARK, 0, 0, "Mark 1");
    t = mon_summary(&D, &i, &len);
    CHECK(t && strstr(t, "GPU temperature") && strstr(t, "lost: the sensor is gone") && strstr(t, "Mark 1"), "summary");
    free(t);
}

static void test_events(void)
{
    int i;
    begin(4);
    for (i = 0; i < MON_MAX_EVENTS + 10; i++)
        mon_event_add(&D, i, MON_EV_MARK, 0, 0, "x");
    CHECK(mon_event_count(&D) == MON_MAX_EVENTS && mon_event_at(&D, 0)->t_ms == 10 &&
          mon_event_at(&D, MON_MAX_EVENTS - 1)->t_ms == MON_MAX_EVENTS + 9 && !mon_event_at(&D, MON_MAX_EVENTS), "event ring");
}

int main(void)
{
    test_dist();
    test_series();
    test_spikes();
    test_delays();
    test_csv();
    test_history(500, 130);
    test_history(50, 130);
    test_history(64, 1000);
    test_names();
    test_text();
    test_events();
    begin(1);
    free(D.s); free(D.t); free(D.ev); free(D.kept);
    printf("monitor: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}

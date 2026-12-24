/*
 * GPUInfo host tests: the report model, analysis, text and comparison on
 * synthetic fixtures. They run on the build machine; nothing here touches
 * an AROS system. Usage: test_host <fixtures directory>
 */
#include "../../src/gpuinfo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures, checks;

#define CHECK(cond, what) do { checks++; if (!(cond)) { failures++; printf("FAIL: %s (line %d)\n", what, __LINE__); } } while (0)

static const char *dir;

static const char *nz_s(const gj *n)
{
    return gj_sval(n) ? gj_sval(n) : "";
}

static gj *load(const char *name)
{
    char path[512], err[160];
    FILE *f;
    long n;
    char *buf;
    gj *r;
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (!(f = fopen(path, "rb")))
    {
        printf("cannot open %s\n", path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = malloc((size_t)n + 1);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n)
        exit(2);
    fclose(f);
    r = gj_parse(buf, (size_t)n, err, sizeof(err));
    free(buf);
    if (!r)
    {
        printf("parse %s: %s\n", name, err);
        exit(2);
    }
    return r;
}

static const gj *warning(const gj *r, const char *code)
{
    const gj *w = gj_get(r, "warnings"), *x;
    for (x = w ? w->first : NULL; x; x = x->next)
        if (gj_get_s(x, "code") && !strcmp(gj_get_s(x, "code"), code))
            return x;
    return NULL;
}

static int count_warning(const gj *r, const char *code)
{
    const gj *w = gj_get(r, "warnings"), *x;
    int n = 0;
    for (x = w ? w->first : NULL; x; x = x->next)
        if (gj_get_s(x, "code") && !strcmp(gj_get_s(x, "code"), code))
            n++;
    return n;
}

static void test_json(void)
{
    char err[128];
    gj *o = gj_obj(), *back;
    char *s, *t;
    size_t len;
    gj_set_str(o, "plain", "abc");
    gj_set_str(o, "quote", "a\"b\\c\n");
    gj_set_str(o, "latin1", "Temperatur \xb0" "C, \xf3\xb3\xea");
    gj_set_int(o, "neg", -42);
    gj_set_int(o, "big", 4294967296LL);
    gj_set(o, "null", gj_null());
    gj_set_bool(o, "t", 1);
    gj_push(gj_set_arr(o, "arr"), gj_int(1));
    s = gj_to_string(o, 2, &len);
    CHECK(s != NULL, "write");
    CHECK(!strchr(s, '\xb0'), "high bytes escaped");
    CHECK(strstr(s, "\\u00b0") != NULL, "degree sign as \\u00b0");
    back = gj_parse(s, len, err, sizeof(err));
    CHECK(back != NULL, "parse back");
    CHECK(back && !strcmp(gj_get_s(back, "latin1"), "Temperatur \xb0" "C, \xf3\xb3\xea"), "8-bit bytes survive");
    CHECK(back && !strcmp(gj_get_s(back, "quote"), "a\"b\\c\n"), "escapes survive");
    t = gj_to_string(back, 2, NULL);
    CHECK(t && !strcmp(s, t), "round trip is byte-identical");
    free(s);
    free(t);
    gj_free(back);
    gj_free(o);

    {
        gj *p = gj_obj();
        gj_set_str(p, "status", "running");
        gj_set_str(p, "other", "x");
        gj_put(p, "status", gj_str("pass"));
        CHECK(p->count == 2 && !strcmp(gj_get_s(p, "status"), "pass") && p->first->key && !strcmp(p->first->key, "status"),
              "gj_put replaces in place");
        gj_remove(p, "status");
        CHECK(p->count == 1 && !gj_get(p, "status") && p->last == p->first, "gj_remove");
        gj_free(p);
    }
    CHECK(!gj_parse("{\"a\":1,}", 8, err, sizeof(err)), "trailing comma refused");
    CHECK(!gj_parse("{\"a\":1} x", 9, err, sizeof(err)), "text after the value refused");
    CHECK(!gj_parse("\"abc", 4, err, sizeof(err)), "unterminated string refused");
    CHECK(strstr(err, "byte") != NULL, "error names the offset");
    {
        char deep[200];
        int i;
        for (i = 0; i < 100; i++)
            deep[i] = '[';
        for (; i < 200; i++)
            deep[i] = ']';
        CHECK(!gj_parse(deep, 200, err, sizeof(err)), "depth limit");
    }
    {
        gj *r = gj_parse("1.5e3", 5, err, sizeof(err));
        CHECK(r && r->type == GJ_REAL && !strcmp(r->s, "1.5e3"), "real kept as text");
        gj_free(r);
    }
}

static void test_units(void)
{
    char b[48];
    gi_format_unit_value(b, sizeof(b), 43000, 9);
    CHECK(!strcmp(b, "43 C"), "43000 millicelsius");
    gi_format_unit_value(b, sizeof(b), 32539, 12);
    CHECK(!strcmp(b, "32.539 W"), "32539 milliwatts");
    gi_format_unit_value(b, sizeof(b), 195, 12);
    CHECK(!strcmp(b, "0.195 W"), "195 milliwatts shown as given, not rescaled");
    gi_format_unit_value(b, sizeof(b), -5250, 9);
    CHECK(!strcmp(b, "-5.25 C"), "negative milli value");
    gi_format_unit_value(b, sizeof(b), 536, 4);
    CHECK(!strcmp(b, "536 RPM"), "rpm");
    gi_format_unit_value(b, sizeof(b), 1, 1);
    CHECK(!strcmp(b, "yes"), "boolean");
    gi_format_unit_value(b, sizeof(b), 7, 99);
    CHECK(!strcmp(b, "7"), "unknown unit code keeps the raw number");
    gi_format_bytes(b, sizeof(b), 268435456);
    CHECK(!strcmp(b, "256 MiB"), "bytes");
}

static void test_gm204(void)
{
    gj *r = load("synthetic-gm204.json");
    const gj *w, *e;
    char *text;
    gi_analyse(r);
    w = warning(r, "POWER_LIMIT_UNIT_SUSPECT");
    CHECK(w != NULL, "GM204: board power 1000 times above its limit is a unit suspicion");
    CHECK(w && !strcmp(gj_get_s(w, "severity"), "error"), "unit suspicion is an error");
    {
        long long v = 0, m = 0;
        gj_get_i(gj_get(w, "values"), "value", &v);
        gj_get_i(gj_get(w, "values"), "max", &m);
        CHECK(v == 32539 && m == 195, "both raw values kept in the warning");
        CHECK(w && strstr(gj_get_s(w, "message"), "32.539 W") && strstr(gj_get_s(w, "message"), "0.195 W") &&
              strstr(gj_get_s(w, "message"), "195 W"), "message shows reported limit and the 1000x reading");
    }
    e = gj_at(gj_get(gj_at(gj_path(r, "sensors.objects"), 2), "entries"), 1);
    CHECK(e && gj_get_i(e, "value", NULL), "entry still there");
    {
        long long v = 0, m = 0;
        gj_get_i(e, "value", &v);
        gj_get_i(e, "max", &m);
        CHECK(v == 32539 && m == 195, "raw values unchanged by the analysis");
        CHECK(!gj_get(e, "percent") && !gj_get(e, "utilization"), "no made-up utilization");
    }
    CHECK(count_warning(r, "SENSOR_ABOVE_MAXIMUM") == 0, "no generic duplicate; the threshold (95 C, max 0) is not flagged");
    CHECK(warning(r, "SENSOR_UNASSIGNED") != NULL, "ACPI zone without relation is unassigned");
    CHECK(warning(r, "SENSOR_ENTRY_UNANSWERED") != NULL, "unanswered entry noted");
    CHECK(warning(r, "COMPONENT_VERSION_DIFFERS") != NULL, "gl.library 20.3 in memory vs 20.4 file");
    CHECK(gj_get(r, "summary") && gj_get(r, "summary")->count >= 3, "summary lines");
    {
        const gj *w0 = gj_get(r, "warnings")->first;
        CHECK(w0 && !strcmp(gj_get_s(w0, "severity"), "error"), "errors come first");
    }
    text = gi_text_report(r, NULL);
    CHECK(text && strstr(text, "Passive") && strstr(text, "95 C") && strstr(text, "threshold"), "threshold stays a threshold in text");
    CHECK(text && strstr(text, "Unassigned sensor"), "unassigned sensors listed separately");
    CHECK(text && strstr(text, "32.539 W") && strstr(text, "0.195 W"), "values shown as reported");
    CHECK(text && strstr(text, "address window, not memory size"), "BARs are not called VRAM");
    if (getenv("GI_SHOW"))
        fputs(text, stdout);
    free(text);
    /* analysing twice gives the same report */
    {
        char *a = gj_to_string(r, 2, NULL), *b;
        gi_analyse(r);
        b = gj_to_string(r, 2, NULL);
        CHECK(a && b && !strcmp(a, b), "analysis is idempotent");
        free(a);
        free(b);
    }
    gj_free(r);
}

static void test_two_cards(void)
{
    gj *r = load("synthetic-two-gm204.json");
    char *text;
    gi_analyse(r);
    CHECK(warning(r, "MULTIPLE_ADAPTERS") != NULL, "two adapters noted");
    CHECK(warning(r, "ADAPTER_UNCLAIMED") != NULL, "the second card has no driver");
    text = gi_text_report(r, NULL);
    CHECK(text && strstr(text, "measures 02:00.0") && strstr(text, "measures 01:00.0"),
          "each card's sensor shows its own address");
    free(text);
    gj_free(r);
}

static void test_compare(void)
{
    gj *a = load("synthetic-gm204.json"), *b = load("synthetic-gm204-reordered.json");
    gj *g = load("synthetic-good-probe.json"), *bad = load("synthetic-bad-regression.json");
    gj *two = load("synthetic-two-gm204.json");
    gj *c;
    char *text;
    const gj *ch, *x;
    int depth = 0, fallback = 0, lib = 0, present = 0, probe = 0;

    gi_analyse(a);
    gi_analyse(b);
    c = gi_compare(a, b);
    CHECK(c && gj_get(c, "changes") && gj_get(c, "changes")->count == 0, "reordered report: no changes");
    gj_free(c);

    gi_analyse(g);
    gi_analyse(bad);
    c = gi_compare(g, bad);
    ch = gj_get(c, "changes");
    for (x = ch ? ch->first : NULL; x; x = x->next)
    {
        const char *f = gj_get_s(x, "field"), *grp = gj_get_s(x, "group");
        if (f && !strcmp(f, "depth"))
            depth = 1;
        if (f && !strcmp(f, "last program status"))
            fallback = 1;
        if (grp && !strcmp(grp, "libraries"))
            lib = 1;
        if (grp && !strcmp(grp, "test result"))
            probe = 1;
    }
    CHECK(depth, "depth change found");
    CHECK(fallback, "VirGL fallback found");
    CHECK(lib, "library version change found");
    CHECK(probe, "presentation-only failure found");
    text = gi_compare_text(c, NULL);
    CHECK(text && strstr(text, "softpipe: card has no 3D"), "comparison text carries the status");
    if (getenv("GI_SHOW"))
        fputs(text, stdout);
    free(text);
    gj_free(c);

    /* identical cards: a missing second card is reported, never paired with the first */
    gi_analyse(two);
    c = gi_compare(two, a);
    ch = gj_get(c, "changes");
    for (x = ch ? ch->first : NULL; x; x = x->next)
        if (gj_get_s(x, "subject") && strstr(gj_get_s(x, "subject"), "02:00.0") && !strcmp(gj_get_s(x, "field"), "present"))
            present = 1;
    CHECK(present, "the second identical card is reported missing, not silently paired");
    gj_free(c);
    gj_free(a);
    gj_free(b);
    gj_free(g);
    gj_free(bad);
    gj_free(two);
}

static void test_virgl_counters(void)
{
    gj *r = load("synthetic-virgl-counters.json");
    char *text;
    gi_analyse(r);
    CHECK(warning(r, "VIRGL_HOST_STOPPED") != NULL, "host stop counted from the provider");
    CHECK(warning(r, "VIRGL_FALLBACKS") != NULL, "fallbacks counted from the provider");
    {
        const gj *w = gj_get(r, "warnings"), *x;
        int unassigned_virgl = 0;
        for (x = w ? w->first : NULL; x; x = x->next)
            if (gj_get_s(x, "subject") && !strcmp(gj_get_s(x, "subject"), "sensor:9") &&
                !strcmp(gj_get_s(x, "code"), "SENSOR_UNASSIGNED"))
                unassigned_virgl = 1;
        CHECK(!unassigned_virgl, "the counter provider is not an unassigned sensor");
    }
    text = gi_text_report(r, NULL);
    CHECK(text && strstr(text, "Driver started") && strstr(text, "Live resources"), "counters in the VirGL section");
    CHECK(text && strstr(text, "VirGL driver counters: 1 live context, 12 live resources"), "counters in the summary");
    if (getenv("GI_SHOW"))
        fputs(text, stdout);
    free(text);
    gj_free(r);
}

static const gj *diagnosis(const gj *r, const char *code)
{
    const gj *d = gj_get(r, "render_diagnosis"), *x;
    for (x = d ? d->first : NULL; x; x = x->next)
        if (gj_get_s(x, "code") && !strcmp(gj_get_s(x, "code"), code))
            return x;
    return NULL;
}

static gj *mode_test(gj *run, const char *name)
{
    gj *t;
    for (t = gj_get(run, "tests")->first; t; t = t->next)
        if (!strcmp(gj_get_s(t, "name"), name))
            return t;
    return NULL;
}

static void test_mode_evidence(void)
{
    gj *r = load("synthetic-plane-single.json");
    gj *modes = gj_set_arr(r, "probe_modes");
    gj *off = gj_push(modes, gj_obj());
    gj_set_str(off, "mode", "off");
    gj_set_str(off, "status", "incomplete");
    gi_analyse(r);
    CHECK(diagnosis(r, "MODE_RUN_INCOMPLETE") && !diagnosis(r, "ALL_MODES_PASS"),
          "unreadable plane and timed out off run cannot pass");
    CHECK(diagnosis(r, "SCANOUT_UNVERIFIED"), "missing control run leaves scan-out unverified");
    gj_free(r);

    r = load("synthetic-scanout-modes.json");
    modes = gj_get(r, "probe_modes");
    off = modes->last;
    gj_put(mode_test(off, "presentation"), "result", gj_str("skip"));
    gi_analyse(r);
    CHECK(!diagnosis(r, "SCANOUT_SUSPECTED") && diagnosis(r, "SCANOUT_UNVERIFIED"),
          "skipped window check cannot confirm a workaround");
    gj_put(mode_test(off, "presentation"), "result", gj_str("pass"));
    gj_put(mode_test(off, "resize-cycles"), "result", gj_str("inconclusive"));
    gi_analyse(r);
    CHECK(!diagnosis(r, "SCANOUT_SUSPECTED"), "inconclusive off run cannot prove good presentation");
    gj_put(mode_test(off, "resize-cycles"), "result", gj_str("pass"));
    gj_remove(gj_get(off, "scanout"), "active");
    gi_analyse(r);
    CHECK(!diagnosis(r, "SCANOUT_SUSPECTED"), "unknown scan-out state is not off");
    gj_free(r);

    r = load("synthetic-scanout-modes.json");
    gj *run = gj_get(r, "probe");
    gj *step = gj_push(gj_set_arr(mode_test(run, "resize-cycles"), "steps"), gj_obj());
    gj_set_str(step, "gl", "86% of the pixels are wrong");
    gj_set_str(step, "window", "100% of the pixels are wrong");
    gi_analyse(r);
    CHECK(diagnosis(r, "RENDERING_DIFFERS_BY_MODE") && !diagnosis(r, "SCANOUT_SUSPECTED"),
          "failed GL readback during resize takes precedence over window mismatch");
    gj_free(r);

    r = load("synthetic-scanout-modes.json");
    run = gj_get(r, "probe");
    gj *good = gj_clone(gj_get(r, "probe_modes")->last);
    gj_remove(r, "probe_modes");
    gj_push(gj_set_arr(r, "probe_modes"), good);
    gj_remove(run, "first_failure");
    gj_remove(mode_test(run, "resize-cycles"), "detail");
    gj_put(run, "status", gj_str("pass"));
    gj_put(mode_test(run, "resize-cycles"), "result", gj_str("pass"));
    gi_analyse(r);
    CHECK(diagnosis(r, "ALL_MODES_PASS"), "two complete readable runs pass");
    gj_put(mode_test(run, "presentation"), "stage", gj_str("readback"));
    gj_put(mode_test(run, "presentation"), "result", gj_str("fail"));
    gj_put(run, "status", gj_str("fail"));
    gi_analyse(r);
    CHECK(diagnosis(r, "RENDERING_DIFFERS_BY_MODE") && !diagnosis(r, "SCANOUT_SUSPECTED"),
          "GL mismatch before swap cannot implicate scan-out");
    gj_put(mode_test(run, "presentation"), "stage", gj_str("presentation"));
    gj_put(mode_test(run, "presentation"), "result", gj_str("pass"));
    gj_put(run, "status", gj_str("pass"));
    gj_put(good, "status", gj_str("incomplete"));
    gi_analyse(r);
    CHECK(!diagnosis(r, "ALL_MODES_PASS"), "a partial comparison cannot pass");
    gj_free(r);
}

static void test_modes(void)
{
    gj *r, *o;
    char *text, why[300];
    size_t len;
    const gj *d;

    CHECK(gi_mode_from_key("OFF") == GI_MODE_OFF && gi_mode_from_key("3") == GI_MODE_SCANOUT3 &&
          gi_mode_from_key("2") == GI_MODE_SCANOUT2 && gi_mode_from_key("system") == GI_MODE_SYSTEM &&
          gi_mode_from_key("4") == -1, "mode names");
    o = gj_obj();
    gj_set(o, "a", gj_real(1.0 / 3.0, 2));
    gj_set(o, "b", gj_real(16.7, 0));
    text = gj_to_string(o, 0, &len);
    CHECK(text && strstr(text, "0.33") && strstr(text, "\"b\":17"), "real numbers with fixed decimals");
    free(text);
    gj_free(o);

    r = load("synthetic-scanout-modes.json");
    gi_analyse(r);
    CHECK(gi_modes_worth_running(r, why, sizeof(why)), "scan-out in use: the modes are worth running");
    d = diagnosis(r, "SCANOUT_SUSPECTED");
    CHECK(d != NULL, "window wrong only with scan-out: scan-out suspected");
    CHECK(d && strstr(gj_get_s(d, "text"), "Scan-out (2 buffers)") && strstr(gj_get_s(d, "text"), "scan-out off"),
          "diagnosis names the failing modes and the workaround");
    CHECK(warning(r, "SCANOUT_SUSPECTED") != NULL, "and it is a warning");
    d = diagnosis(r, "FRAME_TIMES");
    CHECK(d && strstr(gj_get_s(d, "text"), "16.70 ms") && strstr(gj_get_s(d, "text"), "1.20 ms"),
          "frame times of all modes, two decimals");
    CHECK(!diagnosis(r, "RENDERING_WRONG_ALL_MODES"), "rendering itself is fine");
    text = gi_text_report(r, &len);
    CHECK(text && strstr(text, "Scan-out off") && strstr(text, "Diagnosis") && strstr(text, "not used for the test window"),
          "modes and diagnosis in the text report");
    CHECK(text && !strstr(text, "\xe2\x80\x94"), "no em dash in the text report");
    if (getenv("GI_SHOW"))
        fputs(text, stdout);
    free(text);
    gj_free(r);

    r = load("synthetic-render-wrong-modes.json");
    gi_analyse(r);
    CHECK(diagnosis(r, "RENDERING_WRONG_ALL_MODES") != NULL, "wrong rendering in every mode: renderer at fault");
    CHECK(!diagnosis(r, "SCANOUT_SUSPECTED"), "scan-out not blamed for wrong rendering");
    gj_free(r);

    r = load("synthetic-plane-single.json");
    gi_analyse(r);
    CHECK(diagnosis(r, "PRESENTATION_ON_PLANE") != NULL, "one run on a hardware plane: told why it is inconclusive");
    CHECK(!warning(r, "PROBE_FAILED"), "inconclusive is not a failure");
    gj_free(r);

    r = load("synthetic-good-probe.json");
    gi_analyse(r);
    CHECK(!gi_modes_worth_running(r, why, sizeof(why)) && strstr(why, "cannot tell"),
          "old probe without scan-out data: modes not worth running, with the reason");
    gj_put(r, "probe_modes_note", gj_strf("Other modes not run: %s.", why));
    text = gi_text_report(r, &len);
    CHECK(text && strstr(text, "Other modes not run: this system cannot tell"), "the reason is in the text report");
    free(text);
    gj_free(r);
}

/*** 0.3.0: hardware facts and consistency checks *************************/

static gj *mk(const char *json)
{
    char err[160];
    gj *r = gj_parse(json, strlen(json), err, sizeof(err));
    if (!r)
    {
        printf("inline fixture: %s\n", err);
        exit(2);
    }
    gi_analyse(r);
    return r;
}

/* A report with one screen whose sync has the given figures */
static gj *screen_report(long long pc, long long ht, long long vt, long long flags, long long ps, long long measured)
{
    char buf[2400];
    char meas[200] = "";
    if (measured >= 0)
        snprintf(meas, sizeof(meas), ", \"measured\": {\"status\": \"ok\", \"frames\": 30, \"interval_ms\": 500, "
                 "\"refresh_mhz\": %lld}", measured);
    snprintf(buf, sizeof(buf),
             "{\"schema\": \"gpuinfo-report\", \"schema_version\": 1, \"screens\": [{\"public_name\": \"Workbench\", "
             "\"default\": true, \"width\": 1920, \"height\": 1080, \"depth\": 24, \"pixel_format\": \"BGRA32\", "
             "\"bytes_per_pixel\": 4, \"bytes_per_row\": 7680, \"timing\": {%s\"sync\": {\"status\": \"ok\", "
             "\"hdisp\": 1920, \"vdisp\": 1080, \"pixel_clock_hz\": %lld, \"hsync_start\": 2008, \"hsync_end\": 2052, "
             "\"htotal\": %lld, \"vsync_start\": 1084, \"vsync_end\": 1089, \"vtotal\": %lld, \"flags\": %lld}%s}}]}",
             ps >= 0 ? "" : "", pc, ht, vt, flags, meas);
    if (ps >= 0)
    {
        /* put pixel_speed_ns into timing */
        char *t = strstr(buf, "\"timing\": {");
        char rest[2400];
        snprintf(rest, sizeof(rest), "%s", t + 11);
        snprintf(t + 11, sizeof(buf) - (size_t)(t + 11 - buf), "\"pixel_speed_ns\": %lld, %s", ps, rest);
    }
    return mk(buf);
}

static void test_timing(void)
{
    gj *r;
    const gj *w;
    char b[48];
    long long ps;

    CHECK(gi_refresh_mhz(148500000ull, 2200, 1125, 0) == 60000, "1080p60 from 148.5 MHz");
    CHECK(gi_refresh_mhz(148500ull, 2200, 1125, 0) == 60, "the same in kHz gives 0.06 Hz");
    CHECK(gi_refresh_mhz(148351648ull, 2200, 1125, 0) == 59940, "59.94 Hz kept as a fraction");
    CHECK(gi_refresh_mhz(74250000ull, 2200, 1125, GI_SYNC_INTERLACED) == 60000, "1080i: two fields per frame");
    CHECK(gi_refresh_mhz(25175000ull, 800, 525, GI_SYNC_DBLSCAN) == 29970, "double scan halves the rate");
    CHECK(gi_refresh_mhz(0, 2200, 1125, 0) == 0 && gi_refresh_mhz(148500000ull, 0, 1125, 0) == 0,
          "zero clock or total: not computable");
    CHECK(gi_refresh_mhz(4294967295ull, 4000000000ul, 4000000000ul, 0) == 0, "absurd totals rejected, no overflow");
    CHECK(gi_refresh_mhz(4294967295ull, 1, 1, 0) > 0, "largest clock with tiny totals does not overflow");
    gi_format_mhz(b, sizeof(b), 59940);
    CHECK(!strcmp(b, "59.94 Hz"), "format 59.94 Hz");
    gi_format_hz(b, sizeof(b), 148500000ull);
    CHECK(!strcmp(b, "148.500 MHz"), "format 148.500 MHz");

    /* #2754: correct clock */
    ps = 1000000000LL / 148500000LL;
    r = screen_report(148500000, 2200, 1125, 3, ps, 60000);
    CHECK(!warning(r, "PIXEL_CLOCK_UNIT_KHZ") && !warning(r, "REFRESH_MISMATCH") && !warning(r, "PIXEL_SPEED_MISMATCH"),
          "#2754 good: 148500000 Hz, PixelSpeed 6, counted 60 Hz: no finding");
    gj_free(r);

    /* #2754: clock in kHz */
    r = screen_report(148500, 2200, 1125, 3, 1000000000LL / 148500, 60000);
    w = warning(r, "PIXEL_CLOCK_UNIT_KHZ");
    CHECK(w && !strcmp(gj_get_s(w, "severity"), "error"), "#2754 bad: 148500 Hz flagged as kHz");
    CHECK(w && strstr(gj_get_s(w, "message"), "0.06 Hz") && strstr(gj_get_s(w, "message"), "60.00 Hz") &&
          strstr(gj_get_s(w, "message"), "6734"), "message gives 0.06 Hz, 60.00 Hz and PixelSpeed 6734");
    {
        long long pc = 0;
        gj_get_i(gj_get(w, "values"), "pixel_clock_hz", &pc);
        CHECK(pc == 148500, "original clock kept in the values");
        gj_get_i(gj_get(gj_get(gj_at(gj_get(r, "screens"), 0), "timing"), "sync"), "pixel_clock_hz", &pc);
        CHECK(pc == 148500, "the driver's value stays in the report");
    }
    CHECK(!warning(r, "REFRESH_MISMATCH"), "one finding, not a second one for the counter");
    gj_free(r);

    /* 59.94 Hz with a kHz clock keeps its fraction in the suggestion */
    r = screen_report(148352, 2200, 1125, 0, -1, -1);
    w = warning(r, "PIXEL_CLOCK_UNIT_KHZ");
    CHECK(w && strstr(gj_get_s(w, "message"), "59.94 Hz"), "kHz suggestion keeps 59.94 Hz");
    gj_free(r);

    /* A clock 1000 times too large (mHz) */
    r = screen_report(4000000000LL, 100, 666, 0, -1, -1);
    CHECK(warning(r, "PIXEL_CLOCK_UNIT_SUSPECT") != NULL, "60 kHz refresh, 60.06 Hz with the clock / 1000: unit suspect");
    gj_free(r);
    r = screen_report(4000000000LL, 2200, 1125, 0, -1, -1);
    CHECK(warning(r, "REFRESH_IMPLAUSIBLE") != NULL, "1616 Hz, no factor of 1000 fits: implausible");
    gj_free(r);

    /* Mode figures fine, the counter disagrees */
    r = screen_report(148500000, 2200, 1125, 0, 6, 75000);
    CHECK(warning(r, "REFRESH_MISMATCH") != NULL, "60 Hz from the mode, 75 Hz counted: mismatch");
    gj_free(r);
    r = screen_report(148500000, 2200, 1125, 0, 6, 60100);
    CHECK(!warning(r, "REFRESH_MISMATCH"), "60.1 Hz counted over 0.5 s is within tolerance");
    gj_free(r);

    /* PixelSpeed rounding: graphics.library uses integer division */
    r = screen_report(148500000, 2200, 1125, 0, 7, -1);
    CHECK(warning(r, "PIXEL_SPEED_MISMATCH") != NULL, "PixelSpeed 7 for 148.5 MHz (6 expected) flagged");
    gj_free(r);
    r = screen_report(1250000000LL, 4400, 2250, 0, 0, -1);
    CHECK(warning(r, "PIXEL_SPEED_ZERO") != NULL, "clock above 1 GHz: PixelSpeed 0 noted");
    gj_free(r);

    /* Missing and broken figures */
    r = screen_report(28800000, 1920, 1080, 0, -1, -1);
    CHECK(warning(r, "TIMING_NOMINAL") && !warning(r, "TIMING_SYNC_ORDER"), "VESA-style mode without blanking: nominal");
    gj_free(r);
    r = screen_report(0, 2200, 1125, 0, 0, -1);
    CHECK(warning(r, "TIMING_INCOMPLETE") != NULL && !warning(r, "PIXEL_CLOCK_UNIT_KHZ"),
          "zero pixel clock: refresh unknown, no unit claim");
    gj_free(r);
    r = screen_report(148500000, 1800, 1125, 0, -1, -1);
    CHECK(warning(r, "TIMING_TOTAL_BELOW_ACTIVE") != NULL, "htotal below the visible width");
    gj_free(r);
    r = mk("{\"screens\": [{\"public_name\": \"W\", \"width\": \"wide\", \"timing\": {\"sync\": {\"pixel_clock_hz\": "
           "\"fast\", \"htotal\": null}}}]}");
    CHECK(gj_get(r, "warnings") != NULL, "wrong types do not crash the analysis");
    gj_free(r);
}

static void test_pcie(void)
{
    static const struct
    {
        const char *pcie, *code;
    } cases[] =
    {
        { "\"max_speed\": 3, \"max_width\": 16, \"current_speed\": 3, \"current_width\": 16", NULL },
        { "\"max_speed\": 3, \"max_width\": 16, \"current_speed\": 1, \"current_width\": 16", "PCIE_LINK_SLOWER" },
        { "\"max_speed\": 4, \"max_width\": 16, \"current_speed\": 4, \"current_width\": 8", "PCIE_LINK_NARROWER" },
        { "\"max_speed\": 3, \"max_width\": 16, \"current_speed\": 2, \"current_width\": 8, \"upstream\": {\"status\": "
          "\"ok\", \"max_speed\": 2, \"max_width\": 8, \"current_speed\": 2, \"current_width\": 8}", "PCIE_LINK_LIMITED_BY_PORT" },
        { "\"max_speed\": 2, \"max_width\": 8, \"current_speed\": 3, \"current_width\": 8", "PCIE_LINK_ABOVE_CAPABILITY" },
        { "\"max_speed\": 3, \"max_width\": 16, \"current_speed\": 1, \"current_width\": 0", "PCIE_LINK_DOWN" },
        { "\"max_speed\": 9, \"max_width\": 16, \"current_speed\": 9, \"current_width\": 16", "PCIE_LINK_UNKNOWN_CODE" },
        { "\"max_speed\": 5, \"max_width\": 16, \"current_speed\": 5, \"current_width\": 3", "PCIE_LINK_UNKNOWN_CODE" },
    };
    static const char *const all[] =
    {
        "PCIE_LINK_SLOWER", "PCIE_LINK_NARROWER", "PCIE_LINK_LIMITED_BY_PORT", "PCIE_LINK_ABOVE_CAPABILITY",
        "PCIE_LINK_DOWN", "PCIE_LINK_UNKNOWN_CODE", NULL
    };
    size_t i;
    int speed, width, k;
    char b[64];

    gi_pcie_link_fields(0x00703d03ul, &speed, &width);
    CHECK(speed == 3 && width == 16, "Link Capabilities 0x00703d03: 8 GT/s x16");
    gi_pcie_link_fields(0x1101ul, &speed, &width);
    CHECK(speed == 1 && width == 16, "Link Status 0x1101: 2.5 GT/s x16");
    gi_pcie_link_text(b, sizeof(b), 3, 16);
    CHECK(!strcmp(b, "PCIe Gen3 x16"), "PCIe Gen3 x16");
    gi_pcie_link_text(b, sizeof(b), 6, 8);
    CHECK(!strcmp(b, "PCIe Gen6 x8"), "PCIe Gen6 x8");
    CHECK(gi_memory_is_screen("Amdgpu", 8294400, 0, 8294400) && !gi_memory_is_screen("Amdgpu", 4ull << 30, 1 << 20, 4ull << 30) &&
          !gi_memory_is_screen("nvgfx.hidd", 4ull << 30, 0, 4ull << 30) && !gi_memory_is_screen(NULL, 1, 0, 1),
          "amdgpu's screen size is not taken for video memory");
    CHECK(!gi_pcie_generation(0) && !gi_pcie_generation(7) && !gi_pcie_width_valid(3) && gi_pcie_width_valid(32),
          "undefined codes are not named");
    CHECK(gi_pcie_gts(4) && !strcmp(gi_pcie_gts(4), "16.0"), "Gen4 16.0 GT/s");

    for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
    {
        char buf[1200];
        gj *r;
        int wrong = 0;
        snprintf(buf, sizeof(buf), "{\"pci\": {\"status\": \"ok\", \"display_controllers\": [{\"address\": \"01:00.0\", "
                 "\"vendor_id\": \"0x10de\", \"product_id\": \"0x13c0\", \"pci_express\": true, \"drivers\": [\"x\"], "
                 "\"pcie\": {\"status\": \"ok\", %s}}]}}", cases[i].pcie);
        r = mk(buf);
        for (k = 0; all[k]; k++)
            if (warning(r, all[k]) && (!cases[i].code || strcmp(all[k], cases[i].code)))
                wrong = 1;
        snprintf(b, sizeof(b), "PCIe case %d: %s", (int)i, cases[i].code ? cases[i].code : "no finding");
        CHECK(!wrong && (!cases[i].code || warning(r, cases[i].code)), b);
        if (cases[i].code && warning(r, cases[i].code))
        {
            const char *sev = gj_get_s(warning(r, cases[i].code), "severity");
            int lower = strstr(cases[i].code, "SLOWER") || strstr(cases[i].code, "NARROWER") ||
                        strstr(cases[i].code, "BY_PORT");
            CHECK(!lower || !strcmp(sev, "info"), "a lower link is a note, never an error");
        }
        if (i == 1)
        {
            struct gi_fact f[GI_MAX_FACTS];
            int n = gi_adapter_facts(r, 0, f, GI_MAX_FACTS), j, found = 0;
            for (j = 0; j < n; j++)
                if (!strcmp(f[j].label, "Bus interface") && strstr(f[j].value, "PCIe Gen3 x16 @ PCIe Gen1 x16"))
                    found = 1;
            CHECK(found, "card shows PCIe Gen3 x16 @ PCIe Gen1 x16");
        }
        gj_free(r);
    }

    /* MSI and MSI-X both on; Resizable BAR outside its list */
    {
        gj *r = mk("{\"pci\": {\"status\": \"ok\", \"display_controllers\": [{\"address\": \"01:00.0\", \"drivers\": [\"x\"], "
                   "\"msi\": {\"present\": true, \"enabled\": true}, \"msix\": {\"present\": true, \"enabled\": true, "
                   "\"table_size\": 9}, \"bars\": [{\"index\": 1, \"size\": 268435456}], \"resizable_bar\": {\"status\": "
                   "\"ok\", \"bars\": [{\"index\": 1, \"current_size\": 536870912, \"supported_sizes\": [268435456]}]}}]}}");
        CHECK(warning(r, "MSI_AND_MSIX_ENABLED") != NULL, "MSI and MSI-X both enabled");
        CHECK(warning(r, "REBAR_SIZE_NOT_SUPPORTED") != NULL, "ReBAR size outside the supported list");
        CHECK(warning(r, "REBAR_SIZE_DIFFERS") != NULL, "ReBAR size differs from pci.hidd's BAR size");
        gj_free(r);
    }
}

static void test_power_units(void)
{
    static const char *tmpl = "{\"sensors\": {\"status\": \"ok\", \"objects\": [{\"id\": \"sensor:0\", \"hardware_name\": "
        "\"GPU Supply\", \"association\": \"relation\", \"monitors\": [{\"kind\": \"pci\", \"pci\": \"01:00.0\"}], "
        "\"entries\": [{\"id\": \"Board Power\", \"kind\": \"reading\", \"unit_code\": %d, \"value\": %lld, \"max\": %lld, "
        "\"status\": \"ok\"}]}]}}";
    char buf[600];
    gj *r;
    snprintf(buf, sizeof(buf), tmpl, 12, 32539LL, 195LL);
    r = mk(buf);
    CHECK(warning(r, "POWER_LIMIT_UNIT_SUSPECT") && !warning(r, "SENSOR_ABOVE_MAXIMUM"), "GM204 0.195 W limit");
    gj_free(r);
    snprintf(buf, sizeof(buf), tmpl, 12, 32539LL, 195000LL);
    r = mk(buf);
    CHECK(!warning(r, "POWER_LIMIT_UNIT_SUSPECT") && !warning(r, "POWER_ABOVE_LIMIT") && !warning(r, "SENSOR_ABOVE_MAXIMUM"),
          "after the fix: 32.5 W of 195 W, nothing to report");
    gj_free(r);
    snprintf(buf, sizeof(buf), tmpl, 12, 205000LL, 195000LL);
    r = mk(buf);
    CHECK(warning(r, "POWER_ABOVE_LIMIT") && !strcmp(gj_get_s(warning(r, "POWER_ABOVE_LIMIT"), "severity"), "info"),
          "205 W of 195 W: a short peak, a note");
    gj_free(r);
    snprintf(buf, sizeof(buf), tmpl, 12, 0LL, 195LL);
    r = mk(buf);
    CHECK(warning(r, "POWER_LIMIT_IMPLAUSIBLE") != NULL, "idle reading 0, limit 0.195 W: implausible limit");
    gj_free(r);
    snprintf(buf, sizeof(buf), tmpl, 8, 40LL, 180LL);
    r = mk(buf);
    CHECK(!gj_get(r, "warnings")->count || (!warning(r, "POWER_LIMIT_IMPLAUSIBLE") && !warning(r, "POWER_LIMIT_UNIT_SUSPECT")),
          "whole watts: 40 W of 180 W is fine");
    gj_free(r);
    r = mk("{\"sensors\": {\"status\": \"ok\", \"objects\": [{\"id\": \"s\", \"association\": \"relation\", \"entries\": "
           "[{\"id\": \"Temperature\", \"kind\": \"reading\", \"unit_code\": 9, \"value\": 45, \"max\": 0, \"status\": \"ok\"}]}]}}");
    CHECK(warning(r, "TEMPERATURE_UNIT_SUSPECT") != NULL, "45 millicelsius looks like whole degrees");
    gj_free(r);
}

static void test_adapters_030(void)
{
    gj *r = load("synthetic-gm204-030.json"), *old;
    struct gi_fact f[GI_MAX_FACTS];
    int n, i, power = 0, board = 0, vbios = 0, bus = 0;
    char *text;
    gi_analyse(r);
    CHECK(warning(r, "PIXEL_CLOCK_UNIT_KHZ") && warning(r, "MODES_PIXEL_CLOCK_UNIT_KHZ") &&
          warning(r, "POWER_LIMIT_UNIT_SUSPECT"), "0.3.0 GM204 report: both nvgfx unit findings");
    CHECK(warning(r, "PCIE_LINK_SLOWER") != NULL, "idle Gen1 link noted");
    CHECK(!warning(r, "MEMORY_DIFFERS_FROM_REFERENCE"), "4096 MiB matches the reference");
    n = gi_adapter_facts(r, 0, f, GI_MAX_FACTS);
    for (i = 0; i < n; i++)
    {
        if (!strcmp(f[i].label, "Board power") && strstr(f[i].value, "0.195 W"))
            power = 1;
        if (!strcmp(f[i].label, "Board") && strstr(f[i].value, "MSI") && strstr(f[i].source, "pci.ids"))
            board = 1;
        if (!strcmp(f[i].label, "VBIOS") && !f[i].available)
            vbios = 1;
        if (!strcmp(f[i].label, "Bus interface") && !strcmp(f[i].source, "PCI config"))
            bus = 1;
    }
    CHECK(power && board && vbios && bus, "card facts: raw power limit, board maker, VBIOS missing, link source");
    text = gi_text_report(r, NULL);
    CHECK(text && strstr(text, "Graphics card") && strstr(text, "PCIe Gen3 x16 @ PCIe Gen1 x16") &&
          strstr(text, "pixel_clock_hz=148500"), "text: card section, link and the warning's values");
    CHECK(text && !strstr(text, "\xe2\x80\x94"), "no em dash");
    free(text);

    /* compared with the same card after both fixes and at full link speed */
    old = load("synthetic-gm204-030.json");
    {
        gj *s = gj_get(gj_at(gj_get(old, "screens"), 0), "timing");
        gj *p = gj_get(gj_at(gj_path(old, "pci.display_controllers"), 0), "pcie");
        gj_put(gj_get(s, "sync"), "pixel_clock_hz", gj_int(148500000));
        gj_put(p, "current_speed", gj_int(3));
        gj_put(p, "current_width", gj_int(8));
        gi_analyse(old);
        {
            gj *c = gi_compare(old, r);
            const gj *x;
            int clk = 0, link = 0;
            for (x = gj_get(c, "changes") ? gj_get(c, "changes")->first : NULL; x; x = x->next)
            {
                const char *fl = gj_get_s(x, "field");
                if (fl && !strcmp(fl, "pixel_clock_hz"))
                    clk = 1;
                if (fl && !strcmp(fl, "PCIe link now") && strstr(gj_get_s(x, "good"), "PCIe Gen3 x8"))
                    link = 1;
            }
            CHECK(clk && link, "comparison shows the pixel clock and the link change");
            gj_free(c);
        }
    }
    gj_free(old);
    gj_free(r);
}

static void test_inventory(void)
{
    gj *r;
    struct gi_fact f[GI_MAX_FACTS];
    int n, i, nodrv = 0, virt = 0;
    /* two identical cards, one without a driver, plus an emulated VGA */
    r = mk("{\"pci\": {\"status\": \"ok\", \"display_controllers\": ["
           "{\"address\": \"01:00.0\", \"vendor_id\": \"0x10de\", \"product_id\": \"0x13ba\", \"subsystem_vendor_id\": \"0x10de\", "
           "\"subsystem_id\": \"0x1097\", \"kind\": \"physical\", \"drivers\": [\"nvgfx.hidd (driver:0)\"]},"
           "{\"address\": \"02:00.0\", \"vendor_id\": \"0x10de\", \"product_id\": \"0x13ba\", \"subsystem_vendor_id\": \"0x10de\", "
           "\"subsystem_id\": \"0x1097\", \"kind\": \"physical\", \"drivers\": []},"
           "{\"address\": \"00:02.0\", \"vendor_id\": \"0x1234\", \"product_id\": \"0x1111\", \"kind\": \"virtual\", "
           "\"kind_basis\": \"QEMU standard VGA (Bochs display interface)\", \"drivers\": []}]},"
           "\"drivers\": [{\"id\": \"driver:0\", \"name\": \"nvgfx.hidd\", \"pci\": [\"01:00.0\"], \"memory\": {\"total\": "
           "{\"status\": \"unavailable\", \"reason\": \"not reported\"}}}],"
           "\"sensors\": {\"status\": \"ok\", \"objects\": [{\"id\": \"sensor:0\", \"association\": \"relation\", "
           "\"monitors\": [{\"kind\": \"pci\", \"pci\": \"02:00.0\"}], \"entries\": [{\"id\": \"Temperature\", \"kind\": "
           "\"reading\", \"unit_code\": 9, \"value\": 51000, \"status\": \"ok\"}]}]}}");
    CHECK(gi_adapter_count(r) == 3, "three adapters");
    CHECK(warning(r, "IDENTICAL_ADAPTERS") != NULL, "identical cards noted");
    CHECK(count_warning(r, "ADAPTER_UNCLAIMED") == 2, "second card and the emulated VGA unclaimed");
    n = gi_adapter_facts(r, 1, f, GI_MAX_FACTS);
    for (i = 0; i < n; i++)
    {
        if (!strcmp(f[i].label, "Driver") && !f[i].available)
            nodrv = 1;
        if (!strcmp(f[i].label, "Temperature") && strstr(f[i].value, "51 C"))
            nodrv++;
    }
    CHECK(nodrv == 2, "card without driver: no driver, but its own sensor by relation");
    n = gi_adapter_facts(r, 0, f, GI_MAX_FACTS);
    for (i = 0; i < n; i++)
        if (!strcmp(f[i].label, "Temperature"))
            nodrv = 99;
    CHECK(nodrv == 2, "the first card does not get the second card's sensor");
    n = gi_adapter_facts(r, 2, f, GI_MAX_FACTS);
    for (i = 0; i < n; i++)
        if (!strcmp(f[i].label, "Kind") && strstr(f[i].value, "virtual: QEMU"))
            virt = 1;
    CHECK(virt, "emulated VGA shown as virtual");
    CHECK(gi_virtual_device(0x1af4, 0x1050) && gi_virtual_device(0x15ad, 0x0405) && !gi_virtual_device(0x10de, 0x13c0) &&
          !gi_virtual_device(0x1234, 0x2222), "virtual devices by vendor and device ID only");
    gj_free(r);

    /* hosted or no PCI: one entry from the driver */
    r = mk("{\"pci\": {\"status\": \"unavailable\", \"reason\": \"no PCI bus\"}, \"drivers\": [{\"id\": \"driver:0\", "
           "\"name\": \"cocoa.hidd\", \"hardware_name\": \"Hosted display\"}]}");
    CHECK(gi_adapter_count(r) == 1, "no PCI: the driver is the only entry");
    n = gi_adapter_facts(r, 0, f, GI_MAX_FACTS);
    CHECK(n > 0 && strstr(f[0].value, "Hosted display"), "named after the driver");
    gj_free(r);
}

static void test_specdb(void)
{
    static const char db[] =
        "# GPUInfo reference specifications\n# version 2026-12-14\n\n"
        "[10de:13c0]\nchip: GM204\nmemory_size_mib: 4096\nboost_clock: 1216 MHz\nsource: chip page\n\n"
        "[10de:13c0 1462:3170]\nboost_clock: 1253 MHz\nsource: board page\n\n"
        "[bad line\nnot a field\n: empty key\nkey with space: x\n\n"
        "[10de:13ba]\nchip: GM107\n";
    gj *a = gi_specdb_lookup(db, 0x10de, 0x13c0, 0x1462, 0x3170), *b = gi_specdb_lookup(db, 0x10de, 0x13c0, 0x10de, 0x1131);
    gj *c = gi_specdb_lookup(db, 0x1002, 0x67df, 0, 0), *d = gi_specdb_lookup(db, 0x10de, 0x13ba, 0, 0);
    CHECK(a && !strcmp(gj_get_s(gj_get(a, "fields"), "boost_clock"), "1253 MHz") &&
          !strcmp(gj_get_s(gj_get(a, "fields"), "chip"), "GM204") && strstr(gj_get_s(a, "match"), "board") &&
          gj_get(a, "sources")->count == 2, "board record adds to and replaces the chip record");
    CHECK(b && !strcmp(gj_get_s(gj_get(b, "fields"), "boost_clock"), "1216 MHz") && strstr(gj_get_s(b, "match"), "chip"),
          "another board gets only the chip record");
    CHECK(!c, "unknown device: no reference data");
    CHECK(d && gj_get(d, "fields")->count == 1, "malformed lines ignored");
    CHECK(a && !strcmp(gj_get_s(a, "database_version"), "2026-12-14"), "database version read");
    CHECK(!gi_specdb_lookup(NULL, 0x10de, 0x13c0, 0, 0), "no database: nothing");
    {
        /* the file shipped in the package */
        char path[600], *text;
        FILE *f;
        long n;
        snprintf(path, sizeof(path), "%s/../../packaging/Data/gpu-specs.txt", dir);
        f = fopen(path, "rb");
        CHECK(f != NULL, "shipped gpu-specs.txt found");
        if (f)
        {
            gj *g;
            fseek(f, 0, SEEK_END);
            n = ftell(f);
            fseek(f, 0, SEEK_SET);
            text = calloc(1, (size_t)n + 1);
            if (fread(text, 1, (size_t)n, f) != (size_t)n)
                n = 0;
            fclose(f);
            g = gi_specdb_lookup(text, 0x10de, 0x13c0, 0x10de, 0x1131);
            CHECK(g && !strcmp(gj_get_s(gj_get(g, "fields"), "chip"), "GM204") && gj_get(g, "sources")->count >= 1,
                  "shipped data: GTX 980 with sources");
            gj_free(g);
            g = gi_specdb_lookup(text, 0x10de, 0x1b80, 0x10de, 0x119e);
            CHECK(g && !strcmp(nz_s(gj_path(g, "fields.name")), "GeForce GTX 1080") &&
                  !strcmp(nz_s(gj_path(g, "fields.memory_bandwidth")), "320 GB/s"), "shipped data: GTX 1080");
            gj_free(g);
            g = gi_specdb_lookup(text, 0x1af4, 0x1050, 0x1af4, 0x1100);
            CHECK(g && strstr(nz_s(gj_path(g, "fields.kind")), "paravirtual") && !gj_path(g, "fields.memory_size_mib"),
                  "shipped data: virtio GPU, no memory size");
            gj_free(g);
            g = gi_specdb_lookup(text, 0x1002, 0x67df, 0x1002, 0x0b37);
            CHECK(g && strstr(nz_s(gj_path(g, "fields.name")), "580") && !gj_path(g, "fields.memory_size_mib"),
                  "shipped data: a shared AMD ID gives names only");
            gj_free(g);
            free(text);
        }
    }
    gj_free(a);
    gj_free(b);
    gj_free(d);
}

static void test_old_reports(void)
{
    static const char *const files[] =
    {
        "synthetic-gm204.json", "synthetic-two-gm204.json", "synthetic-good-probe.json", "synthetic-virgl-counters.json", NULL
    };
    int i;
    for (i = 0; files[i]; i++)
    {
        gj *r = load(files[i]);
        char *text;
        struct gi_fact f[GI_MAX_FACTS];
        char what[160];
        gi_analyse(r);
        text = gi_text_report(r, NULL);
        snprintf(what, sizeof(what), "%s (0.1/0.2 report): analysed, card section, no link or timing claims", files[i]);
        CHECK(text && strstr(text, "Graphics card") && !warning(r, "PCIE_LINK_DOWN") && !warning(r, "TIMING_INCOMPLETE") &&
              !warning(r, "PIXEL_CLOCK_UNIT_KHZ") && (gi_adapter_count(r) == 0 || gi_adapter_facts(r, 0, f, GI_MAX_FACTS) > 3),
              what);
        free(text);
        gj_free(r);
    }
}

static void test_screen_geometry(void)
{
    gj *r = mk("{\"screens\": [{\"public_name\": \"A\", \"width\": 1920, \"height\": 1080, \"pixel_format\": \"BGRA32\", "
               "\"bytes_per_pixel\": 4, \"bytes_per_row\": 4096, \"bitmap_width\": 1920, \"bitmap_height\": 1080, \"depth\": 24},"
               "{\"public_name\": \"B\", \"width\": 800, \"height\": 600, \"pixel_format\": \"RGB16\", "
               "\"bytes_per_pixel\": 4, \"bytes_per_row\": 3200, \"bitmap_width\": 640, \"bitmap_height\": 480, \"depth\": 16}]}");
    CHECK(warning(r, "SCREEN_ROW_TOO_SHORT") && !strcmp(gj_get_s(warning(r, "SCREEN_ROW_TOO_SHORT"), "subject"), "A"),
          "4096-byte rows for 1920 BGRA32 pixels");
    CHECK(warning(r, "SCREEN_FORMAT_BPP_MISMATCH") && warning(r, "SCREEN_BITMAP_SMALLER"), "RGB16 with 4 bytes, small bitmap");
    gj_free(r);
}

/* Cases from the first GTX 980 report (2026-12-14), rebuilt as synthetic data */
static void test_tester_20261214(void)
{
    struct gi_fact f[GI_MAX_FACTS];
    int n, i, screen = 0;
    static const char *probe_tmpl = "{\"mode\": \"%s\", \"status\": \"pass\", \"scanout\": {\"query\": \"ok\", "
        "\"active\": %s, \"on_plane\": %s}, \"tests\": [{\"name\": \"presentation\", \"result\": \"%s\"}, "
        "{\"name\": \"resize-cycles\", \"result\": \"%s\"}, {\"name\": \"frame-sequence\", \"result\": \"%s\"}]}";
    char on[400], off[400], buf[1600];
    gj *r;
    /* the screen's driver written twice, null first: the last one counts */
    r = mk("{\"pci\": {\"status\": \"ok\", \"display_controllers\": [{\"address\": \"01:00.0\", \"drivers\": "
           "[\"NVGfx (driver:1)\"]}]}, \"drivers\": [{\"id\": \"driver:1\", \"name\": \"NVGfx\", \"pci\": "
           "[\"01:00.0\"]}], \"screens\": [{\"public_name\": \"Workbench\", \"default\": true, \"width\": 1920, "
           "\"height\": 1080, \"depth\": 24, \"driver\": null, \"driver\": \"driver:1\"}]}");
    n = gi_adapter_facts(r, 0, f, GI_MAX_FACTS);
    for (i = 0; i < n; i++)
        if (!strcmp(f[i].label, "Screen") && strstr(f[i].value, "1920x1080"))
            screen = 1;
    CHECK(screen, "repeated key: the screen is tied to the card");
    gj_free(r);

    /* scan-out on a plane (inconclusive), scan-out off passes */
    snprintf(on, sizeof(on), probe_tmpl, "system", "true", "true", "inconclusive", "inconclusive", "inconclusive");
    snprintf(off, sizeof(off), probe_tmpl, "off", "false", "false", "pass", "pass", "pass");
    snprintf(buf, sizeof(buf), "{\"probe\": %s, \"probe_modes\": [%s]}", on, off);
    r = mk(buf);
    {
        const gj *d = gj_get(r, "render_diagnosis"), *x;
        int eye = 0, unverified = 0;
        for (x = d ? d->first : NULL; x; x = x->next)
        {
            if (!strcmp(gj_get_s(x, "code"), "SCANOUT_CHECK_BY_EYE"))
                eye = 1;
            if (!strcmp(gj_get_s(x, "code"), "SCANOUT_UNVERIFIED"))
                unverified = 1;
        }
        CHECK(eye && !unverified, "plane with scan-out, right without: check by eye, not 'could not verify'");
    }
    gj_free(r);

    /* usable memory a little below the reference size is not reported */
    r = mk("{\"pci\": {\"status\": \"ok\", \"display_controllers\": [{\"address\": \"01:00.0\", \"reference\": "
           "{\"fields\": {\"memory_size_mib\": \"4096\"}}}]}, \"drivers\": [{\"id\": \"driver:1\", \"pci\": [\"01:00.0\"], "
           "\"memory\": {\"total\": {\"value\": 4286492672, \"status\": \"ok\"}, \"addressable_total\": {\"value\": "
           "1099511308288, \"status\": \"ok\"}}}]}");
    CHECK(!warning(r, "MEMORY_DIFFERS_FROM_REFERENCE"), "4087.9 MiB against 4096 MiB: no note");
    CHECK(warning(r, "GFX_MEMORY_ADDRESSABLE_ABOVE_TOTAL") &&
          !strcmp(gj_get_s(warning(r, "GFX_MEMORY_ADDRESSABLE_ABOVE_TOTAL"), "severity"), "info"),
          "nvgfx GART size as addressable memory: a note, not a warning");
    gj_free(r);
}

/*** Configuration space: bounds and invalid registers ***********************/

/* 4 KiB of simulated configuration space; reads outside are recorded */
struct simcfg
{
    unsigned char b[4096];
    unsigned max_read;      /* highest offset read + 3 */
    int out_of_range;
};

static unsigned long sim_read32(void *ud, unsigned off)
{
    struct simcfg *c = ud;
    if (off + 3 > c->max_read)
        c->max_read = off + 3;
    if (off > 4092)
    {
        c->out_of_range = 1;
        return 0xffffffffUL;
    }
    return (unsigned long)c->b[off] | ((unsigned long)c->b[off + 1] << 8) | ((unsigned long)c->b[off + 2] << 16) |
           ((unsigned long)c->b[off + 3] << 24);
}

static void sim_put32(struct simcfg *c, unsigned off, unsigned long v)
{
    c->b[off] = (unsigned char)v;
    c->b[off + 1] = (unsigned char)(v >> 8);
    c->b[off + 2] = (unsigned char)(v >> 16);
    c->b[off + 3] = (unsigned char)(v >> 24);
}

static void sim_init(struct simcfg *c, struct gi_cfg *io, int ext)
{
    memset(c, 0, sizeof(*c));
    io->read32 = sim_read32;
    io->ud = c;
    io->extended = ext;
}

static const char *st_of(const gj *o)
{
    return gj_get_s(o, "status") ? gj_get_s(o, "status") : "";
}

static void test_config_bounds(void)
{
    struct simcfg c;
    struct gi_cfg io;
    gj *e, *p;
    const char *basis;

    /* QEMU's virtio GPU behind a Q35 root port: capability 0x40, version 2,
       Link Capabilities 0x00000411, Link Status 0x0011 (read 2026-12-19) */
    sim_init(&c, &io, 1);
    sim_put32(&c, 0x40, 0x00020010);
    sim_put32(&c, 0x4c, 0x00000411);
    sim_put32(&c, 0x50, 0x00110000);
    e = gj_obj();
    p = gj_set_obj(e, "pcie");
    CHECK(gi_pcie_read_link(&io, 0x40, p) && !strcmp(st_of(p), "ok"), "QEMU root port device: link decoded");
    {
        long long ms = 0, mw = 0, cs = 0, cw = 0;
        gj_get_i(p, "max_speed", &ms);
        gj_get_i(p, "max_width", &mw);
        gj_get_i(p, "current_speed", &cs);
        gj_get_i(p, "current_width", &cw);
        CHECK(ms == 1 && mw == 1 && cs == 1 && cw == 1, "2.5 GT/s x1 from 0x411 and 0x0011");
    }
    CHECK(c.max_read <= 0x6f, "no read past the version 2 structure");
    gj_free(e);

    /* A PCI Express capability at 0xfc would read up to 0x12f */
    sim_init(&c, &io, 1);
    sim_put32(&c, 0xfc, 0x00020010);
    e = gj_obj();
    p = gj_set_obj(e, "pcie");
    gi_pcie_read_link(&io, 0xfc, p);
    CHECK(!strcmp(st_of(p), "invalid"), "capability at 0xfc: invalid");
    CHECK(c.max_read == 0, "capability at 0xfc: nothing read");
    gj_free(e);

    /* Version 2 at 0xd4: the v1 part fits, LinkCap2 at 0x100 does not */
    sim_init(&c, &io, 1);
    sim_put32(&c, 0xd4, 0x00020010);
    e = gj_obj();
    p = gj_set_obj(e, "pcie");
    gi_pcie_read_link(&io, 0xd4, p);
    CHECK(!strcmp(st_of(p), "invalid") && c.max_read < 0x100, "version 2 at 0xd4: invalid, no read past 0xff");
    gj_free(e);

    /* Unknown capability version */
    sim_init(&c, &io, 1);
    sim_put32(&c, 0x40, 0x00070010);
    e = gj_obj();
    p = gj_set_obj(e, "pcie");
    gi_pcie_read_link(&io, 0x40, p);
    CHECK(!strcmp(st_of(p), "invalid"), "capability version 7: invalid");
    gj_free(e);

    /* All ones */
    sim_init(&c, &io, 1);
    memset(c.b, 0xff, sizeof(c.b));
    e = gj_obj();
    p = gj_set_obj(e, "pcie");
    gi_pcie_read_link(&io, 0x40, p);
    CHECK(!strcmp(st_of(p), "unreadable"), "all ones: unreadable");
    gi_pci_read_rebar(&io, e);
    CHECK(!strcmp(st_of(gj_get(e, "resizable_bar")), "unreadable"), "all ones in the extended space: unreadable");
    gj_free(e);

    /* Resizable BAR at 0xffc would read 0x1004 */
    sim_init(&c, &io, 1);
    sim_put32(&c, 0x100, 0xffc00001);   /* AER, next 0xffc */
    sim_put32(&c, 0xffc, 0x00010015);   /* Resizable BAR */
    e = gj_obj();
    gi_pci_read_rebar(&io, e);
    CHECK(!strcmp(st_of(gj_get(e, "resizable_bar")), "invalid") && !c.out_of_range && c.max_read <= 0xfff,
          "Resizable BAR at 0xffc: invalid, no read past 0xfff");
    gj_free(e);

    /* Six entries that would run past the end */
    sim_init(&c, &io, 1);
    sim_put32(&c, 0x100, 0x00010015 | (0xfd0UL << 20));
    sim_put32(&c, 0xfd0, 0x00010015);
    sim_put32(&c, 0xfd8, 0x000000c0);   /* 6 BARs */
    e = gj_obj();
    gi_pci_read_rebar(&io, e);
    CHECK(!strcmp(st_of(gj_get(e, "resizable_bar")), "invalid") && c.max_read <= 0xfff, "six entries past the end: invalid");
    gj_free(e);
    /* ...the first capability was the Resizable BAR at 0x100 already: */
    sim_init(&c, &io, 1);
    sim_put32(&c, 0x100, 0x00010015);
    sim_put32(&c, 0x104, 0x00000100);   /* supports 16 MiB only */
    sim_put32(&c, 0x108, 0xff003f20);   /* 1 BAR, index 0, size field 0x3f, high bits set */
    e = gj_obj();
    gi_pci_read_rebar(&io, e);
    {
        const gj *b = gj_at(gj_path(e, "resizable_bar.bars"), 0);
        long long cur = 0, code = 0;
        gj_get_i(b, "current_size", &cur);
        gj_get_i(b, "size_code", &code);
        CHECK(code == 31 && cur == (1048576LL << 31), "size field masked to 5 bits: code 31, 2 PiB, no 64 PiB");
    }
    gj_free(e);

    /* Zero and seven BARs; index above 5 */
    sim_init(&c, &io, 1);
    sim_put32(&c, 0x100, 0x00010015);
    sim_put32(&c, 0x108, 0x00000000);
    e = gj_obj();
    gi_pci_read_rebar(&io, e);
    CHECK(!strcmp(st_of(gj_get(e, "resizable_bar")), "invalid"), "zero BARs listed: invalid");
    gj_free(e);
    sim_init(&c, &io, 1);
    sim_put32(&c, 0x100, 0x00010015);
    sim_put32(&c, 0x108, 0x000000e6);   /* 7 BARs, index 6 */
    e = gj_obj();
    gi_pci_read_rebar(&io, e);
    CHECK(!strcmp(st_of(gj_get(e, "resizable_bar")), "invalid"), "seven BARs listed: invalid");
    gj_free(e);
    sim_init(&c, &io, 1);
    sim_put32(&c, 0x100, 0x00010015);
    sim_put32(&c, 0x108, 0x00000026);   /* 1 BAR, index 6 */
    e = gj_obj();
    gi_pci_read_rebar(&io, e);
    CHECK(!strcmp(st_of(gj_at(gj_path(e, "resizable_bar.bars"), 0)), "invalid"), "BAR index 6: entry invalid");
    gj_free(e);

    /* A loop in the extended list, and a pointer below 0x100 */
    sim_init(&c, &io, 1);
    sim_put32(&c, 0x100, 0x14000001);   /* next 0x140 */
    sim_put32(&c, 0x140, 0x10000002);   /* next 0x100 */
    e = gj_obj();
    gi_pci_read_rebar(&io, e);
    CHECK(!strcmp(st_of(gj_get(e, "resizable_bar")), "invalid") &&
          strstr(gj_get_s(gj_get(e, "resizable_bar"), "reason"), "returns"), "looping list: invalid");
    gj_free(e);
    sim_init(&c, &io, 1);
    sim_put32(&c, 0x100, 0x08000001);   /* next 0x080 */
    e = gj_obj();
    gi_pci_read_rebar(&io, e);
    CHECK(!strcmp(st_of(gj_get(e, "resizable_bar")), "invalid"), "pointer below 0x100: invalid");
    gj_free(e);
    sim_init(&c, &io, 1);
    e = gj_obj();
    gi_pci_read_rebar(&io, e);
    CHECK(!strcmp(st_of(gj_get(e, "resizable_bar")), "absent"), "no extended capabilities: absent");
    gj_free(e);
    sim_init(&c, &io, 0);
    e = gj_obj();
    gi_pci_read_rebar(&io, e);
    CHECK(!strcmp(st_of(gj_get(e, "resizable_bar")), "unavailable") && c.max_read == 0,
          "no extended access: unavailable, nothing read");
    gj_free(e);

    /* MSI reserved codes, MSI at 0xfc stays inside */
    sim_init(&c, &io, 1);
    sim_put32(&c, 0xfc, 0x00fe0005);    /* MMC 7, MME 7 */
    e = gj_obj();
    gi_pci_read_msi(&io, 0xfc, 0, e);
    CHECK(!gj_path(e, "msi.vectors_capable") && gj_path(e, "msi.vectors_capable_code") && c.max_read <= 0xff,
          "MSI reserved codes kept raw, no vector count");
    gj_free(e);

    /* Line interrupt: pin, line and the Command register's INTx disable */
    sim_init(&c, &io, 1);
    sim_put32(&c, 0x04, 0x00000407);
    sim_put32(&c, 0x3c, 0x0000010b);
    e = gj_obj();
    gi_pci_read_intx(&io, e);
    CHECK(!strcmp(nz_s(gj_path(e, "intx.pin")), "INTA") && gj_is_true(gj_path(e, "intx.disabled_by_command")),
          "INTA, disabled in the Command register");
    gj_free(e);

    /* Kind of device */
    CHECK(!strcmp(gi_device_kind(0x1af4, 0x1050, 0x1af4, 0x1100, &basis), "virtual"), "virtio GPU: virtual");
    CHECK(!strcmp(gi_device_kind(0x1013, 0x00b8, 0x1af4, 0x1100, &basis), "virtual"),
          "QEMU Cirrus with a real vendor ID: virtual by its subsystem");
    CHECK(!strcmp(gi_device_kind(0x10de, 0x13c0, 0x1458, 0x3679, &basis), "likely physical"), "GTX 980: likely physical");
    CHECK(!strcmp(gi_device_kind(0x1234, 0x5678, 0, 0, &basis), "unknown"), "unknown vendor: unknown");
}

static void test_review_cases(void)
{
    gj *r, *a, *b, *c;
    const gj *w, *x;
    char buf[96];
    int n;

    /* PCI_CONFIG_INVALID from an invalid structure */
    r = mk("{\"schema\": \"gpuinfo-report\", \"schema_version\": 1, \"pci\": {\"status\": \"ok\", \"display_controllers\": "
           "[{\"address\": \"01:00.0\", \"vendor_id\": \"0x10de\", \"product_id\": \"0x13c0\", \"pci_express\": true, "
           "\"resizable_bar\": {\"status\": \"invalid\", \"reason\": \"the capability lists 0 BARs at 0x100\"}}]}}");
    CHECK(warning(r, "PCI_CONFIG_INVALID"), "invalid Resizable BAR reported");
    gj_free(r);

    /* #2754 explained by kHz, but the display counts 144 Hz */
    r = screen_report(148500, 2200, 1125, 3, 1000000000LL / 148500, 144000);
    CHECK(warning(r, "PIXEL_CLOCK_UNIT_KHZ"), "kHz clock with a 144 Hz count: unit still reported");
    w = warning(r, "REFRESH_MISMATCH");
    CHECK(w && strstr(gj_get_s(w, "message"), "unit corrected") && strstr(gj_get_s(w, "message"), "144.00 Hz"),
          "kHz clock with a 144 Hz count: the remaining difference reported");
    CHECK(!strstr(gj_get_s(warning(r, "PIXEL_CLOCK_UNIT_KHZ"), "message"), "agrees"),
          "the unit finding does not claim the count agrees");
    gj_free(r);
    r = screen_report(148500, 2200, 1125, 3, 1000000000LL / 148500, 60000);
    CHECK(!warning(r, "REFRESH_MISMATCH") && strstr(gj_get_s(warning(r, "PIXEL_CLOCK_UNIT_KHZ"), "message"), "agrees"),
          "kHz clock with a 60 Hz count: count agrees, no mismatch");
    gj_free(r);

    /* Mode name evidence */
    CHECK(gi_name_refresh_hz("NV:1920x1080@60") == 60 && gi_name_refresh_hz("NV:1920x1080@") == 0 &&
          gi_name_refresh_hz("1024x768") == 0 && gi_name_refresh_hz("x@60Hz") == 0, "rate parsed from mode names");
    r = screen_report(148500000, 2200, 1125, 3, 6, -1);
    gj_put((gj *)gj_get(gj_get(gj_at(gj_get(r, "screens"), 0), "timing"), "sync"), "description",
           gj_str("NV:1920x1080@75"));

    gi_analyse(r);
    CHECK(warning(r, "MODE_NAME_REFRESH_DIFFERS"), "figures 60 Hz, name 75 Hz: noted");
    gj_free(r);

    /* A count from a display that may show another screen is not compared */
    r = screen_report(148500000, 2200, 1125, 3, 6, 144000);
    gj_put((gj *)gj_get(gj_get(gj_at(gj_get(r, "screens"), 0), "timing"), "measured"), "screen_shown_unknown",
           gj_bool(1));

    gi_analyse(r);
    CHECK(!warning(r, "REFRESH_MISMATCH"), "screen maybe hidden: no mismatch from the count");
    gj_free(r);

    /* Sync flags 0 */
    gi_sync_flags_text(buf, sizeof(buf), 0);
    CHECK(strstr(buf, "no flags set") && !strstr(buf, "-hsync"), "flags 0 not shown as negative polarity");

    /* Edge-aligned measurement error over 1 s at 60 Hz: about 0.12 Hz */
    CHECK(gi_measure_tolerance_mhz(60000, 1000, 1) <= 250 && gi_measure_tolerance_mhz(60000, 500, 0) == 2000,
          "measurement error: aligned 0.24 Hz, unaligned one frame");

    /* BARs compared in both directions */
    a = mk("{\"schema\": \"gpuinfo-report\", \"schema_version\": 1, \"pci\": {\"display_controllers\": [{\"address\": "
           "\"01:00.0\", \"vendor_id\": \"0x10de\", \"product_id\": \"0x13c0\", \"subsystem_vendor_id\": \"0x1458\", "
           "\"subsystem_id\": \"0x3679\", \"bars\": [{\"index\": 0, \"size\": 16777216, \"kind\": \"memory\"}]}]}}");
    b = mk("{\"schema\": \"gpuinfo-report\", \"schema_version\": 1, \"pci\": {\"display_controllers\": [{\"address\": "
           "\"01:00.0\", \"vendor_id\": \"0x10de\", \"product_id\": \"0x13c0\", \"subsystem_vendor_id\": \"0x1458\", "
           "\"subsystem_id\": \"0x3679\", \"bars\": [{\"index\": 0, \"size\": 16777216, \"kind\": \"memory\"}, "
           "{\"index\": 1, \"size\": 268435456, \"kind\": \"memory\", \"address_64bit\": true}]}]}}");
    c = gi_compare(a, b);
    for (n = 0, x = gj_get(c, "changes") ? gj_get(c, "changes")->first : NULL; x; x = x->next)
        n += gj_get_s(x, "field") && !strcmp(gj_get_s(x, "field"), "BAR 1 size");
    CHECK(n == 1, "A to B: the added BAR is found");
    gj_free(c);
    c = gi_compare(b, a);
    for (n = 0, x = gj_get(c, "changes") ? gj_get(c, "changes")->first : NULL; x; x = x->next)
        n += gj_get_s(x, "field") && !strcmp(gj_get_s(x, "field"), "BAR 1 size");
    CHECK(n == 1, "B to A: the removed BAR is found");
    gj_free(c);
    gj_free(a);
    gj_free(b);

    /* Card view: measured rate without a computed one; VRAM in use */
    r = mk("{\"schema\": \"gpuinfo-report\", \"schema_version\": 1, \"pci\": {\"display_controllers\": [{\"address\": "
           "\"01:00.0\", \"vendor_id\": \"0x10de\", \"product_id\": \"0x13c0\", \"kind\": \"likely physical\"}]}, "
           "\"drivers\": [{\"id\": \"driver:0\", \"name\": \"nvgfx.hidd\", \"pci\": [\"01:00.0\"], \"memory\": "
           "{\"total\": {\"status\": \"ok\", \"value\": 4294967296}, \"free\": {\"status\": \"ok\", \"value\": "
           "3221225472}}}], \"screens\": [{\"public_name\": \"Workbench\", \"default\": true, \"driver\": \"driver:0\", "
           "\"width\": 1920, \"height\": 1080, \"depth\": 24, \"timing\": {\"measured\": {\"status\": \"ok\", "
           "\"refresh_mhz\": 60010, \"interval_ms\": 1000, \"frames\": 60}}}]}");
    {
        struct gi_fact f[GI_MAX_FACTS];
        int k, nf = gi_adapter_facts(r, 0, f, GI_MAX_FACTS), hz = 0, vram = 0;
        for (k = 0; k < nf; k++)
        {
            if (!strcmp(f[k].label, "Screen") && strstr(f[k].value, "60.01 Hz counted"))
                hz = 1;
            if (!strcmp(f[k].label, "Video memory") && strstr(f[k].value, "in use"))
                vram = 1;
        }
        CHECK(hz, "card view keeps the counted rate when the mode gives none");
        CHECK(vram, "card view shows memory in use as total minus free");
    }
    gj_free(r);
}

static void test_sensor_providers(void)
{
    gj *a, *b, *c;
    const gj *x;
    int ab = 0, ba = 0, n;
    const char *one = "{\"schema\": \"gpuinfo-report\", \"schema_version\": 1, \"sensors\": {\"status\": \"ok\", \"objects\": ["
        "{\"id\": \"sensor:0\", \"hardware_name\": \"GM204\", \"class\": \"hidd.telemetry\", \"association\": \"relation\", "
        "\"monitors\": [{\"pci\": \"01:00.0\"}], \"entries\": [{\"id\": \"Core\", \"kind\": \"reading\", \"unit\": \"celsius\", "
        "\"value\": 40, \"max\": 100}%s]}]}}";
    char buf[1200];
    snprintf(buf, sizeof(buf), one, "");
    a = mk(buf);
    snprintf(buf, sizeof(buf), one, ", {\"id\": \"Fan\", \"kind\": \"reading\", \"unit\": \"rpm\", \"value\": 900, \"max\": 3000}");
    b = mk(buf);
    c = gi_compare(a, b);
    for (x = gj_get(c, "changes") ? gj_get(c, "changes")->first : NULL; x; x = x->next)
        ab += gj_get_s(x, "field") && !strcmp(gj_get_s(x, "field"), "Fan");
    gj_free(c);
    c = gi_compare(b, a);
    for (x = gj_get(c, "changes") ? gj_get(c, "changes")->first : NULL; x; x = x->next)
        ba += gj_get_s(x, "field") && !strcmp(gj_get_s(x, "field"), "Fan");
    gj_free(c);
    CHECK(ab == 1 && ba == 1, "an added sensor entry is found in both directions");
    gj_free(a);
    gj_free(b);

    /* Two identical unassigned providers: told apart by order, reported once */
    a = mk("{\"schema\": \"gpuinfo-report\", \"schema_version\": 1, \"sensors\": {\"status\": \"ok\", \"objects\": ["
           "{\"id\": \"sensor:0\", \"hardware_name\": \"ACPI zone\", \"class\": \"hidd.telemetry\", \"association\": \"none\", "
           "\"entries\": [{\"id\": \"Temp\", \"kind\": \"reading\", \"unit\": \"celsius\", \"value\": 30, \"max\": 90}]},"
           "{\"id\": \"sensor:1\", \"hardware_name\": \"ACPI zone\", \"class\": \"hidd.telemetry\", \"association\": \"none\", "
           "\"entries\": [{\"id\": \"Temp\", \"kind\": \"reading\", \"unit\": \"celsius\", \"value\": 31, \"max\": 95}]}]}}");
    CHECK(count_warning(a, "IDENTICAL_SENSOR_PROVIDERS") == 1, "identical providers reported once");
    b = mk("{\"schema\": \"gpuinfo-report\", \"schema_version\": 1, \"sensors\": {\"status\": \"ok\", \"objects\": ["
           "{\"id\": \"sensor:0\", \"hardware_name\": \"ACPI zone\", \"class\": \"hidd.telemetry\", \"association\": \"none\", "
           "\"entries\": [{\"id\": \"Temp\", \"kind\": \"reading\", \"unit\": \"celsius\", \"value\": 30, \"max\": 90}]},"
           "{\"id\": \"sensor:1\", \"hardware_name\": \"ACPI zone\", \"class\": \"hidd.telemetry\", \"association\": \"none\", "
           "\"entries\": [{\"id\": \"Temp\", \"kind\": \"reading\", \"unit\": \"celsius\", \"value\": 31, \"max\": 80}]}]}}");
    c = gi_compare(a, b);
    for (n = 0, x = gj_get(c, "changes") ? gj_get(c, "changes")->first : NULL; x; x = x->next)
        if (gj_get_s(x, "group") && !strcmp(gj_get_s(x, "group"), "sensors"))
        {
            n++;
            CHECK(strstr(gj_get_s(x, "subject"), "#2") != NULL, "the second provider's limit change is on #2");
        }
    CHECK(n == 1, "identical providers paired by order: one change, no false absence");
    gj_free(c);
    gj_free(a);
    gj_free(b);
}

static void test_sensor_set(void)
{
    gj *r, *set, *a, *b, *c;
    const gj *x;
    int n;
    char *text;
    /* The snapshot: virgl.hidd counters are sensor:0, a thermal zone sensor:1 */
    r = mk("{\"schema\": \"gpuinfo-report\", \"schema_version\": 1, "
           "\"drivers\": [{\"id\": \"driver:0\", \"name\": \"virgl.hidd\", \"exposes\": [\"sensor:0\"]},"
           "{\"id\": \"driver:1\", \"name\": \"acpi.hidd\", \"exposes\": [\"sensor:1\"]}],"
           "\"virgl\": {\"provider\": {\"sensor\": \"sensor:0\", \"source\": \"virgl.hidd telemetry object\"}},"
           "\"sensors\": {\"status\": \"ok\", \"objects\": ["
           "{\"id\": \"sensor:0\", \"name\": \"virgl.hidd\", \"hardware_name\": \"VirGL client\", \"exposed_by\": [\"driver:0\"], "
           "\"entries\": [{\"id\": \"Contexts\", \"kind\": \"reading\", \"unit_code\": 2, \"value\": 1}]},"
           "{\"id\": \"sensor:1\", \"name\": \"acpi.hidd\", \"hardware_name\": \"Thermal zone\", \"exposed_by\": [\"driver:1\"], "
           "\"entries\": [{\"id\": \"Temperature\", \"kind\": \"reading\", \"unit_code\": 5, \"value\": 43}]}]}}");
    /* A later reading met the providers the other way round and numbered
       its drivers differently */
    set = mk("{\"drivers\": [{\"id\": \"driver:0\", \"name\": \"acpi.hidd\", \"exposes\": [\"sensor:0\"]},"
             "{\"id\": \"driver:1\", \"name\": \"virgl.hidd\", \"exposes\": [\"sensor:1\"]}],"
             "\"virgl_provider\": {\"sensor\": \"sensor:1\", \"source\": \"virgl.hidd telemetry object\"},"
             "\"sensors\": {\"status\": \"ok\", \"read_at\": \"2026-12-21 13:00:00\", \"objects\": ["
             "{\"id\": \"sensor:0\", \"name\": \"acpi.hidd\", \"hardware_name\": \"Thermal zone\", \"exposed_by\": [\"driver:0\"], "
             "\"entries\": [{\"id\": \"Temperature\", \"kind\": \"reading\", \"unit_code\": 5, \"value\": 44}]},"
             "{\"id\": \"sensor:1\", \"name\": \"virgl.hidd\", \"hardware_name\": \"VirGL client\", \"exposed_by\": [\"driver:1\"], "
             "\"entries\": [{\"id\": \"Contexts\", \"kind\": \"reading\", \"unit_code\": 2, \"value\": 2}]}]}}");
    CHECK(gi_apply_sensor_set(r, set), "sensor set applied");
    CHECK(!strcmp(nz_s(gj_path(r, "virgl.provider.sensor")), "sensor:1"), "VirGL provider follows the reading");
    for (x = gj_get(r, "drivers")->first; x; x = x->next)
        if (!strcmp(gj_get_s(x, "name"), "virgl.hidd"))
            CHECK(!strcmp(nz_s(gj_get(x, "exposes")->first), "sensor:1") && !strcmp(gj_get_s(x, "id"), "driver:0"),
                  "virgl.hidd keeps its id and exposes the reading's VirGL object");
    for (x = gj_path(r, "sensors.objects")->first; x; x = x->next)
        if (!strcmp(gj_get_s(x, "name"), "virgl.hidd"))
            CHECK(!strcmp(nz_s(gj_get(x, "exposed_by")->first), "driver:0"), "exposed_by mapped to the snapshot's driver");
    {
        long long g = 0;
        gj_get_i(gj_get(r, "sensors"), "generation", &g);
        CHECK(g == 1, "generation counted");
    }
    gi_analyse(r);
    text = gi_text_report(r, NULL);
    {
        /* the VirGL section lists the counters, not the temperature */
        const char *v = text ? strstr(text, "Driver counters") : NULL;
        const char *next = v ? strstr(v, "\n\n") : NULL;
        CHECK(v && strstr(v, "Contexts") && (!strstr(v, "Temperature") || (next && strstr(v, "Temperature") > next)),
              "VirGL section shows the VirGL counters after the reading");
    }
    free(text);
    gj_free(set);
    gj_free(r);

    /* One provider against two identical ones: one change, both ways */
    a = mk("{\"schema\": \"gpuinfo-report\", \"schema_version\": 1, \"sensors\": {\"status\": \"ok\", \"objects\": ["
           "{\"id\": \"sensor:0\", \"hardware_name\": \"Zone\", \"class\": \"hidd.telemetry\", "
           "\"entries\": [{\"id\": \"T\", \"kind\": \"reading\", \"unit_code\": 5, \"value\": 30, \"max\": 90}]}]}}");
    b = mk("{\"schema\": \"gpuinfo-report\", \"schema_version\": 1, \"sensors\": {\"status\": \"ok\", \"objects\": ["
           "{\"id\": \"sensor:0\", \"hardware_name\": \"Zone\", \"class\": \"hidd.telemetry\", "
           "\"entries\": [{\"id\": \"T\", \"kind\": \"reading\", \"unit_code\": 5, \"value\": 30, \"max\": 90}]},"
           "{\"id\": \"sensor:1\", \"hardware_name\": \"Zone\", \"class\": \"hidd.telemetry\", "
           "\"entries\": [{\"id\": \"T\", \"kind\": \"reading\", \"unit_code\": 5, \"value\": 31, \"max\": 90}]}]}}");
    c = gi_compare(a, b);
    for (n = 0, x = gj_get(c, "changes") ? gj_get(c, "changes")->first : NULL; x; x = x->next)
        n += !strcmp(nz_s(gj_get(x, "group")), "sensors");
    CHECK(n == 1, "one provider -> two identical: one change");
    gj_free(c);
    c = gi_compare(b, a);
    for (n = 0, x = gj_get(c, "changes") ? gj_get(c, "changes")->first : NULL; x; x = x->next)
        n += !strcmp(nz_s(gj_get(x, "group")), "sensors");
    CHECK(n == 1, "two identical -> one provider: one change");
    gj_free(c);
    gj_free(a);
    gj_free(b);
}

int main(int argc, char **argv)
{
    dir = argc > 1 ? argv[1] : "tests/fixtures";
    test_json();
    test_units();
    test_gm204();
    test_two_cards();
    test_compare();
    test_virgl_counters();
    test_modes();
    test_mode_evidence();
    test_timing();
    test_pcie();
    test_power_units();
    test_adapters_030();
    test_inventory();
    test_specdb();
    test_old_reports();
    test_screen_geometry();
    test_tester_20261214();
    test_config_bounds();
    test_review_cases();
    test_sensor_providers();
    test_sensor_set();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}

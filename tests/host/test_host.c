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
    w = warning(r, "SENSOR_ABOVE_MAXIMUM");
    CHECK(w != NULL, "board power above its maximum is flagged");
    CHECK(w && strstr(gj_get_s(w, "message"), "32539") && strstr(gj_get_s(w, "message"), "195"),
          "both raw values in the warning");
    e = gj_at(gj_get(gj_at(gj_path(r, "sensors.objects"), 2), "entries"), 1);
    CHECK(e && gj_get_i(e, "value", NULL), "entry still there");
    {
        long long v = 0, m = 0;
        gj_get_i(e, "value", &v);
        gj_get_i(e, "max", &m);
        CHECK(v == 32539 && m == 195, "raw values unchanged by the analysis");
        CHECK(!gj_get(e, "percent") && !gj_get(e, "utilization"), "no made-up utilization");
    }
    CHECK(count_warning(r, "SENSOR_ABOVE_MAXIMUM") == 1, "the threshold (95 C, max 0) is not flagged");
    CHECK(warning(r, "SENSOR_UNASSIGNED") != NULL, "ACPI zone without relation is unassigned");
    CHECK(warning(r, "SENSOR_ENTRY_UNANSWERED") != NULL, "unanswered entry noted");
    CHECK(warning(r, "COMPONENT_VERSION_DIFFERS") != NULL, "gl.library 20.3 in memory vs 20.4 file");
    CHECK(gj_get(r, "summary") && gj_get(r, "summary")->count >= 3, "summary lines");
    {
        const gj *w0 = gj_get(r, "warnings")->first;
        CHECK(w0 && !strcmp(gj_get_s(w0, "severity"), "warning"), "warnings come before notes");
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
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}

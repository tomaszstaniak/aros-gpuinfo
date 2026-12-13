/*
 * GPUInfo: a report section as rows of label, value and note.
 *
 * The text report and the window both show these rows, so they never
 * disagree. Missing values say why they are missing.
 */
#include "gpuinfo.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const titles[GI_SEC_COUNT] =
{
    "Summary", "Incident", "System", "Adapters", "Drivers and displays", "Screens",
    "Sensors", "VirGL", "Render test", "Libraries and drivers", "Environment", "Collection"
};

const char *gi_section_title(int section)
{
    return (section >= 0 && section < GI_SEC_COUNT) ? titles[section] : "?";
}

struct out
{
    gi_row_fn fn;
    void *ud;
};

static void row(struct out *o, int level, int severity, const char *label, const char *note, const char *fmt, ...)
    __attribute__((format(printf, 6, 7)));

static void row(struct out *o, int level, int severity, const char *label, const char *note, const char *fmt, ...)
{
    char value[640];
    struct gi_row r;
    va_list ap;
    if (fmt)
    {
        va_start(ap, fmt);
        vsnprintf(value, sizeof(value), fmt, ap);
        va_end(ap);
    }
    else
        value[0] = 0;
    r.level = level;
    r.severity = severity;
    r.label = label ? label : "";
    r.value = value;
    r.note = note ? note : "";
    o->fn(o->ud, &r);
}

static const char *nz(const char *s, const char *fallback)
{
    return (s && *s) ? s : fallback;
}

/* A string member as text: the value, or why it is missing */
static void srow(struct out *o, int level, const gj *obj, const char *key, const char *label, const char *note)
{
    const gj *n = gj_get(obj, key);
    if (!n)
        return;
    if (n->type == GJ_STR)
        row(o, level, 0, label, note, "%s", n->s);
    else if (n->type == GJ_INT)
        row(o, level, 0, label, note, "%lld", n->i);
    else if (n->type == GJ_BOOL)
        row(o, level, 0, label, note, "%s", n->i ? "yes" : "no");
    else if (n->type == GJ_NULL)
        row(o, level, 1, label, note, "not available");
}

/* A measurement object {"value","unit","status","reason","source"} */
static void mrow(struct out *o, int level, const gj *m, const char *label)
{
    long long v;
    const char *unit = gj_get_s(m, "unit"), *src = gj_get_s(m, "source");
    const char *st = gj_get_s(m, "status");
    if (!m)
        return;
    if (st && strcmp(st, "ok"))
    {
        row(o, level, 1, label, src, "%s: %s", st, nz(gj_get_s(m, "reason"), "no reason given"));
        return;
    }
    if (!gj_get_i(m, "value", &v))
    {
        row(o, level, 1, label, src, "not available");
        return;
    }
    if (unit && !strcmp(unit, "bytes"))
    {
        char b[48];
        gi_format_bytes(b, sizeof(b), v);
        row(o, level, 0, label, src, "%s (%lld bytes)", b, v);
    }
    else if (unit && !strcmp(unit, "hertz"))
        row(o, level, 0, label, src, "%lld Hz", v);
    else
        row(o, level, 0, label, src, "%lld%s%s", v, unit ? " " : "", unit ? unit : "");
}

/*** Sections ***************************************************************/

static void sec_summary(const gj *r, struct out *o)
{
    const gj *s = gj_get(r, "summary"), *n, *w = gj_get(r, "warnings");
    for (n = s ? s->first : NULL; n; n = n->next)
        if (n->type == GJ_STR)
            row(o, 1, 0, "", NULL, "%s", n->s);
    if (!w || !w->count)
    {
        row(o, 0, 0, "Warnings", NULL, "none");
        return;
    }
    row(o, 0, 0, "Warnings", NULL, "%lu", (unsigned long)w->count);
    for (n = w->first; n; n = n->next)
    {
        const char *sev = gj_get_s(n, "severity");
        int lvl = sev && !strcmp(sev, "error") ? 3 : sev && !strcmp(sev, "warning") ? 2 : 1;
        row(o, 1, lvl, nz(sev, "info"), gj_get_s(n, "code"), "%s", nz(gj_get_s(n, "message"), ""));
    }
}

static void sec_incident(const gj *r, struct out *o)
{
    const gj *i = gj_get(r, "incident"), *cap = gj_get(r, "capture"), *tool = gj_get(r, "tool");
    row(o, 1, 0, "Report", NULL, "%s %s, %s", nz(gj_get_s(tool, "name"), "GPUInfo"),
        nz(gj_get_s(tool, "version"), "?"), nz(gj_get_s(tool, "target"), "?"));
    srow(o, 1, cap, "time", "Captured", gj_get_s(cap, "time_source"));
    srow(o, 1, cap, "entry", "Started from", NULL);
    srow(o, 1, cap, "mode", "Mode", NULL);
    if (!i)
        return;
    srow(o, 1, i, "application", "Program", NULL);
    srow(o, 1, i, "application_version", "Program version", NULL);
    srow(o, 1, i, "presentation", "Window or full screen", NULL);
    srow(o, 1, i, "symptom", "What is wrong", NULL);
    srow(o, 1, i, "steps", "Steps to reproduce", NULL);
}

static void sec_system(const gj *r, struct out *o)
{
    const gj *s = gj_get(r, "system"), *m = gj_get(s, "memory");
    srow(o, 1, s, "arch", "Architecture", NULL);
    srow(o, 1, s, "abi", "ABI", NULL);
    srow(o, 1, s, "exec", "exec.library", NULL);
    srow(o, 1, s, "exec_id", "exec identification", NULL);
    srow(o, 1, s, "version_library", "version.library", NULL);
    srow(o, 1, s, "graphics_library", "graphics.library", "resident");
    srow(o, 1, s, "intuition_library", "intuition.library", "resident");
    srow(o, 1, s, "hiddclass", "hiddclass.hidd", "1.3 and later have object relations");
    mrow(o, 1, gj_get(m, "free"), "Free memory");
    mrow(o, 1, gj_get(m, "largest_block"), "Largest free block");
    mrow(o, 1, gj_get(m, "total"), "Total memory");
}

static void sec_adapters(const gj *r, struct out *o)
{
    const gj *pci = gj_get(r, "pci"), *list, *d;
    const char *st = gj_get_s(pci, "status");
    if (!pci)
        return;
    if (st && strcmp(st, "ok"))
    {
        row(o, 1, 1, "PCI", NULL, "%s: %s", st, nz(gj_get_s(pci, "reason"), ""));
        return;
    }
    {
        long long n = 0;
        gj_get_i(pci, "device_count", &n);
        row(o, 1, 0, "PCI devices", NULL, "%lld", n);
    }
    srow(o, 1, pci, "names_source", "Names from", NULL);
    list = gj_get(pci, "display_controllers");
    for (d = list ? list->first : NULL; d; d = d->next)
    {
        const gj *bars = gj_get(d, "bars"), *b, *drv = gj_get(d, "drivers"), *x;
        row(o, 0, 0, "Display controller", NULL, "%s  %s %s", nz(gj_get_s(d, "address"), "?"),
            nz(gj_get_s(d, "vendor_name"), ""), nz(gj_get_s(d, "product_name"), ""));
        row(o, 1, 0, "Vendor : product", "numeric IDs are the reference", "%s : %s",
            nz(gj_get_s(d, "vendor_id"), "?"), nz(gj_get_s(d, "product_id"), "?"));
        row(o, 1, 0, "Subsystem", NULL, "%s : %s", nz(gj_get_s(d, "subsystem_vendor_id"), "?"),
            nz(gj_get_s(d, "subsystem_id"), "?"));
        srow(o, 1, d, "revision", "Revision", NULL);
        row(o, 1, 0, "Class", NULL, "%s %s %s", nz(gj_get_s(d, "class_code"), "?"),
            nz(gj_get_s(d, "class_name"), ""), nz(gj_get_s(d, "subclass_name"), ""));
        srow(o, 1, d, "pci_express", "PCI Express", NULL);
        srow(o, 1, d, "owner", "Owner", "pci.hidd owner");
        srow(o, 1, d, "device_path", "Device path", NULL);
        if (drv && drv->count)
            for (x = drv->first; x; x = x->next)
                row(o, 1, 0, "Driver", "declared relation or aHW_Device", "%s", nz(x->s, "?"));
        else
            row(o, 1, 1, "Driver", NULL, "none declared");
        for (b = bars ? bars->first : NULL; b; b = b->next)
        {
            long long idx = 0, size = 0;
            char sz[48], lbl[16];
            gj_get_i(b, "index", &idx);
            gj_get_i(b, "size", &size);
            gi_format_bytes(sz, sizeof(sz), size);
            snprintf(lbl, sizeof(lbl), "BAR %lld", idx);
            row(o, 1, 0, lbl, "address window, not memory size", "%s %s%s", sz, nz(gj_get_s(b, "kind"), ""),
                gj_is_true(gj_get(b, "prefetchable")) ? ", prefetchable" : "");
        }
    }
    if (list && !list->count)
        row(o, 1, 1, "Display controllers", NULL, "none found");
}

static void sec_drivers(const gj *r, struct out *o)
{
    const gj *list = gj_get(r, "drivers"), *d;
    if (!list || !list->count)
    {
        row(o, 1, 1, "Graphics drivers", NULL, "none found in the hardware tree");
        return;
    }
    for (d = list->first; d; d = d->next)
    {
        const gj *mem = gj_get(d, "memory"), *pci = gj_get(d, "pci"), *x, *disp = gj_get(d, "displays");
        const gj *scr = gj_get(d, "screens"), *exp = gj_get(d, "exposes");
        {
            const char *cls = gj_get_s(d, "class");
            int base = cls && !strcmp(cls, "hidd.gfx.driver");
            row(o, 0, 0, "Driver", base ? "base software driver, no hardware" : gj_get_s(d, "id"), "%s",
                nz(gj_get_s(d, "name"), "?"));
        }
        srow(o, 1, d, "hardware_name", "Hardware", NULL);
        srow(o, 1, d, "producer", "Producer", NULL);
        srow(o, 1, d, "class", "Class", NULL);
        srow(o, 1, d, "driver_name", "CyberGraphX name", NULL);
        srow(o, 1, d, "windowed", "Hosted window", NULL);
        srow(o, 1, d, "device_path", "Device path", NULL);
        if (pci && pci->count)
            for (x = pci->first; x; x = x->next)
                row(o, 1, 0, "PCI device", gj_get_s(d, "pci_link"), "%s", nz(x->s, "?"));
        else if (pci)
            row(o, 1, 1, "PCI device", NULL, "none declared");
        mrow(o, 1, gj_get(mem, "total"), "Video memory");
        mrow(o, 1, gj_get(mem, "free"), "Free video memory");
        mrow(o, 1, gj_get(mem, "addressable_total"), "Addressable window");
        mrow(o, 1, gj_get(mem, "addressable_free"), "Addressable free");
        mrow(o, 1, gj_get(mem, "clock"), "Memory clock");
        for (x = disp ? disp->first : NULL; x; x = x->next)
        {
            long long ct = 0, cid = 0, planes = 0;
            gj_get_i(x, "connector_type", &ct);
            gj_get_i(x, "connector_id", &cid);
            gj_get_i(x, "planes", &planes);
            row(o, 1, 0, "Display", NULL, "%s, connector %s %lld, %lld plane%s, composition %s/%s",
                nz(gj_get_s(x, "name"), "?"), nz(gj_get_s(x, "connector"), "?"), cid, planes, planes == 1 ? "" : "s",
                nz(gj_get_s(x, "composition_state"), "?"), nz(gj_get_s(x, "composition_capabilities"), "?"));
        }
        for (x = scr ? scr->first : NULL; x; x = x->next)
            row(o, 1, 0, "Shows screen", NULL, "%s", nz(x->s, "?"));
        for (x = exp ? exp->first : NULL; x; x = x->next)
            row(o, 1, 0, "Publishes", "Exposes relation", "%s", nz(x->s, "?"));
    }
}

static void sec_screens(const gj *r, struct out *o)
{
    const gj *list = gj_get(r, "screens"), *s;
    for (s = list ? list->first : NULL; s; s = s->next)
    {
        long long w = 0, h = 0, d = 0;
        const gj *t = gj_get(s, "timing");
        if (gj_get_s(s, "status"))
        {
            row(o, 0, 0, "Screen", NULL, "%s", nz(gj_get_s(s, "title"), "?"));
            row(o, 1, 1, "", NULL, "%s", gj_get_s(s, "status"));
            continue;
        }
        gj_get_i(s, "width", &w);
        gj_get_i(s, "height", &h);
        gj_get_i(s, "depth", &d);
        row(o, 0, 0, "Screen", gj_is_true(gj_get(s, "default")) ? "default public screen" : NULL, "%s",
            nz(gj_get_s(s, "public_name"), nz(gj_get_s(s, "title"), "?")));
        row(o, 1, 0, "Size", NULL, "%lld x %lld, depth %lld", w, h, d);
        srow(o, 1, s, "mode_id", "Mode ID", NULL);
        srow(o, 1, s, "mode_name", "Mode", NULL);
        srow(o, 1, s, "monitor", "Monitor driver", NULL);
        srow(o, 1, s, "pixel_format", "Pixel format", "CyberGraphX");
        srow(o, 1, s, "bytes_per_pixel", "Bytes per pixel", NULL);
        srow(o, 1, s, "bytes_per_row", "Bytes per row", "row pitch of the screen bitmap");
        srow(o, 1, s, "driver_name", "Driver", NULL);
        srow(o, 1, s, "display", "Display", NULL);
        if (t && gj_get(t, "total_rows"))
        {
            long long tr = 0, tc = 0;
            gj_get_i(t, "total_rows", &tr);
            gj_get_i(t, "total_colorclocks", &tc);
            row(o, 1, 0, "Timing", "DTAG_MNTR; refresh rate not reported", "%lld rows, %lld colour clocks", tr, tc);
        }
        srow(o, 1, s, "frontmost", "In front", NULL);
    }
    if (!list || !list->count)
        row(o, 1, 1, "Screens", NULL, "none");
}

static void sec_sensors(const gj *r, struct out *o)
{
    const gj *sens = gj_get(r, "sensors"), *objs, *s;
    const char *st = gj_get_s(sens, "status");
    int pass;
    if (!sens)
        return;
    if (st && strcmp(st, "ok"))
    {
        row(o, 1, 1, "Telemetry", NULL, "%s: %s", st, nz(gj_get_s(sens, "reason"), ""));
        return;
    }
    srow(o, 1, sens, "association_method", "Sensors tied to devices by", NULL);
    objs = gj_get(sens, "objects");
    /* tied to a device first, unassigned after */
    for (pass = 0; pass < 2; pass++)
    {
        for (s = objs ? objs->first : NULL; s; s = s->next)
        {
            const char *a = gj_get_s(s, "association");
            int tied = a && !strcmp(a, "relation");
            const gj *mon = gj_get(s, "monitors"), *e, *entries = gj_get(s, "entries"), *x;
            char where[96] = "";
            if (tied != (pass == 0))
                continue;
            for (x = mon ? mon->first : NULL; x; x = x->next)
            {
                const char *p = gj_get_s(x, "pci");
                snprintf(where + strlen(where), sizeof(where) - strlen(where), "%s%s", where[0] ? ", " : "",
                         p ? p : nz(gj_get_s(x, "name"), "object"));
            }
            {
                const char *nm = gj_get_s(s, "name");
                if (nm && !strcmp(nm, "virgl.hidd"))
                {
                    if (pass == 1)
                        row(o, 0, 0, "Driver counters", gj_get_s(s, "id"), "%s (shown under VirGL)",
                            nz(gj_get_s(s, "hardware_name"), "virgl.hidd"));
                    continue;
                }
            }
            row(o, 0, tied ? 0 : 1, tied ? "Sensor" : "Unassigned sensor", gj_get_s(s, "id"), "%s%s%s%s",
                nz(gj_get_s(s, "hardware_name"), nz(gj_get_s(s, "name"), "?")),
                where[0] ? " (measures " : "", where, where[0] ? ")" : "");
            srow(o, 1, s, "name", "Provider", NULL);
            srow(o, 1, s, "class", "Class", NULL);
            {
                const gj *eb = gj_get(s, "exposed_by"), *y;
                for (y = eb ? eb->first : NULL; y; y = y->next)
                    row(o, 1, 0, "Published by", "Exposes relation", "%s", nz(y->s, "?"));
            }
            for (e = entries ? entries->first : NULL; e; e = e->next)
            {
                const char *est = gj_get_s(e, "status");
                long long v = 0, mn = 0, mx = 0, code = 0;
                char val[48], range[120] = "";
                if (est && strcmp(est, "ok"))
                {
                    long long idx = 0;
                    char lbl[24];
                    gj_get_i(e, "index", &idx);
                    snprintf(lbl, sizeof(lbl), "entry %lld", idx);
                    row(o, 1, 1, lbl, NULL, "%s: %s", est, nz(gj_get_s(e, "reason"), ""));
                    continue;
                }
                gj_get_i(e, "value", &v);
                gj_get_i(e, "min", &mn);
                gj_get_i(e, "max", &mx);
                gj_get_i(e, "unit_code", &code);
                gi_format_unit_value(val, sizeof(val), v, code);
                if (mn || mx)
                {
                    char a[48], b[48];
                    gi_format_unit_value(a, sizeof(a), mn, code);
                    gi_format_unit_value(b, sizeof(b), mx, code);
                    snprintf(range, sizeof(range), ", range %s to %s", a, b);
                }
                {
                    char note[96];
                    snprintf(note, sizeof(note), "%s, %s, raw %lld %s", nz(gj_get_s(e, "kind"), "reading"),
                             nz(gj_get_s(e, "access"), "?"), v, nz(gj_get_s(e, "unit"), ""));
                    row(o, 1, 0, nz(gj_get_s(e, "id"), "?"), note, "%s%s", val, range);
                }
            }
        }
    }
    if (!objs || !objs->count)
        row(o, 1, 0, "Sensors", NULL, "none in this system");
}

static void sec_virgl(const gj *r, struct out *o)
{
    const gj *vg = gj_get(r, "virgl"), *env = gj_get(vg, "env"), *e, *p = gj_get(vg, "provider");
    if (!vg)
        return;
    for (e = env ? env->first : NULL; e; e = e->next)
    {
        const char *v = gj_get_s(e, "value");
        if (v)
            row(o, 1, 0, e->key, "ENV:, last OpenGL program, age unknown", "%s", v);
        else
            row(o, 1, 1, e->key, NULL, "not set");
    }
    if (p)
    {
        const char *sid = gj_get_s(p, "sensor");
        const gj *objs = gj_path(r, "sensors.objects"), *s;
        row(o, 0, 0, "Driver counters", gj_get_s(p, "source"), "%s", nz(sid, "?"));
        for (s = objs ? objs->first : NULL; s; s = s->next)
        {
            const gj *entries, *x;
            if (!sid || !gj_get_s(s, "id") || strcmp(sid, gj_get_s(s, "id")))
                continue;
            entries = gj_get(s, "entries");
            for (x = entries ? entries->first : NULL; x; x = x->next)
            {
                long long v = 0, code = 0;
                char val[48];
                if (!gj_get_i(x, "value", &v))
                    continue;
                gj_get_i(x, "unit_code", &code);
                if (gj_get_s(x, "id") && !strcmp(gj_get_s(x, "id"), "Driver started") && v > 0)
                {
                    /* minutes since 1 January 1978, local clock */
                    long long days = v / 1440, mins = v % 1440;
                    int y = 1978, m, len;
                    static const int md[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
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
                        len = md[m] + (m == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0));
                        if (days < len)
                            break;
                        days -= len;
                    }
                    row(o, 1, 0, "Driver started", "counters run from here; compare rates only within one start",
                        "%04d-%02d-%02lld %02lld:%02lld", y, m + 1, days + 1, mins / 60, mins % 60);
                    continue;
                }
                gi_format_unit_value(val, sizeof(val), v, code);
                row(o, 1, 0, nz(gj_get_s(x, "id"), "?"), "since the driver started", "%s", val);
            }
        }
    }
    else
        row(o, 1, 1, "Driver counters", NULL, "not provided (no virgl.hidd with counters in this system)");
}

static int result_severity(const char *res)
{
    if (res && !strcmp(res, "pass"))
        return 0;
    if (res && (!strcmp(res, "skip") || !strcmp(res, "inconclusive")))
        return 1;
    return 2;
}

static void probe_scanout(const gj *p, struct out *o, int level)
{
    const gj *so = gj_get(p, "scanout");
    const char *q = gj_get_s(so, "query");
    long long b = 0;
    if (!so)
        return;
    if (!q || strcmp(q, "ok"))
        row(o, level, 0, "Scan-out", "gallium.library", "unknown: %s", nz(q, "not reported"));
    else if (!gj_is_true(gj_get(so, "active")))
        row(o, level, 0, "Scan-out", "gallium.library", "not used for the test window");
    else
    {
        gj_get_i(so, "buffers", &b);
        row(o, level, 0, "Scan-out", "gallium.library", "used, %lld buffers, %s", b,
            gj_is_true(gj_get(so, "on_plane")) ? "on a hardware plane" : "composited (copied to the screen)");
    }
}

static void probe_env(const gj *p, struct out *o, int level)
{
    const gj *req = gj_get(p, "env_set_for_test"), *x;
    char buf[200];
    size_t l = 0;
    buf[0] = 0;
    for (x = req ? req->first : NULL; x; x = x->next)
    {
        snprintf(buf + l, sizeof(buf) - l, "%s%s=\"%s\"", l ? ", " : "", x->key ? x->key : "?", nz(gj_sval(x), ""));
        l = strlen(buf);
    }
    if (buf[0])
        row(o, level, 0, "Set for this test", "local variables of the test process", "%s", buf);
}

static void probe_tests(const gj *p, struct out *o, int level)
{
    const gj *tests = gj_get(p, "tests"), *x;
    for (x = tests ? tests->first : NULL; x; x = x->next)
    {
        const char *res = gj_get_s(x, "result");
        row(o, level, result_severity(res), nz(gj_get_s(x, "name"), "?"), gj_get_s(x, "stage"), "%s%s%s", nz(res, "?"),
            gj_get_s(x, "detail") ? ": " : "", nz(gj_get_s(x, "detail"), ""));
    }
}

static void sec_probe(const gj *r, struct out *o)
{
    const gj *p = gj_get(r, "probe"), *x, *steps, *modes = gj_get(r, "probe_modes"), *d = gj_get(r, "render_diagnosis");
    if (!p && !modes)
    {
        row(o, 1, 0, "Render test", NULL, "not run; the report is passive");
        return;
    }
    if (d && d->count)
    {
        row(o, 0, 0, "Diagnosis", NULL, "%s", modes ? "from the runs in different modes" : "");
        for (x = d->first; x; x = x->next)
        {
            const char *sev = gj_get_s(x, "severity");
            row(o, 1, sev && !strcmp(sev, "warning") ? 2 : 0, nz(gj_get_s(x, "code"), "?"), NULL, "%s",
                nz(gj_get_s(x, "text"), ""));
        }
    }
    if (p)
    {
        row(o, 0, 0, "Current settings", NULL, "%s", nz(gj_get_s(p, "status"), "?"));
        srow(o, 1, p, "first_failure", "First failure", NULL);
        srow(o, 1, p, "scope", "Scope", NULL);
        srow(o, 1, p, "vendor", "GL_VENDOR", "this test's context");
        srow(o, 1, p, "renderer", "GL_RENDERER", "this test's context");
        srow(o, 1, p, "version", "GL_VERSION", "this test's context");
        srow(o, 1, p, "glsl", "GLSL", NULL);
        srow(o, 1, p, "extensions", "Extensions", "count");
        srow(o, 1, p, "max_texture_size", "Max texture size", NULL);
        srow(o, 1, p, "max_viewport", "Max viewport", NULL);
        srow(o, 1, p, "screen", "Screen", NULL);
        srow(o, 1, p, "context_ms", "Context creation", "milliseconds");
        probe_scanout(p, o, 1);
        srow(o, 1, p, "virgl_status_after", "VirGL-Status after", "written by the driver for this test");
        probe_tests(p, o, 1);
        steps = gj_get(p, "journal");
        if (steps && steps->count)
            row(o, 1, 0, "Journal", "steps logged before they ran", "%lu lines, last \"%s\"",
                (unsigned long)steps->count, nz(gj_sval(steps->last), "?"));
    }
    if (gj_get_s(r, "probe_modes_note"))
        row(o, 1, 0, "Other modes", NULL, "%s", gj_get_s(r, "probe_modes_note"));
    for (x = modes ? modes->first : NULL; x; x = x->next)
    {
        int m = gi_mode_from_key(gj_get_s(x, "mode"));
        row(o, 0, 0, gi_mode_label(m < 0 ? GI_MODE_SYSTEM : m), NULL, "%s", nz(gj_get_s(x, "status"), "?"));
        srow(o, 1, x, "first_failure", "First failure", NULL);
        probe_env(x, o, 1);
        probe_scanout(x, o, 1);
        probe_tests(x, o, 1);
    }
}

static void sec_components(const gj *r, struct out *o)
{
    const gj *c = gj_get(r, "components"), *l = gj_get(c, "loaded"), *f = gj_get(c, "files"), *x;
    if (!c)
        return;
    row(o, 0, 0, "In memory", NULL, "%lu", l ? (unsigned long)l->count : 0ul);
    for (x = l ? l->first : NULL; x; x = x->next)
        row(o, 1, 0, nz(gj_get_s(x, "name"), "?"), NULL, "%s", nz(gj_get_s(x, "version"), "?"));
    row(o, 0, 0, "On disk", NULL, "%lu", f ? (unsigned long)f->count : 0ul);
    for (x = f ? f->first : NULL; x; x = x->next)
    {
        long long size = 0;
        char sz[48];
        gj_get_i(x, "size", &size);
        gi_format_bytes(sz, sizeof(sz), size);
        row(o, 1, 0, nz(gj_get_s(x, "path"), "?"), gj_get_s(x, "date"), "%s, %s",
            nz(gj_get_s(x, "version"), "no version string"), sz);
    }
}

static void sec_environment(const gj *r, struct out *o)
{
    const gj *e = gj_get(r, "environment"), *x;
    if (!e || !e->count)
    {
        row(o, 1, 0, "Variables", NULL, "none of the graphics variables is set");
        return;
    }
    for (x = e->first; x; x = x->next)
    {
        const char *a = gj_get_s(x, "env"), *b = gj_get_s(x, "envarc");
        int differ = (a && b && strcmp(a, b)) || (!a != !b);
        row(o, 1, differ ? 1 : 0, nz(gj_get_s(x, "name"), "?"), "ENV: now / ENVARC: saved", "%s / %s",
            a ? a : "(unset)", b ? b : "(unset)");
    }
}

static void sec_collection(const gj *r, struct out *o)
{
    const gj *c = gj_get(r, "collection"), *x, *cap = gj_get(r, "capture");
    long long d = 0;
    if (gj_get_i(cap, "duration_ms", &d))
        row(o, 1, 0, "Duration", NULL, "%lld ms", d);
    srow(o, 1, cap, "relations_supported", "Object relations", NULL);
    for (x = c ? c->first : NULL; x; x = x->next)
    {
        long long ms = 0;
        const char *st = gj_get_s(x, "status");
        gj_get_i(x, "ms", &ms);
        row(o, 1, st && strcmp(st, "ok") ? 1 : 0, nz(gj_get_s(x, "step"), "?"), gj_get_s(x, "note"), "%s, %lld ms",
            nz(st, "?"), ms);
    }
}

int gi_section_present(const gj *r, int section)
{
    switch (section)
    {
    case GI_SEC_SUMMARY: return gj_get(r, "summary") != NULL;
    case GI_SEC_INCIDENT: return gj_get(r, "capture") != NULL;
    case GI_SEC_SYSTEM: return gj_get(r, "system") != NULL;
    case GI_SEC_ADAPTERS: return gj_get(r, "pci") != NULL;
    case GI_SEC_DRIVERS: return gj_get(r, "drivers") != NULL;
    case GI_SEC_SCREENS: return gj_get(r, "screens") != NULL;
    case GI_SEC_SENSORS: return gj_get(r, "sensors") != NULL;
    case GI_SEC_VIRGL: return gj_get(r, "virgl") != NULL;
    case GI_SEC_PROBE: return 1;
    case GI_SEC_COMPONENTS: return gj_get(r, "components") != NULL;
    case GI_SEC_ENVIRONMENT: return gj_get(r, "environment") != NULL;
    case GI_SEC_COLLECTION: return gj_get(r, "collection") != NULL;
    }
    return 0;
}

void gi_view_section(const gj *r, int section, gi_row_fn fn, void *ud)
{
    struct out o;
    o.fn = fn;
    o.ud = ud;
    switch (section)
    {
    case GI_SEC_SUMMARY: sec_summary(r, &o); break;
    case GI_SEC_INCIDENT: sec_incident(r, &o); break;
    case GI_SEC_SYSTEM: sec_system(r, &o); break;
    case GI_SEC_ADAPTERS: sec_adapters(r, &o); break;
    case GI_SEC_DRIVERS: sec_drivers(r, &o); break;
    case GI_SEC_SCREENS: sec_screens(r, &o); break;
    case GI_SEC_SENSORS: sec_sensors(r, &o); break;
    case GI_SEC_VIRGL: sec_virgl(r, &o); break;
    case GI_SEC_PROBE: sec_probe(r, &o); break;
    case GI_SEC_COMPONENTS: sec_components(r, &o); break;
    case GI_SEC_ENVIRONMENT: sec_environment(r, &o); break;
    case GI_SEC_COLLECTION: sec_collection(r, &o); break;
    }
}

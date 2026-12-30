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
    "Graphics card", "Diagnostics", "Incident", "System", "PCI and bus", "Drivers", "Displays",
    "Sensors", "VirGL", "Render test", "Vulkan", "Libraries", "Environment", "Collection"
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
        if (gj_get(n, "values") && gj_get(n, "values")->count)
        {
            char buf[600];
            size_t k = 0;
            const gj *v;
            buf[0] = 0;
            for (v = gj_get(n, "values")->first; v && k < sizeof(buf) - 1; v = v->next)
            {
                if (v->type == GJ_INT)
                    k += (size_t)snprintf(buf + k, sizeof(buf) - k, "%s%s=%lld", k ? ", " : "", v->key, v->i);
                else if (v->type == GJ_STR)
                    k += (size_t)snprintf(buf + k, sizeof(buf) - k, "%s%s=%s", k ? ", " : "", v->key, v->s);
                else if (v->type == GJ_BOOL)
                    k += (size_t)snprintf(buf + k, sizeof(buf) - k, "%s%s=%s", k ? ", " : "", v->key,
                                          v->i ? "yes" : "no");
            }
            row(o, 2, 0, "Values", "as reported", "%s", buf);
        }
    }
}

/* The main facts of each adapter */
void gi_view_card(const gj *r, int index, gi_row_fn fn, void *ud)
{
    struct out o;
    int n = gi_adapter_count(r), i, k;
    o.fn = fn;
    o.ud = ud;
    if (!n)
    {
        row(&o, 1, 1, "Graphics card", NULL, "none found");
        return;
    }
    for (i = 0; i < n; i++)
    {
        struct gi_fact f[GI_MAX_FACTS];
        char title[200];
        int nf;
        if (index >= 0 && i != index)
            continue;
        gi_adapter_title(r, i, title, sizeof(title));
        row(&o, 0, 0, "Card", NULL, "%s", title);
        nf = gi_adapter_facts(r, i, f, GI_MAX_FACTS);
        for (k = 0; k < nf; k++)
            row(&o, 1, f[k].available ? 0 : 1, f[k].label, f[k].source, "%s", f[k].value);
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

static void link_row(struct out *o, int level, const char *label, const gj *p, const char *note)
{
    long long ms = 0, mw = 0, cs = 0, cw = 0;
    char a[48], b[48];
    gj_get_i(p, "max_speed", &ms);
    gj_get_i(p, "max_width", &mw);
    gj_get_i(p, "current_speed", &cs);
    gj_get_i(p, "current_width", &cw);
    gi_pcie_link_text(a, sizeof(a), (int)ms, (int)mw);
    gi_pcie_link_text(b, sizeof(b), (int)cs, (int)cw);
    if (gj_get_s(p, "max_gts"))
        row(o, level, 0, label, note, "%s @ %s (%s GT/s maximum, %s GT/s now)", a, b, gj_get_s(p, "max_gts"),
            nz(gj_get_s(p, "current_gts"), "?"));
    else
        row(o, level, 0, label, note, "%s @ %s", a, b);
}

static void pcie_rows(struct out *o, const gj *p)
{
    const gj *up, *sv, *x;
    const char *st = gj_get_s(p, "status");
    if (!p || !st || !strcmp(st, "absent"))
        return;
    if (strcmp(st, "ok"))
    {
        row(o, 1, 1, "PCIe link", NULL, "%s: %s", st, nz(gj_get_s(p, "reason"), ""));
        return;
    }
    link_row(o, 1, "PCIe link", p, "maximum @ current, from the link registers");
    if (gj_get(p, "max_gts"))
        row(o, 2, 0, "Raw registers", "Link Capabilities, Status, Control", "%s, %s, %s",
            nz(gj_get_s(p, "link_capabilities"), "?"), nz(gj_get_s(p, "link_status"), "?"),
            nz(gj_get_s(p, "link_control"), "?"));
    sv = gj_get(p, "supported_gts");
    if (sv && sv->count)
    {
        char buf[100] = "";
        size_t k = 0;
        for (x = sv->first; x && k < sizeof(buf) - 1; x = x->next)
            k += (size_t)snprintf(buf + k, sizeof(buf) - k, "%s%s", k ? ", " : "", nz(x->s, "?"));
        row(o, 2, 0, "Speeds supported", "Link Capabilities 2", "%s GT/s", buf);
    }
    srow(o, 2, p, "port_type", "Port type", NULL);
    srow(o, 2, p, "aspm", "ASPM", "power saving of the link, as configured");
    up = gj_get(p, "upstream");
    if (up && gj_get_s(up, "status") && !strcmp(gj_get_s(up, "status"), "ok"))
        link_row(o, 2, "Upstream port", up, nz(gj_get_s(up, "address"), NULL));
    else if (up)
        row(o, 2, 1, "Upstream port", nz(gj_get_s(up, "address"), NULL), "%s%s%s", nz(gj_get_s(up, "status"), "?"),
            gj_get_s(up, "reason") ? ": " : "", nz(gj_get_s(up, "reason"), ""));
}

static void irq_rows(struct out *o, const gj *d)
{
    const gj *m = gj_get(d, "msi"), *x = gj_get(d, "msix");
    if (m)
    {
        long long vc = 0, ve = 0;
        gj_get_i(m, "vectors_capable", &vc);
        gj_get_i(m, "vectors_enabled", &ve);
        if (gj_get_s(m, "status") && !strcmp(gj_get_s(m, "status"), "invalid"))
            row(o, 1, 1, "MSI", "capability", "invalid: %s", nz(gj_get_s(m, "reason"), ""));
        else if (gj_is_true(gj_get(m, "present")))
            row(o, 1, 0, "MSI", "capability", "%s, %lld of %lld vectors%s", gj_is_true(gj_get(m, "enabled")) ?
                "enabled" : "supported, not enabled", ve, vc, gj_is_true(gj_get(m, "address_64bit")) ? ", 64-bit" : "");
        else
            row(o, 1, 0, "MSI", "capability", "not supported");
    }
    if (x)
    {
        long long ts = 0;
        gj_get_i(x, "table_size", &ts);
        if (gj_get_s(x, "status") && !strcmp(gj_get_s(x, "status"), "invalid"))
            row(o, 1, 1, "MSI-X", "capability", "invalid: %s", nz(gj_get_s(x, "reason"), ""));
        else if (gj_is_true(gj_get(x, "present")))
            row(o, 1, 0, "MSI-X", "capability", "%s, table of %lld vectors%s", gj_is_true(gj_get(x, "enabled")) ?
                "enabled" : "supported, not enabled", ts, gj_is_true(gj_get(x, "function_masked")) ? ", masked" : "");
        else
            row(o, 1, 0, "MSI-X", "capability", "not supported");
    }
    if ((x = gj_get(d, "intx")) && gj_get_s(x, "status"))
    {
        long long line = 0;
        const char *pin = gj_get_s(x, "pin");
        gj_get_i(x, "line", &line);
        if (strcmp(gj_get_s(x, "status"), "ok"))
            row(o, 1, 1, "Line interrupt", "Interrupt Pin and Line", "%s%s%s", gj_get_s(x, "status"),
                gj_get_s(x, "reason") ? ": " : "", nz(gj_get_s(x, "reason"), ""));
        else if (pin && !strcmp(pin, "none"))
            row(o, 1, 0, "Line interrupt", "Interrupt Pin", "no pin: the device uses no line interrupt");
        else
            row(o, 1, 0, "Line interrupt", "Interrupt Pin, Line and Command", "%s, line %lld, %s%s", nz(pin, "?"),
                line, gj_is_true(gj_get(x, "disabled_by_command")) ? "disabled in the Command register" :
                "not disabled in the Command register", gj_is_true(gj_get(x, "pending")) ? ", pending" : "");
    }
}

static void rebar_rows(struct out *o, const gj *rb)
{
    const char *st = gj_get_s(rb, "status");
    const gj *b, *x;
    if (!rb)
        return;
    if (!st || strcmp(st, "ok"))
    {
        int absent = st && (!strcmp(st, "absent") || !strcmp(st, "not present"));
        row(o, 1, absent ? 0 : 1, "Resizable BAR", NULL, "%s%s%s", absent ? "not supported by the device" : nz(st, "?"),
            gj_get_s(rb, "reason") ? ": " : "", nz(gj_get_s(rb, "reason"), ""));
        return;
    }
    for (b = gj_get(rb, "bars") ? gj_get(rb, "bars")->first : NULL; b; b = b->next)
    {
        long long idx = 0, cur = 0;
        char sz[32], sup[200] = "";
        size_t k = 0;
        if (gj_get_s(b, "status") && !strcmp(gj_get_s(b, "status"), "invalid"))
        {
            row(o, 1, 1, "Resizable BAR", "extended capability", "invalid entry: %s (control %s)",
                nz(gj_get_s(b, "reason"), ""), nz(gj_get_s(b, "control"), "?"));
            continue;
        }
        gj_get_i(b, "index", &idx);
        gj_get_i(b, "current_size", &cur);
        gi_format_bytes(sz, sizeof(sz), cur);
        for (x = gj_get(b, "supported_sizes") ? gj_get(b, "supported_sizes")->first : NULL; x && k < sizeof(sup) - 1;
             x = x->next)
        {
            char t[32];
            gi_format_bytes(t, sizeof(t), x->i);
            k += (size_t)snprintf(sup + k, sizeof(sup) - k, "%s%s", k ? ", " : "", t);
        }
        row(o, 1, 0, "Resizable BAR", "extended capability", "BAR %lld at %s; sizes %s", idx, sz, sup[0] ? sup : "none listed");
    }
}

static void ref_rows(struct out *o, const gj *ref)
{
    const gj *f, *s;
    if (!ref)
        return;
    row(o, 1, 0, "Reference data", "not measured", "%s%s%s", nz(gj_get_s(ref, "match"), ""),
        gj_get_s(ref, "database_version") ? ", database " : "", nz(gj_get_s(ref, "database_version"), ""));
    for (f = gj_get(ref, "fields") ? gj_get(ref, "fields")->first : NULL; f; f = f->next)
        row(o, 2, 0, f->key, "reference", "%s", nz(f->s, ""));
    for (s = gj_get(ref, "sources") ? gj_get(ref, "sources")->first : NULL; s; s = s->next)
        row(o, 2, 0, "Source", NULL, "%s", nz(s->s, ""));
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
    srow(o, 1, pci, "reference_source", "Reference data", NULL);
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
        if (gj_get_s(d, "subsystem_vendor_name") || gj_get_s(d, "subsystem_name"))
            row(o, 1, 0, "Board", "pci.ids", "%s%s%s", nz(gj_get_s(d, "subsystem_vendor_name"), ""),
                gj_get_s(d, "subsystem_name") ? ", " : "", nz(gj_get_s(d, "subsystem_name"), ""));
        if (gj_get_s(d, "kind"))
            row(o, 1, 0, "Kind", "by PCI IDs", "%s%s%s", gj_get_s(d, "kind"),
                gj_get_s(d, "kind_basis") ? ": " : "", nz(gj_get_s(d, "kind_basis"), ""));
        srow(o, 1, d, "pci_express", "PCI Express", NULL);
        pcie_rows(o, gj_get(d, "pcie"));
        irq_rows(o, d);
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
            row(o, 1, 0, lbl, "address window, not memory size", "%s %s%s%s%s%s", sz, nz(gj_get_s(b, "kind"), ""),
                gj_is_true(gj_get(b, "prefetchable")) ? ", prefetchable" : "",
                gj_is_true(gj_get(b, "address_64bit")) ? ", 64-bit" : "",
                gj_get_s(b, "bus_address") ? " at " : "", nz(gj_get_s(b, "bus_address"), ""));
        }
        if (gj_get(d, "rom_size"))
        {
            long long rs = 0;
            char sz[48];
            gj_get_i(d, "rom_size", &rs);
            gi_format_bytes(sz, sizeof(sz), rs);
            row(o, 1, 0, "Option ROM", "size only; the ROM is not read", "%s", sz);
        }
        rebar_rows(o, gj_get(d, "resizable_bar"));
        ref_rows(o, gj_get(d, "reference"));
    }
    if (list && !list->count)
        row(o, 1, 1, "Display controllers", NULL, "none found");
}

static void timing_row(struct out *o, int level, const char *label, const gj *m)
{
    long long w = 0, h = 0, pc = 0, ht = 0, vt = 0, rr = 0, fl = 0;
    char hz[32] = "", clk[32], scan[80];
    gj_get_i(m, "hdisp", &w);
    gj_get_i(m, "vdisp", &h);
    gj_get_i(m, "pixel_clock_hz", &pc);
    gj_get_i(m, "htotal", &ht);
    gj_get_i(m, "vtotal", &vt);
    if (gj_get_i(m, "refresh_mhz", &rr) && rr > 0)
        gi_format_mhz(hz, sizeof(hz), rr);
    gi_format_hz(clk, sizeof(clk), (unsigned long long)(pc < 0 ? 0 : pc));
    /* from the number, so older reports get today's wording */
    if (gj_get_i(m, "flags", &fl))
        gi_sync_flags_text(scan, sizeof(scan), (unsigned long)fl);
    else
        snprintf(scan, sizeof(scan), "%s", nz(gj_get_s(m, "scan"), "?"));
    row(o, level, 0, label, nz(gj_get_s(m, "description"), NULL), "%lldx%lld%s%s, clock %s (%lld Hz), total %lldx%lld, %s",
        w, h, hz[0] ? " @ " : "", hz, clk, pc, ht, vt, scan);
}

static void mode_rows(struct out *o, const gj *modes)
{
    const gj *l, *m, *f;
    long long ids = 0;
    char buf[300] = "";
    size_t k = 0;
    if (!modes)
        return;
    if (gj_get_s(modes, "status") && strcmp(gj_get_s(modes, "status"), "ok"))
    {
        row(o, 2, 1, "Display modes", NULL, "%s", gj_get_s(modes, "status"));
        return;
    }
    l = gj_get(modes, "list");
    gj_get_i(modes, "mode_ids", &ids);
    for (f = gj_get(modes, "pixel_formats") ? gj_get(modes, "pixel_formats")->first : NULL; f && k < sizeof(buf) - 1;
         f = f->next)
        k += (size_t)snprintf(buf + k, sizeof(buf) - k, "%s%s", k ? ", " : "", nz(f->s, "?"));
    row(o, 1, 0, "Display modes", gj_get_s(modes, "source"), "%lu timings, %lld mode IDs%s", l ? (unsigned long)l->count : 0ul,
        ids, gj_is_true(gj_get(modes, "truncated")) ? " (list cut)" : "");
    if (buf[0])
        row(o, 2, 0, "Pixel formats", NULL, "%s", buf);
    for (m = l ? l->first : NULL; m; m = m->next)
        timing_row(o, 2, "Mode", m);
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
        srow(o, 1, d, "version", "Version", "resident module");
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
            mode_rows(o, gj_get(x, "modes"));
        }
        mode_rows(o, gj_get(d, "modes"));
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
        if (gj_get(t, "sync") && (!gj_get_s(gj_get(t, "sync"), "status") ||
                                   !strcmp(gj_get_s(gj_get(t, "sync"), "status"), "ok")))
        {
            long long rr = 0;
            char hz[32];
            timing_row(o, 1, "Mode timing", gj_get(t, "sync"));
            if (gj_get_i(t, "refresh_mhz", &rr) && rr > 0)
            {
                gi_format_mhz(hz, sizeof(hz), rr);
                row(o, 1, 0, "Refresh rate", "derived from the driver's pixel clock and totals", "%s", hz);
            }
            srow(o, 2, gj_get(t, "sync"), "source", "Timing from", NULL);
        }
        else if (gj_get(t, "sync"))
            row(o, 1, 1, "Mode timing", NULL, "%s", nz(gj_get_s(gj_get(t, "sync"), "reason"), "unavailable"));
        {
            const gj *m = gj_get(t, "measured");
            long long mr = 0, fr = 0, iv = 0, un = 0;
            if (m && gj_get_i(m, "refresh_mhz", &mr) && mr > 0)
            {
                char hz[32], pm[32] = "";
                gj_get_i(m, "frames", &fr);
                gj_get_i(m, "interval_ms", &iv);
                gi_format_mhz(hz, sizeof(hz), mr);
                if (!gj_get_i(m, "uncertainty_mhz", &un))
                    un = gi_measure_tolerance_mhz(mr, iv, 0);
                if (un > 0)
                    gi_format_mhz(pm, sizeof(pm), un);
                row(o, 1, 0, "Measured refresh", "display frame counter, independent of the mode figures",
                    "%s%s%s (%lld frames in %lld ms%s)", hz, pm[0] ? " +/- " : "", pm, fr, iv,
                    gj_is_true(gj_get(m, "edge_aligned")) ? ", from frame edge to frame edge" : "");
            }
            else if (m)
                row(o, 1, 1, "Measured refresh", NULL, "%s", nz(gj_get_s(m, "reason"), "unavailable"));
        }
        if (t && gj_get(t, "total_rows"))
        {
            long long tr = 0, tc = 0;
            gj_get_i(t, "total_rows", &tr);
            gj_get_i(t, "total_colorclocks", &tc);
            row(o, 1, 0, "Monitor timing", "DTAG_MNTR, computed by the system from the mode", "%lld rows, %lld colour clocks", tr, tc);
        }
        srow(o, 1, t, "pixel_speed_ns", "DisplayInfo.PixelSpeed", "ns per pixel, 1000000000 / pixel clock");
        srow(o, 1, s, "frontmost", "In front", NULL);
    }
    if (!list || !list->count)
        row(o, 1, 1, "Screens", NULL, "none");
    for (s = gj_get(r, "monitors") ? gj_get(r, "monitors")->first : NULL; s; s = s->next)
        row(o, 0, 0, "Monitor object", "intuition monitorclass", "%s%s%s", nz(gj_get_s(s, "name"), "?"),
            gj_get_s(s, "driver_name") ? ", driver " : "", nz(gj_get_s(s, "driver_name"), ""));
    row(o, 0, 0, "EDID", NULL, "not available: AROS display drivers do not publish the monitor's EDID");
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

static int is_present(const gj *file)
{
    const char *s = gj_get_s(file, "status");
    return s && !strcmp(s, "present");
}

static void sec_vulkan(const gj *r, struct out *o)
{
    const gj *v = gj_get(r, "vulkan"), *x, *y, *l, *g;
    long long n = 0, m = 0;
    if (!v)
        return;
    l = gj_get(v, "stages");
    row(o, 0, 0, "What is shown, step by step", NULL, "nothing was started for this section");
    for (x = l ? l->first : NULL; x; x = x->next)
    {
        const char *st = nz(gj_get_s(x, "status"), "?"), *why = gj_get_s(x, "detail");
        int bad = strstr(st, "fail") || !strcmp(st, "rejected") || !strcmp(st, "wrong interface") ||
                  !strcmp(st, "could not be opened") || !strcmp(st, "incomplete") || !strcmp(st, "contradictory");
        if (!why || (bad && gj_get_s(x, "reason")))
            why = gj_get_s(x, "reason");
        row(o, 1, bad ? 2 : 0, nz(gj_get_s(x, "label"), "?"), nz(gj_get_s(x, "source"), "no evidence"), "%s%s%s", st,
            why ? ": " : "", why ? why : "");
        if (gj_get_s(x, "scope"))
            row(o, 2, 0, "holds for", NULL, "%s", gj_get_s(x, "scope"));
        /* Older passive reports omit the explanation for untested probe steps. */
        if (gj_get_s(x, "shows"))
            row(o, 2, 0, "shows", NULL, "%s", gj_get_s(x, "shows"));
    }

    row(o, 0, 0, "Which GPU", NULL, NULL);
    g = gj_get(v, "screen_gpu");
    if (gj_get_s(g, "pci"))
        row(o, 1, 0, "Default screen", gj_get_s(g, "source"), "%s, %s", gj_get_s(g, "pci"), nz(gj_get_s(g, "driver"), "?"));
    else
        row(o, 1, 0, "Default screen", NULL, "%s%s%s", nz(gj_get_s(g, "driver"), ""), gj_get_s(g, "driver") ? ": " : "",
            nz(gj_get_s(g, "reason"), "unknown"));
    g = gj_get(v, "application_gpu");
    if (gj_get_s(g, "device"))
    {
        row(o, 1, 0, "Program", gj_get_s(g, "source"), "%s (%s)", gj_get_s(g, "device"), nz(gj_get_s(g, "api"), "?"));
        row(o, 1, 0, "Program and screen", NULL, "%s", nz(gj_get_s(g, "compared_with_screen"), "unknown"));
    }
    else
        row(o, 1, 0, "Program", NULL, "unknown: %s", nz(gj_get_s(g, "reason"), "no evidence"));

    l = gj_get(v, "cards");
    for (x = l ? l->first : NULL; x; x = x->next)
    {
        row(o, 0, 0, "NVIDIA card", NULL, "%s", nz(gj_get_s(x, "pci"), "?"));
        row(o, 1, 0, "PCI IDs", gj_get_s(x, "ids_source"), "%s", nz(gj_get_s(x, "ids"), "?"));
        y = gj_get(x, "chip_sources");
        for (y = y ? y->first : NULL; y; y = y->next)
            row(o, 1, 0, "Chip", gj_get_s(y, "source"), "%s", nz(gj_get_s(y, "chip"), "?"));
        if (!gj_get_s(x, "chip"))
            row(o, 1, 0, "Chip", NULL, "not known to any source");
    }

    row(o, 0, 0, "Driver files", "file system; a file on disk is not a working driver", NULL);
    l = gj_get(v, "driver_files");
    for (x = l ? l->first : NULL; x; x = x->next)
        row(o, 1, 0, nz(gj_get_s(x, "name"), "?"), gj_get_s(x, "role"), "%s%s%s%s%s", nz(gj_get_s(x, "status"), "?"),
            gj_get_s(x, "version") ? ", " : "", nz(gj_get_s(x, "version"), ""),
            gj_is_true(gj_get(x, "in_memory")) ? ", in memory" : is_present(x) ? ", not in memory" : "",
            gj_get_s(x, "reason") ? gj_get_s(x, "reason") : "");

    g = gj_get(v, "firmware");
    if (g)
    {
        row(o, 0, 0, "Firmware of a GM204", gj_get_s(g, "directory"), "%s", nz(gj_get_s(g, "status"), "?"));
        if (gj_get_s(g, "needed"))
            row(o, 1, 0, "Needed here", NULL, "%s", gj_get_s(g, "needed"));
        l = gj_get(g, "files");
        for (x = l ? l->first : NULL; x; x = x->next, m++)
            if (!strcmp(nz(gj_get_s(x, "status"), "?"), "as released"))
                n++;
            else
                row(o, 1, 0, nz(gj_get_s(x, "name"), "?"), NULL, "%s", nz(gj_get_s(x, "status"), "?"));
        if (m)
            row(o, 1, 0, "Checksums", nz(gj_get_s(g, "compared_with"), ""), "%lld of %lld files as released", n, m);
    }
    g = gj_get(v, "driver_log");
    row(o, 0, 0, "Log of nvgfx.hidd", gj_get_s(g, "date"), "%s%s%s", nz(gj_get_s(g, "path"), "none"),
        gj_get_s(g, "reason") ? ": " : "", nz(gj_get_s(g, "reason"), ""));
    if (gj_get_s(g, "written"))
        row(o, 1, 0, "Written", NULL, "%s", gj_get_s(g, "written"));
    if (gj_get_s(g, "chip"))
        row(o, 1, 0, "Chip named", NULL, "%s (%s)", gj_get_s(g, "chip"), nz(gj_get_s(g, "chip_register"), "?"));
    if (gj_get_s(g, "nvk"))
        row(o, 1, 0, "NVK", NULL, "%s", gj_get_s(g, "nvk"));
    l = gj_get(g, "firmware_unavailable");
    for (x = l ? l->first : NULL; x; x = x->next)
        row(o, 1, 0, "No firmware for", !strcmp(nz(x->s, ""), "pmu") ? "normal: there is none for this chip family" : NULL,
            "%s", nz(x->s, "?"));
    if ((g = gj_get(v, "imported")))
    {
        long long k = 0;
        gj_get_i(g, "lines_known", &k);
        row(o, 0, 0, "Text given", gj_get_s(g, "date"), "%s, %lld known line%s", nz(gj_get_s(g, "file"), "?"), k, k == 1 ? "" : "s");
        row(o, 1, 0, "Origin", NULL, "%s", nz(gj_get_s(g, "origin"), "?"));
        l = gj_get(g, "firmware_not_opened");
        for (x = l ? l->first : NULL; x; x = x->next)
            row(o, 1, 1, "Not opened by the driver", NULL, "%s", nz(x->s, "?"));
        l = gj_get(g, "renderers");
        for (x = l ? l->first : NULL; x; x = x->next)
            row(o, 1, 0, "Renderer named", NULL, "%s", nz(gj_get_s(x, "text"), "?"));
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
    case GI_SEC_CARD: return gj_get(r, "pci") != NULL || gj_get(r, "drivers") != NULL;
    case GI_SEC_SUMMARY: return gj_get(r, "summary") != NULL;
    case GI_SEC_INCIDENT: return gj_get(r, "capture") != NULL;
    case GI_SEC_SYSTEM: return gj_get(r, "system") != NULL;
    case GI_SEC_ADAPTERS: return gj_get(r, "pci") != NULL;
    case GI_SEC_DRIVERS: return gj_get(r, "drivers") != NULL;
    case GI_SEC_SCREENS: return gj_get(r, "screens") != NULL;
    case GI_SEC_SENSORS: return gj_get(r, "sensors") != NULL;
    case GI_SEC_VIRGL: return gj_get(r, "virgl") != NULL;
    case GI_SEC_PROBE: return 1;
    case GI_SEC_VULKAN: return gj_get(r, "vulkan") != NULL;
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
    case GI_SEC_CARD: gi_view_card(r, -1, fn, ud); break;
    case GI_SEC_SUMMARY: sec_summary(r, &o); break;
    case GI_SEC_INCIDENT: sec_incident(r, &o); break;
    case GI_SEC_SYSTEM: sec_system(r, &o); break;
    case GI_SEC_ADAPTERS: sec_adapters(r, &o); break;
    case GI_SEC_DRIVERS: sec_drivers(r, &o); break;
    case GI_SEC_SCREENS: sec_screens(r, &o); break;
    case GI_SEC_SENSORS: sec_sensors(r, &o); break;
    case GI_SEC_VIRGL: sec_virgl(r, &o); break;
    case GI_SEC_PROBE: sec_probe(r, &o); break;
    case GI_SEC_VULKAN: sec_vulkan(r, &o); break;
    case GI_SEC_COMPONENTS: sec_components(r, &o); break;
    case GI_SEC_ENVIRONMENT: sec_environment(r, &o); break;
    case GI_SEC_COLLECTION: sec_collection(r, &o); break;
    }
}

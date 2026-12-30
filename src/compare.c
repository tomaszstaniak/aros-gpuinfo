/*
 * GPUInfo: what changed between a good and a bad report.
 *
 * Devices are paired by their IDs, never by list position; when two
 * identical cards make a pairing ambiguous the bus address decides, and if
 * that changed as well the pair is left unmatched and said so. Times,
 * durations, free memory and sensor readings are noise and not compared;
 * thresholds and limits are.
 */
#include "gpuinfo.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct cmp
{
    gj *changes;
    gj *notes;
};

static const char *nz(const char *s, const char *f)
{
    return (s && *s) ? s : f;
}

/* Any scalar as text, for comparing and showing; NULL when absent */
static const char *scalar(const gj *n, char *buf, size_t len)
{
    if (!n)
        return NULL;
    switch (n->type)
    {
    case GJ_STR: return n->s;
    case GJ_REAL: return n->s;
    case GJ_INT: snprintf(buf, len, "%lld", n->i); return buf;
    case GJ_BOOL: return n->i ? "yes" : "no";
    case GJ_NULL: return "(not available)";
    default: break;
    }
    /* a measurement: its value or status */
    if (n->type == GJ_OBJ && gj_get(n, "status"))
    {
        long long v;
        if (gj_get_i(n, "value", &v))
        {
            snprintf(buf, len, "%lld%s%s", v, gj_get_s(n, "unit") ? " " : "", nz(gj_get_s(n, "unit"), ""));
            return buf;
        }
        snprintf(buf, len, "(%s)", nz(gj_get_s(n, "status"), "?"));
        return buf;
    }
    return NULL;
}

static void change(struct cmp *c, const char *group, const char *subject, const char *field,
                   const char *good, const char *bad, const char *note)
{
    gj *e = gj_push(c->changes, gj_obj());
    gj_set_str(e, "group", group);
    gj_set(e, "subject", subject ? gj_str(subject) : gj_null());
    gj_set_str(e, "field", field);
    gj_set(e, "good", good ? gj_str(good) : gj_null());
    gj_set(e, "bad", bad ? gj_str(bad) : gj_null());
    if (note)
        gj_set_str(e, "note", note);
}

static void note(struct cmp *c, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void note(struct cmp *c, const char *fmt, ...)
{
    char buf[400];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    gj_push(c->notes, gj_str(buf));
}

static void field(struct cmp *c, const char *group, const char *subject, const gj *a, const gj *b,
                  const char *key, const char *label)
{
    char ba[64], bb[64];
    const char *x = scalar(gj_get(a, key), ba, sizeof(ba));
    const char *y = scalar(gj_get(b, key), bb, sizeof(bb));
    if (!x && !y)
        return;
    if (!x || !y || strcmp(x, y))
        change(c, group, subject, label ? label : key, x ? x : "(absent)", y ? y : "(absent)", NULL);
}

/* An array of strings joined, sorted order not assumed */
static void joined(const gj *arr, char *buf, size_t len)
{
    const gj *x;
    buf[0] = 0;
    for (x = arr ? arr->first : NULL; x; x = x->next)
    {
        char tmp[64];
        const char *s = scalar(x, tmp, sizeof(tmp));
        /* "name (driver:N)": the id inside is per report, drop it */
        char clean[96];
        snprintf(clean, sizeof(clean), "%s", s ? s : "?");
        if (strstr(clean, " (driver:"))
            *strstr(clean, " (driver:") = 0;
        snprintf(buf + strlen(buf), len - strlen(buf), "%s%s", buf[0] ? ", " : "", clean);
    }
}

/*** Adapters ***************************************************************/

static int same_ids(const gj *a, const gj *b)
{
    static const char *const keys[] = { "vendor_id", "product_id", "subsystem_vendor_id", "subsystem_id", NULL };
    int i;
    for (i = 0; keys[i]; i++)
    {
        const char *x = gj_get_s(a, keys[i]), *y = gj_get_s(b, keys[i]);
        if (!x || !y || strcmp(x, y))
            return 0;
    }
    return 1;
}

static int count_same(const gj *list, const gj *dev)
{
    const gj *x;
    int n = 0;
    for (x = list ? list->first : NULL; x; x = x->next)
        if (same_ids(x, dev))
            n++;
    return n;
}

/* The PCIe link: maximum and current, as "PCIe 3.0 x16" */
static void link_of(const gj *p, const char *sp, const char *wd, char *buf, size_t len)
{
    long long s = 0, w = 0;
    buf[0] = 0;
    if (!p || !gj_get_s(p, "status") || strcmp(gj_get_s(p, "status"), "ok"))
        return;
    gj_get_i(p, sp, &s);
    gj_get_i(p, wd, &w);
    gi_pcie_link_text(buf, len, (int)s, (int)w);
}

static void link_changes(struct cmp *c, const char *subject, const gj *x, const gj *y)
{
    const gj *px = gj_get(x, "pcie"), *py = gj_get(y, "pcie");
    char a[48], b[48];
    if (!px || !py)
        return;     /* an older report without the link: nothing to compare */
    link_of(px, "max_speed", "max_width", a, sizeof(a));
    link_of(py, "max_speed", "max_width", b, sizeof(b));
    if (strcmp(a, b))
        change(c, "adapters", subject, "PCIe link maximum", a[0] ? a : "(not read)", b[0] ? b : "(not read)",
               "the card or its slot reports other capabilities");
    link_of(px, "current_speed", "current_width", a, sizeof(a));
    link_of(py, "current_speed", "current_width", b, sizeof(b));
    if (strcmp(a, b))
        change(c, "adapters", subject, "PCIe link now", a[0] ? a : "(not read)", b[0] ? b : "(not read)",
               "a lower speed when idle is normal; a narrower link points to the slot or the card's seating");
    link_of(gj_get(px, "upstream"), "max_speed", "max_width", a, sizeof(a));
    link_of(gj_get(py, "upstream"), "max_speed", "max_width", b, sizeof(b));
    if (strcmp(a, b))
        change(c, "adapters", subject, "upstream port maximum", a[0] ? a : "(not read)", b[0] ? b : "(not read)",
               "another slot or a changed board setting");
}

static const gj *bar_at(const gj *dev, long long idx)
{
    const gj *x;
    for (x = gj_get(dev, "bars") ? gj_get(dev, "bars")->first : NULL; x; x = x->next)
    {
        long long i = -1;
        if (gj_get_i(x, "index", &i) && i == idx)
            return x;
    }
    return NULL;
}

static const gj *rebar_at(const gj *dev, long long idx)
{
    const gj *x;
    for (x = gj_path(dev, "resizable_bar.bars") ? gj_path(dev, "resizable_bar.bars")->first : NULL; x; x = x->next)
    {
        long long i = -1;
        if (gj_get_i(x, "index", &i) && i == idx)
            return x;
    }
    return NULL;
}

static void bar_size(char *buf, size_t len, const gj *b, const char *key)
{
    long long v = 0;
    if (b && gj_get_i(b, key, &v))
        gi_format_bytes(buf, len, v);
    else
        snprintf(buf, len, "(absent)");
}

/* Every BAR either report has, in both directions */
static void bar_changes(struct cmp *c, const char *subject, const gj *x, const gj *y)
{
    long long idx;
    for (idx = 0; idx < 6; idx++)
    {
        const gj *bx = bar_at(x, idx), *by = bar_at(y, idx), *rx = rebar_at(x, idx), *ry = rebar_at(y, idx);
        char label[48], a[32], b[32];
        if (!bx && !by && !rx && !ry)
            continue;
        snprintf(label, sizeof(label), "BAR %lld size", idx);
        bar_size(a, sizeof(a), bx, "size");
        bar_size(b, sizeof(b), by, "size");
        if (strcmp(a, b))
            change(c, "adapters", subject, label, a, b,
                   "an address window: firmware settings such as Resizable BAR or Above 4G decoding change it");
        if (bx && by)
        {
            snprintf(label, sizeof(label), "BAR %lld type", idx);
            field(c, "adapters", subject, bx, by, "kind", label);
            snprintf(label, sizeof(label), "BAR %lld prefetchable", idx);
            field(c, "adapters", subject, bx, by, "prefetchable", label);
            snprintf(label, sizeof(label), "BAR %lld 64-bit", idx);
            field(c, "adapters", subject, bx, by, "address_64bit", label);
            if (gj_get_s(bx, "bus_address") && gj_get_s(by, "bus_address") &&
                strcmp(gj_get_s(bx, "bus_address"), gj_get_s(by, "bus_address")))
            {
                snprintf(label, sizeof(label), "BAR %lld address", idx);
                change(c, "adapters", subject, label, gj_get_s(bx, "bus_address"), gj_get_s(by, "bus_address"),
                       "minor: firmware places the windows anew after hardware or setting changes");
            }
        }
        snprintf(label, sizeof(label), "Resizable BAR %lld size", idx);
        bar_size(a, sizeof(a), rx, "current_size");
        bar_size(b, sizeof(b), ry, "current_size");
        if ((rx || ry) && strcmp(a, b))
            change(c, "adapters", subject, label, a, b, "the size the Resizable BAR control selects");
    }
    {
        const char *sx = gj_get_s(gj_get(x, "resizable_bar"), "status"), *sy = gj_get_s(gj_get(y, "resizable_bar"), "status");
        /* "not present" in reports before 0.3.0-r3 means "absent" */
        if (sx && !strcmp(sx, "not present"))
            sx = "absent";
        if (sy && !strcmp(sy, "not present"))
            sy = "absent";
        if (sx && !strncmp(sx, "unknown", 7))
            sx = "unavailable";
        if (sy && !strncmp(sy, "unknown", 7))
            sy = "unavailable";
        if (sx && sy && strcmp(sx, sy))
            change(c, "adapters", subject, "Resizable BAR", sx, sy, NULL);
    }
}

static void compare_adapters(struct cmp *c, const gj *g, const gj *b)
{
    const gj *lg = gj_path(g, "pci.display_controllers"), *lb = gj_path(b, "pci.display_controllers");
    const gj *x, *y;
    char used[64];
    int i;

    memset(used, 0, sizeof(used));
    for (x = lg ? lg->first : NULL; x; x = x->next)
    {
        const gj *match = NULL;
        const char *addr = gj_get_s(x, "address");
        int ambiguous = count_same(lg, x) > 1 || count_same(lb, x) > 1;
        char subject[128], dg[256], db[256];
        for (i = 0, y = lb ? lb->first : NULL; y; y = y->next, i++)
        {
            if (i < 64 && used[i])
                continue;
            if (!same_ids(x, y))
                continue;
            if (ambiguous)
            {
                /* identical cards: only the same address pairs them */
                const char *ya = gj_get_s(y, "address");
                if (!addr || !ya || strcmp(addr, ya))
                    continue;
            }
            match = y;
            if (i < 64)
                used[i] = 1;
            break;
        }
        snprintf(subject, sizeof(subject), "%s %s:%s", nz(addr, "?"), nz(gj_get_s(x, "vendor_id"), "?"),
                 nz(gj_get_s(x, "product_id"), "?"));
        if (!match)
        {
            change(c, "adapters", subject, "present", "yes", "no",
                   ambiguous ? "identical adapters at changed addresses are not paired" : NULL);
            continue;
        }
        if (addr && gj_get_s(match, "address") && strcmp(addr, gj_get_s(match, "address")))
            change(c, "adapters", subject, "address", addr, gj_get_s(match, "address"),
                   "same IDs at another address: the boot order or slot changed");
        field(c, "adapters", subject, x, match, "revision", "revision");
        field(c, "adapters", subject, x, match, "owner", "owner");
        link_changes(c, subject, x, match);
        field(c, "adapters", subject, gj_get(x, "msi"), gj_get(match, "msi"), "enabled", "MSI enabled");
        field(c, "adapters", subject, gj_get(x, "msix"), gj_get(match, "msix"), "enabled", "MSI-X enabled");
        bar_changes(c, subject, x, match);
        joined(gj_get(x, "drivers"), dg, sizeof(dg));
        joined(gj_get(match, "drivers"), db, sizeof(db));
        if (strcmp(dg, db))
            change(c, "adapters", subject, "drivers", dg[0] ? dg : "(none)", db[0] ? db : "(none)", NULL);
    }
    for (i = 0, y = lb ? lb->first : NULL; y; y = y->next, i++)
    {
        char subject[128];
        if (i < 64 && used[i])
            continue;
        snprintf(subject, sizeof(subject), "%s %s:%s", nz(gj_get_s(y, "address"), "?"),
                 nz(gj_get_s(y, "vendor_id"), "?"), nz(gj_get_s(y, "product_id"), "?"));
        change(c, "adapters", subject, "present", "no", "yes", NULL);
    }
}

/*** Drivers ****************************************************************/

static const gj *find_by(const gj *list, const char *key, const char *value)
{
    const gj *x;
    for (x = list ? list->first : NULL; x && value; x = x->next)
        if (gj_get_s(x, key) && !strcmp(gj_get_s(x, key), value))
            return x;
    return NULL;
}

static void compare_drivers(struct cmp *c, const gj *g, const gj *b)
{
    const gj *lg = gj_get(g, "drivers"), *lb = gj_get(b, "drivers"), *x;
    for (x = lg ? lg->first : NULL; x; x = x->next)
    {
        const char *name = gj_get_s(x, "name");
        const gj *y = find_by(lb, "name", name);
        char pg[128], pb[128];
        if (!y)
        {
            change(c, "drivers", nz(name, "?"), "present", "yes", "no", NULL);
            continue;
        }
        field(c, "drivers", name, x, y, "hardware_name", "hardware");
        if (gj_get(x, "version") && gj_get(y, "version"))
            field(c, "drivers", name, x, y, "version", "version");
        field(c, "drivers", name, x, y, "driver_name", "CyberGraphX name");
        field(c, "drivers", name, x, y, "windowed", "hosted window");
        field(c, "drivers", name, gj_get(x, "memory"), gj_get(y, "memory"), "total", "video memory");
        field(c, "drivers", name, gj_get(x, "memory"), gj_get(y, "memory"), "addressable_total", "addressable window");
        joined(gj_get(x, "pci"), pg, sizeof(pg));
        joined(gj_get(y, "pci"), pb, sizeof(pb));
        if (strcmp(pg, pb))
            change(c, "drivers", name, "PCI device", pg[0] ? pg : "(none)", pb[0] ? pb : "(none)", NULL);
        {
            const gj *dg = gj_get(x, "displays"), *db = gj_get(y, "displays");
            size_t ng = dg ? dg->count : 0, nb = db ? db->count : 0;
            if (ng != nb)
            {
                char a[16], bb[16];
                snprintf(a, sizeof(a), "%lu", (unsigned long)ng);
                snprintf(bb, sizeof(bb), "%lu", (unsigned long)nb);
                change(c, "drivers", name, "displays", a, bb, NULL);
            }
        }
    }
    for (x = lb ? lb->first : NULL; x; x = x->next)
        if (!find_by(lg, "name", gj_get_s(x, "name")))
            change(c, "drivers", nz(gj_get_s(x, "name"), "?"), "present", "no", "yes", NULL);
}

/*** Screens, renderer ******************************************************/

static const gj *default_screen(const gj *r)
{
    const gj *list = gj_get(r, "screens"), *s;
    for (s = list ? list->first : NULL; s; s = s->next)
        if (gj_is_true(gj_get(s, "default")))
            return s;
    return NULL;
}

static void compare_screens(struct cmp *c, const gj *g, const gj *b)
{
    const gj *x = default_screen(g), *y = default_screen(b);
    static const char *const keys[] =
    {
        "width", "height", "depth", "pixel_format", "bytes_per_pixel", "bytes_per_row", "mode_name",
        "monitor", "driver_name", "display", NULL
    };
    int i;
    if (!x || !y)
    {
        if (x || y)
            change(c, "display mode", "default screen", "present", x ? "yes" : "no", y ? "yes" : "no", NULL);
        return;
    }
    for (i = 0; keys[i]; i++)
        field(c, "display mode", "default screen", x, y, keys[i], NULL);
    {
        const gj *tx = gj_get(x, "timing"), *ty = gj_get(y, "timing");
        static const char *const tk[] = { "pixel_clock_hz", "htotal", "vtotal", "flags", NULL };
        long long rx = 0, ry = 0;
        if (gj_get(tx, "sync") && gj_get(ty, "sync"))
            for (i = 0; tk[i]; i++)
                field(c, "display mode", "default screen", gj_get(tx, "sync"), gj_get(ty, "sync"), tk[i], NULL);
        if (gj_get_i(tx, "refresh_mhz", &rx) && gj_get_i(ty, "refresh_mhz", &ry) && rx != ry)
        {
            char a[32], b[32];
            gi_format_mhz(a, sizeof(a), rx);
            gi_format_mhz(b, sizeof(b), ry);
            change(c, "display mode", "default screen", "refresh rate", a, b, "derived from the driver's timing");
        }
        field(c, "display mode", "default screen", tx, ty, "pixel_speed_ns", "DisplayInfo.PixelSpeed");
    }
}

/* A test is named by its name and stage together */
static void test_label(const gj *t, char *buf, size_t len)
{
    snprintf(buf, len, "%s%s%s", nz(gj_get_s(t, "name"), "?"), gj_get_s(t, "stage") ? " / " : "",
             nz(gj_get_s(t, "stage"), ""));
}

static const gj *find_test(const gj *list, const gj *t)
{
    const gj *x;
    char a[128], b[128];
    test_label(t, a, sizeof(a));
    for (x = list ? list->first : NULL; x; x = x->next)
    {
        test_label(x, b, sizeof(b));
        if (!strcmp(a, b))
            return x;
    }
    return NULL;
}

static void compare_renderer(struct cmp *c, const gj *g, const gj *b)
{
    const gj *pg = gj_get(g, "probe"), *pb = gj_get(b, "probe"), *t;
    char sg[256], sb[256];
    const char *vg = gj_sval(gj_get(gj_path(g, "virgl.env.VirGL-Status"), "value"));
    const char *vb = gj_sval(gj_get(gj_path(b, "virgl.env.VirGL-Status"), "value"));
    if ((vg || vb) && (!vg || !vb || strcmp(vg, vb)))
        change(c, "renderer", "VirGL", "last program status", vg ? vg : "(unset)", vb ? vb : "(unset)",
               "last OpenGL program in each session, not necessarily the reported one");
    if (!pg && !pb)
        return;
    if (!pg || !pb)
    {
        note(c, "The render test ran only in the %s report; renderer results cannot be compared.", pg ? "good" : "bad");
        return;
    }
    field(c, "renderer", "render test", pg, pb, "status", "result");
    field(c, "renderer", "render test", pg, pb, "renderer", "GL_RENDERER");
    field(c, "renderer", "render test", pg, pb, "version", "GL_VERSION");
    field(c, "renderer", "render test", pg, pb, "vendor", "GL_VENDOR");
    field(c, "capability", "render test", pg, pb, "max_texture_size", "max texture size");
    field(c, "capability", "render test", pg, pb, "extensions", "extension count");
    for (t = gj_get(pg, "tests") ? gj_get(pg, "tests")->first : NULL; t; t = t->next)
    {
        const gj *u = find_test(gj_get(pb, "tests"), t);
        test_label(t, sg, sizeof(sg));
        if (!u)
            change(c, "test result", sg, "result", nz(gj_get_s(t, "result"), "?"), "(not run)", NULL);
        else if (strcmp(nz(gj_get_s(t, "result"), "?"), nz(gj_get_s(u, "result"), "?")))
            change(c, "test result", sg, "result", nz(gj_get_s(t, "result"), "?"), nz(gj_get_s(u, "result"), "?"),
                   gj_get_s(u, "detail"));
    }
    for (t = gj_get(pb, "tests") ? gj_get(pb, "tests")->first : NULL; t; t = t->next)
    {
        if (find_test(gj_get(pg, "tests"), t))
            continue;
        test_label(t, sb, sizeof(sb));
        change(c, "test result", sb, "result", "(not run)", nz(gj_get_s(t, "result"), "?"), gj_get_s(t, "detail"));
    }
}

/*** Libraries, environment, sensors, warnings ******************************/

static void compare_components(struct cmp *c, const gj *g, const gj *b)
{
    const gj *lg = gj_path(g, "components.loaded"), *lb = gj_path(b, "components.loaded"), *x;
    const gj *fg = gj_path(g, "components.files"), *fb = gj_path(b, "components.files");
    for (x = lg ? lg->first : NULL; x; x = x->next)
    {
        const gj *y = find_by(lb, "name", gj_get_s(x, "name"));
        if (!y)
            change(c, "libraries", nz(gj_get_s(x, "name"), "?"), "in memory", nz(gj_get_s(x, "version"), "?"),
                   "(not loaded)", NULL);
        else
            field(c, "libraries", gj_get_s(x, "name"), x, y, "version", "version in memory");
    }
    for (x = lb ? lb->first : NULL; x; x = x->next)
        if (!find_by(lg, "name", gj_get_s(x, "name")))
            change(c, "libraries", nz(gj_get_s(x, "name"), "?"), "in memory", "(not loaded)",
                   nz(gj_get_s(x, "version"), "?"), NULL);
    for (x = fg ? fg->first : NULL; x; x = x->next)
    {
        const gj *y = find_by(fb, "path", gj_get_s(x, "path"));
        if (!y)
            change(c, "libraries", nz(gj_get_s(x, "path"), "?"), "file", "present", "(absent)", NULL);
        else
        {
            field(c, "libraries", gj_get_s(x, "path"), x, y, "version", "file version");
            field(c, "libraries", gj_get_s(x, "path"), x, y, "size", "file size");
        }
    }
    for (x = fb ? fb->first : NULL; x; x = x->next)
        if (!find_by(fg, "path", gj_get_s(x, "path")))
            change(c, "libraries", nz(gj_get_s(x, "path"), "?"), "file", "(absent)", "present", NULL);
}

/* The steps of the Vulkan section, the firmware and the program's GPU */
static void compare_vulkan(struct cmp *c, const gj *g, const gj *b)
{
    const gj *vg = gj_get(g, "vulkan"), *vb = gj_get(b, "vulkan"), *x, *y;
    if (!vg && !vb)
        return;
    if (!vg || !vb)
    {
        note(c, "The %s report has no Vulkan section (made by an older GPUInfo): Vulkan is not compared.", vg ? "bad" : "good");
        return;
    }
    for (x = gj_get(vg, "stages") ? gj_get(vg, "stages")->first : NULL; x; x = x->next)
        if ((y = find_by(gj_get(vb, "stages"), "stage", gj_get_s(x, "stage"))))
            field(c, "vulkan", gj_get_s(x, "label"), x, y, "status", "status");
    field(c, "vulkan", "GM204 firmware", gj_get(vg, "firmware"), gj_get(vb, "firmware"), "status", "files");
    field(c, "vulkan", "program", gj_get(vg, "application_gpu"), gj_get(vb, "application_gpu"), "device", "device");
}

static void compare_environment(struct cmp *c, const gj *g, const gj *b)
{
    const gj *eg = gj_get(g, "environment"), *eb = gj_get(b, "environment"), *x;
    for (x = eg ? eg->first : NULL; x; x = x->next)
    {
        const char *name = gj_get_s(x, "name");
        const gj *y = find_by(eb, "name", name);
        if (name && !strncmp(name, "VirGL-", 6))
            continue;   /* compared under renderer */
        if (!y)
            change(c, "environment", nz(name, "?"), "ENV:", nz(gj_get_s(x, "env"), "(unset)"), "(unset)", NULL);
        else
            field(c, "environment", name, x, y, "env", "ENV:");
    }
    for (x = eb ? eb->first : NULL; x; x = x->next)
    {
        const char *name = gj_get_s(x, "name");
        if (name && strncmp(name, "VirGL-", 6) && !find_by(eg, "name", name))
            change(c, "environment", name, "ENV:", "(unset)", nz(gj_get_s(x, "env"), "(unset)"), NULL);
    }
}

/* A provider's identity: maker, class, what it measures, and for several
   identical providers their order among those with the same identity
   (providers carry no serial number, so order is all that tells them apart) */
static void sensor_key_ex(const gj *list, const gj *s, char *buf, size_t len, int always)
{
    const gj *mon = gj_get(s, "monitors"), *x;
    char base[160], other[160];
    int nth = 0, total = 0;
    snprintf(base, sizeof(base), "%s/%s/%s", nz(gj_get_s(s, "hardware_name"), "?"), nz(gj_get_s(s, "class"), "?"),
             (mon && mon->first) ? nz(gj_get_s(mon->first, "pci"), "?") : "unassigned");
    for (x = list ? list->first : NULL; x; x = x->next)
    {
        const gj *m = gj_get(x, "monitors");
        snprintf(other, sizeof(other), "%s/%s/%s", nz(gj_get_s(x, "hardware_name"), "?"),
                 nz(gj_get_s(x, "class"), "?"), (m && m->first) ? nz(gj_get_s(m->first, "pci"), "?") : "unassigned");
        if (strcmp(base, other))
            continue;
        if (x == s)
            nth = total;
        total++;
    }
    /* for pairing the number is always there, so one provider pairs with
       the first of two; in labels only when there are several */
    if (total > 1 || always)
        snprintf(buf, len, "%s #%d", base, nth + 1);
    else
        snprintf(buf, len, "%s", base);
}

static void sensor_key(const gj *list, const gj *s, char *buf, size_t len)
{
    sensor_key_ex(list, s, buf, len, 0);
}

static const gj *sensor_match(const gj *from, const gj *s, const gj *to)
{
    char k[200], ky[200];
    const gj *y;
    sensor_key_ex(from, s, k, sizeof(k), 1);
    for (y = to ? to->first : NULL; y; y = y->next)
    {
        sensor_key_ex(to, y, ky, sizeof(ky), 1);
        if (!strcmp(k, ky))
            return y;
    }
    return NULL;
}

static void compare_sensors(struct cmp *c, const gj *g, const gj *b)
{
    const gj *og = gj_path(g, "sensors.objects"), *ob = gj_path(b, "sensors.objects"), *x, *y;
    const char *sg = nz(gj_get_s(gj_get(g, "sensors"), "status"), "ok"), *sb = nz(gj_get_s(gj_get(b, "sensors"), "status"), "ok");
    if (!strcmp(sg, "no answer") || !strcmp(sb, "no answer"))
    {
        /* not read is not absent */
        if (strcmp(sg, sb))
            change(c, "sensors", "all", "status", sg, sb, NULL);
        return;
    }
    for (x = og ? og->first : NULL; x; x = x->next)
    {
        char kx[200];
        const gj *match = sensor_match(og, x, ob), *e;
        sensor_key(og, x, kx, sizeof(kx));
        if (!match)
        {
            change(c, "sensors", kx, "present", "yes", "no", NULL);
            continue;
        }
        /* thresholds and limits, not readings */
        for (e = gj_get(x, "entries") ? gj_get(x, "entries")->first : NULL; e; e = e->next)
        {
            const gj *f = gj_get_s(e, "id") ? find_by(gj_get(match, "entries"), "id", gj_get_s(e, "id")) : NULL;
            const char *kind = gj_get_s(e, "kind");
            char label[80];
            if (!gj_get_s(e, "id"))
                continue;   /* an entry that did not answer has no name to pair it by */
            if (!f)
            {
                change(c, "sensors", kx, nz(gj_get_s(e, "id"), "entry"), "present", "(absent)", NULL);
                continue;
            }
            snprintf(label, sizeof(label), "%s unit", nz(gj_get_s(e, "id"), "?"));
            field(c, "sensors", kx, e, f, "unit", label);
            if (kind && !strcmp(kind, "threshold"))
            {
                snprintf(label, sizeof(label), "%s threshold", nz(gj_get_s(e, "id"), "?"));
                field(c, "sensors", kx, e, f, "value", label);
            }
            snprintf(label, sizeof(label), "%s maximum", nz(gj_get_s(e, "id"), "?"));
            field(c, "sensors", kx, e, f, "max", label);
        }
        /* entries only the second report has */
        for (e = gj_get(match, "entries") ? gj_get(match, "entries")->first : NULL; e; e = e->next)
            if (gj_get_s(e, "id") && !find_by(gj_get(x, "entries"), "id", gj_get_s(e, "id")))
                change(c, "sensors", kx, gj_get_s(e, "id"), "(absent)", "present", NULL);
    }
    for (y = ob ? ob->first : NULL; y; y = y->next)
        if (!sensor_match(ob, y, og))
        {
            char ky[200];
            sensor_key(ob, y, ky, sizeof(ky));
            change(c, "sensors", ky, "present", "no", "yes", NULL);
        }
}

static void compare_warnings(struct cmp *c, const gj *g, const gj *b)
{
    const gj *wg = gj_get(g, "warnings"), *wb = gj_get(b, "warnings"), *x;
    for (x = wb ? wb->first : NULL; x; x = x->next)
        if (!find_by(wg, "code", gj_get_s(x, "code")))
            change(c, "warnings", nz(gj_get_s(x, "code"), "?"), "warning", "(none)",
                   nz(gj_get_s(x, "message"), "?"), NULL);
    for (x = wg ? wg->first : NULL; x; x = x->next)
        if (!find_by(wb, "code", gj_get_s(x, "code")))
            change(c, "warnings", nz(gj_get_s(x, "code"), "?"), "warning", nz(gj_get_s(x, "message"), "?"),
                   "(gone)", NULL);
}

static void ident(gj *out, const char *key, const gj *r)
{
    gj *o = gj_set_obj(out, key);
    gj_set(o, "time", gj_str(gj_sval(gj_path(r, "capture.time"))));
    gj_set(o, "target", gj_str(gj_sval(gj_path(r, "tool.target"))));
    gj_set(o, "tool_version", gj_str(gj_sval(gj_path(r, "tool.version"))));
    gj_set(o, "application", gj_str(gj_sval(gj_path(r, "incident.application"))));
    gj_set(o, "symptom", gj_str(gj_sval(gj_path(r, "incident.symptom"))));
    gj_set(o, "steps", gj_str(gj_sval(gj_path(r, "incident.steps"))));
    gj_set(o, "presentation", gj_str(gj_sval(gj_path(r, "incident.presentation"))));
    gj_set_bool(o, "render_test", gj_get(r, "probe") != NULL);
}

gj *gi_compare(const gj *good, const gj *bad)
{
    gj *out = gj_obj();
    struct cmp c;
    long long sg = 0, sb = 0;
    const char *tg, *tb;
    if (!out)
        return NULL;
    gj_set_str(out, "schema", "gpuinfo-comparison");
    gj_set_int(out, "schema_version", 1);
    ident(out, "good", good);
    ident(out, "bad", bad);
    c.notes = gj_set_arr(out, "notes");
    c.changes = gj_set_arr(out, "changes");

    gj_get_i(good, "schema_version", &sg);
    gj_get_i(bad, "schema_version", &sb);
    if (sg != sb)
        note(&c, "The reports have different schema versions (%lld and %lld); fields new in one are listed as absent "
             "in the other.", sg, sb);
    tg = gj_sval(gj_path(good, "tool.target"));
    tb = gj_sval(gj_path(bad, "tool.target"));
    if (tg && tb && strcmp(tg, tb))
        note(&c, "The reports come from different targets (%s and %s): library versions are not comparable.", tg, tb);

    field(&c, "system", "system", gj_get(good, "system"), gj_get(bad, "system"), "abi", "ABI");
    field(&c, "system", "system", gj_get(good, "system"), gj_get(bad, "system"), "exec", "exec.library");
    field(&c, "system", "system", gj_get(good, "system"), gj_get(bad, "system"), "graphics_library", "graphics.library");
    field(&c, "system", "system", gj_get(good, "system"), gj_get(bad, "system"), "hiddclass", "hiddclass.hidd");
    compare_adapters(&c, good, bad);
    compare_drivers(&c, good, bad);
    compare_screens(&c, good, bad);
    compare_renderer(&c, good, bad);
    compare_components(&c, good, bad);
    compare_vulkan(&c, good, bad);
    compare_environment(&c, good, bad);
    compare_sensors(&c, good, bad);
    compare_warnings(&c, good, bad);
    if (!gj_get(good, "probe") && !gj_get(bad, "probe"))
        note(&c, "Missing evidence: neither report has a render test; run GPUInfo PROBE on both systems to compare "
             "renderers and pixel results.");
    if (!gj_sval(gj_path(bad, "incident.steps")))
        note(&c, "Missing evidence: the bad report has no steps to reproduce.");
    note(&c, "Not compared: capture times, durations, free memory and sensor readings (they change between any "
         "two runs).");
    return out;
}

char *gi_compare_text(const gj *cmpr, size_t *len)
{
    const gj *ch = gj_get(cmpr, "changes"), *n = gj_get(cmpr, "notes"), *x;
    const char *group = NULL;
    size_t cap = 4096, used = 0;
    char *buf = malloc(cap);
    char line[1024];

    if (!buf)
        return NULL;
    buf[0] = 0;
#define ADD(s) do { size_t l_ = strlen(s); while (used + l_ + 1 > cap) { char *nb_ = realloc(buf, cap *= 2); \
    if (!nb_) { free(buf); return NULL; } buf = nb_; } memcpy(buf + used, s, l_ + 1); used += l_; } while (0)

    snprintf(line, sizeof(line), "GPUInfo comparison\n  good: %s, %s%s%s\n  bad:  %s, %s%s%s\n",
             nz(gj_sval(gj_path(cmpr, "good.time")), "?"), nz(gj_sval(gj_path(cmpr, "good.target")), "?"),
             gj_sval(gj_path(cmpr, "good.application")) ? ", " : "", nz(gj_sval(gj_path(cmpr, "good.application")), ""),
             nz(gj_sval(gj_path(cmpr, "bad.time")), "?"), nz(gj_sval(gj_path(cmpr, "bad.target")), "?"),
             gj_sval(gj_path(cmpr, "bad.application")) ? ", " : "", nz(gj_sval(gj_path(cmpr, "bad.application")), ""));
    ADD(line);
    if (gj_sval(gj_path(cmpr, "bad.symptom")) || gj_sval(gj_path(cmpr, "bad.steps")))
    {
        snprintf(line, sizeof(line), "\nProblem (bad report)\n  What is wrong: %s\n  Steps: %s\n  Shown: %s\n",
                 nz(gj_sval(gj_path(cmpr, "bad.symptom")), "(not given)"),
                 nz(gj_sval(gj_path(cmpr, "bad.steps")), "(not given)"),
                 nz(gj_sval(gj_path(cmpr, "bad.presentation")), "(not given)"));
        ADD(line);
    }
    ADD("\nObserved differences (facts from the two reports; causes are not inferred)\n");
    if (!ch || !ch->count)
        ADD("\nNo meaningful differences.\n");
    for (x = ch ? ch->first : NULL; x; x = x->next)
    {
        const char *g = gj_get_s(x, "group");
        if (!group || !g || strcmp(group, g))
        {
            snprintf(line, sizeof(line), "\n%s\n", nz(g, "?"));
            ADD(line);
            group = g;
        }
        snprintf(line, sizeof(line), "  %s: %s: %s -> %s%s%s%s\n", nz(gj_get_s(x, "subject"), "?"),
                 nz(gj_get_s(x, "field"), "?"), nz(gj_get_s(x, "good"), "?"), nz(gj_get_s(x, "bad"), "?"),
                 gj_get_s(x, "note") ? " (" : "", nz(gj_get_s(x, "note"), ""), gj_get_s(x, "note") ? ")" : "");
        ADD(line);
    }
    if (n && n->count)
    {
        ADD("\nNotes\n");
        for (x = n->first; x; x = x->next)
        {
            snprintf(line, sizeof(line), "  %s\n", nz(gj_sval(x), ""));
            ADD(line);
        }
    }
#undef ADD
    if (len)
        *len = used;
    return buf;
}

/*
 * GPUInfo: the main facts of one adapter.
 *
 * Built from the report alone, so the window, the Shell and a loaded
 * report show the same. Every fact names where it comes from; a fact that
 * is missing says why instead of showing 0.
 */
#include "gpuinfo.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *nz(const char *s, const char *fallback)
{
    return (s && *s) ? s : fallback;
}

static const gj *adapter(const gj *r, int index)
{
    return gj_at(gj_path(r, "pci.display_controllers"), (size_t)index);
}

int gi_adapter_count(const gj *r)
{
    const gj *l = gj_path(r, "pci.display_controllers");
    if (l && l->count)
        return (int)l->count;
    /* No PCI list (hosted system, or PCI unavailable): one entry for the
       driver of the default screen, if there is one */
    return gj_get(r, "drivers") && gj_get(r, "drivers")->count ? 1 : 0;
}

/* The driver entries that declare this PCI address */
static const gj *driver_of(const gj *r, const char *addr, int nth)
{
    const gj *x, *p;
    for (x = gj_get(r, "drivers") ? gj_get(r, "drivers")->first : NULL; x; x = x->next)
        for (p = gj_get(x, "pci") ? gj_get(x, "pci")->first : NULL; p; p = p->next)
            if (addr && p->s && !strcmp(p->s, addr) && nth-- == 0)
                return x;
    return NULL;
}

static const gj *screen_of(const gj *r, const char *driver_id)
{
    const gj *s, *best = NULL;
    for (s = gj_get(r, "screens") ? gj_get(r, "screens")->first : NULL; s; s = s->next)
        if (driver_id && gj_get_s(s, "driver") && !strcmp(gj_get_s(s, "driver"), driver_id))
        {
            if (gj_is_true(gj_get(s, "default")))
                return s;
            if (!best)
                best = s;
        }
    return best;
}

void gi_adapter_title(const gj *r, int index, char *buf, size_t len)
{
    const gj *d = adapter(r, index);
    if (!d)
    {
        const gj *x = gj_at(gj_get(r, "drivers"), 0);
        snprintf(buf, len, "%s", nz(gj_get_s(x, "hardware_name"), nz(gj_get_s(x, "name"), "Display")));
        return;
    }
    snprintf(buf, len, "%s  %s", nz(gj_get_s(d, "address"), "?"),
             nz(gj_get_s(d, "product_name"), nz(gj_get_s(gj_path(d, "reference.fields"), "name"), "unknown device")));
}

struct facts
{
    struct gi_fact *f;
    int n, max;
};

static struct gi_fact *fact(struct facts *fs, const char *label, const char *source, int available,
                            const char *fmt, ...) __attribute__((format(printf, 5, 6)));
static struct gi_fact *fact(struct facts *fs, const char *label, const char *source, int available,
                            const char *fmt, ...)
{
    struct gi_fact *f;
    va_list ap;
    if (fs->n >= fs->max)
        return NULL;
    f = &fs->f[fs->n++];
    f->label = label;
    f->available = available;
    snprintf(f->source, sizeof(f->source), "%s", source ? source : "");
    va_start(ap, fmt);
    vsnprintf(f->value, sizeof(f->value), fmt, ap);
    va_end(ap);
    return f;
}

static long long mem_of(const gj *drv, const char *key, int *have)
{
    const gj *m = gj_get(gj_get(drv, "memory"), key);
    long long v = 0;
    const char *st = gj_get_s(m, "status");
    *have = (!st || !strcmp(st, "ok")) && gj_get_i(m, "value", &v);
    return v;
}

static void sensors_line(const gj *r, const char *addr, struct facts *fs)
{
    const gj *s, *e, *m;
    char temp[48] = "", fan[48] = "", power[80] = "", volt[48] = "";
    int any = 0;
    for (s = gj_path(r, "sensors.objects") ? gj_path(r, "sensors.objects")->first : NULL; s; s = s->next)
    {
        int mine = 0;
        for (m = gj_get(s, "monitors") ? gj_get(s, "monitors")->first : NULL; m; m = m->next)
            if (addr && gj_get_s(m, "pci") && !strcmp(gj_get_s(m, "pci"), addr))
                mine = 1;
        if (!mine)
            continue;
        any = 1;
        for (e = gj_get(s, "entries") ? gj_get(s, "entries")->first : NULL; e; e = e->next)
        {
            const char *id = gj_get_s(e, "id"), *kind = gj_get_s(e, "kind"), *st = gj_get_s(e, "status");
            long long v = 0, code = 0, max = 0;
            if (!id || (st && strcmp(st, "ok")) || (kind && strcmp(kind, "reading")) || !gj_get_i(e, "value", &v))
                continue;
            gj_get_i(e, "unit_code", &code);
            gj_get_i(e, "max", &max);
            if (code == 9 || code == 5)
                gi_format_unit_value(temp, sizeof(temp), v, code);
            else if (code == 4)
                gi_format_unit_value(fan, sizeof(fan), v, code);
            else if ((code == 3 && !fan[0]) && strstr(id, "Duty"))
                gi_format_unit_value(fan, sizeof(fan), v, code);
            else if (code == 12 || code == 8)
            {
                char a[32], b[32];
                gi_format_unit_value(a, sizeof(a), v, code);
                if (max > 0)
                {
                    gi_format_unit_value(b, sizeof(b), max, code);
                    snprintf(power, sizeof(power), "%s (limit %s)", a, b);
                }
                else
                    snprintf(power, sizeof(power), "%s", a);
            }
            else if (code == 10 || code == 6)
                gi_format_unit_value(volt, sizeof(volt), v, code);
        }
    }
    if (!any)
    {
        const char *st = nz(gj_get_s(gj_get(r, "sensors"), "status"), "ok");
        fact(fs, "Sensors", "", 0, "%s", !strcmp(st, "no answer") ?
             nz(gj_get_s(gj_get(r, "sensors"), "reason"), "no answer") :
             strcmp(st, "ok") ? "telemetry is not available on this system" : "no sensor declares that it measures this card");
        return;
    }
    {
        const char *at = gj_path(r, "sensors.read_at") ? gj_sval(gj_path(r, "sensors.read_at")) : NULL;
        if (at)
            fact(fs, "Sensors read", "local clock", 1, "%s", at);
    }
    fact(fs, "Temperature", "driver sensor", temp[0] != 0, "%s", temp[0] ? temp : "not reported");
    fact(fs, "Fan", "driver sensor", fan[0] != 0, "%s", fan[0] ? fan : "not reported");
    fact(fs, "Board power", "driver sensor", power[0] != 0, "%s", power[0] ? power : "not reported");
    if (volt[0])
        fact(fs, "Core voltage", "driver sensor", 1, "%s", volt);
}

/* "reference", with what the record describes when the data file says */
static const char *ref_source(const gj *ref)
{
    static char buf[48];
    const char *scope = gj_get_s(ref, "scope");
    snprintf(buf, sizeof(buf), "reference%s%s", scope ? ": " : "", scope ? scope : "");
    return buf;
}

static void ref_fact(struct facts *fs, const gj *ref, const char *key, const char *label)
{
    const char *v = gj_get_s(ref, key);
    if (v)
        fact(fs, label, ref_source(ref), 1, "%s", v);
}

int gi_adapter_facts(const gj *r, int index, struct gi_fact *out, int max)
{
    struct facts fs = { out, 0, max };
    const gj *d = adapter(r, index), *drv = NULL, *scr, *ref, *p;
    const char *addr = d ? gj_get_s(d, "address") : NULL;
    char buf[160];

    if (d)
    {
        const char *kind = gj_get_s(d, "kind");
        const char *virt = (kind && !strcmp(kind, "virtual")) ? nz(gj_get_s(d, "kind_basis"), "emulated") : NULL;
        ref = gj_path(d, "reference.fields");
        fact(&fs, "Name", gj_get_s(d, "product_name") ? "pci.ids" : (gj_get_s(ref, "name") ? ref_source(ref) : ""),
             1, "%s", nz(gj_get_s(d, "product_name"), nz(gj_get_s(ref, "name"), "not in DEVS:pci.ids")));
        fact(&fs, "Vendor", gj_get_s(d, "vendor_name") ? "pci.ids" : "", 1, "%s",
             nz(gj_get_s(d, "vendor_name"), nz(gj_get_s(d, "vendor_id"), "?")));
        if (gj_get_s(d, "subsystem_vendor_name") || gj_get_s(d, "subsystem_name"))
            fact(&fs, "Board", "pci.ids (subsystem IDs)", 1, "%s%s%s", nz(gj_get_s(d, "subsystem_vendor_name"), ""),
                 gj_get_s(d, "subsystem_name") ? ", " : "", nz(gj_get_s(d, "subsystem_name"), ""));
        else
            fact(&fs, "Board", "", 0, "subsystem %s:%s not in DEVS:pci.ids", nz(gj_get_s(d, "subsystem_vendor_id"), "?"),
                 nz(gj_get_s(d, "subsystem_id"), "?"));
        if (gj_get_s(ref, "chip") || gj_get_s(ref, "family"))
            fact(&fs, "Chip", ref_source(ref), 1, "%s%s%s", nz(gj_get_s(ref, "chip"), ""),
                 gj_get_s(ref, "chip") && gj_get_s(ref, "family") ? ", " : "", nz(gj_get_s(ref, "family"), ""));
        else
            fact(&fs, "Chip", "", 0, "%s", virt ? "emulated device" : "not in the reference data");
        fact(&fs, "PCI IDs", "PCI config", 1, "%s:%s, subsystem %s:%s, revision %s",
             nz(gj_get_s(d, "vendor_id"), "?"), nz(gj_get_s(d, "product_id"), "?"),
             nz(gj_get_s(d, "subsystem_vendor_id"), "?"), nz(gj_get_s(d, "subsystem_id"), "?"),
             nz(gj_get_s(d, "revision"), "?"));
        fact(&fs, "PCI address", "pci.hidd", 1, "%s", nz(addr, "?"));

        drv = driver_of(r, addr, 0);
        if (virt)
            fact(&fs, "Kind", "PCI IDs", 1, "virtual: %s", virt);
        else if (kind && !strcmp(kind, "physical"))
            fact(&fs, "Kind", "PCI vendor ID (older report)", 1, "physical device");
        else if (kind)
            fact(&fs, "Kind", "PCI IDs", strcmp(kind, "unknown") != 0, "%s", kind);

        /* Bus interface */
        p = gj_get(d, "pcie");
        if (p && gj_get_s(p, "status") && !strcmp(gj_get_s(p, "status"), "ok"))
        {
            long long ms = 0, mw = 0, cs = 0, cw = 0;
            char a[48], b[48];
            gj_get_i(p, "max_speed", &ms);
            gj_get_i(p, "max_width", &mw);
            gj_get_i(p, "current_speed", &cs);
            gj_get_i(p, "current_width", &cw);
            gi_pcie_link_text(a, sizeof(a), (int)ms, (int)mw);
            gi_pcie_link_text(b, sizeof(b), (int)cs, (int)cw);
            if (cw == 0)
                fact(&fs, "Bus interface", "PCI config", 1, "%s, link down", a);
            else if (gi_pcie_gts((int)ms) && gi_pcie_gts((int)cs))
                fact(&fs, "Bus interface", "PCI config", 1, "%s @ %s (%s GT/s maximum, %s GT/s now)%s", a, b,
                     gi_pcie_gts((int)ms), gi_pcie_gts((int)cs), (cs < ms) ? "; lower when idle is normal" : "");
            else
                fact(&fs, "Bus interface", "PCI config", 1, "%s @ %s", a, b);
        }
        else if (gj_is_true(gj_get(d, "pci_express")))
            fact(&fs, "Bus interface", "", 0, "PCI Express, link %s%s%s",
                 !p ? "not in this report" : nz(gj_get_s(p, "status"), "not read"),
                 gj_get_s(p, "reason") ? ": " : "", nz(gj_get_s(p, "reason"), ""));
        else
            fact(&fs, "Bus interface", "PCI config", 1, "PCI (no PCI Express capability)");

        if (gj_get(d, "msi") || gj_get(d, "msix"))
        {
            long long ts = 0, ve = 0;
            const gj *mx = gj_get(d, "msix"), *mi = gj_get(d, "msi"), *ix = gj_get(d, "intx");
            int has_mi = gj_is_true(gj_get(mi, "present")), has_mx = gj_is_true(gj_get(mx, "present"));
            char other[48];
            snprintf(other, sizeof(other), "%s%s%s", has_mi ? "MSI" : "", has_mi && has_mx ? " and " : "",
                     has_mx ? "MSI-X" : "");
            gj_get_i(mx, "table_size", &ts);
            gj_get_i(mi, "vectors_enabled", &ve);
            /* What the registers enable; whether a driver handles the
               interrupts is not visible in them */
            if (gj_is_true(gj_get(mx, "enabled")))
                snprintf(buf, sizeof(buf), "MSI-X enabled (table of %lld)", ts);
            else if (gj_is_true(gj_get(mi, "enabled")))
                snprintf(buf, sizeof(buf), "MSI enabled (%lld vector%s)", ve, ve == 1 ? "" : "s");
            else if (!ix || !gj_get_s(ix, "pin") || strcmp(nz(gj_get_s(ix, "status"), ""), "ok"))
                snprintf(buf, sizeof(buf), "%s%s", other[0] ? other : "no MSI or MSI-X capability",
                         other[0] ? " not enabled; line interrupt not read" : "");
            else if (!strcmp(gj_get_s(ix, "pin"), "none"))
                snprintf(buf, sizeof(buf), "none enabled: no interrupt pin%s%s%s", other[0] ? ", " : "", other,
                         other[0] ? " not enabled" : "");
            else if (gj_is_true(gj_get(ix, "disabled_by_command")))
                snprintf(buf, sizeof(buf), "none enabled: %s disabled in the Command register%s%s%s",
                         gj_get_s(ix, "pin"), other[0] ? ", " : "", other, other[0] ? " not enabled" : "");
            else
                snprintf(buf, sizeof(buf), "line interrupt %s not disabled%s%s%s", gj_get_s(ix, "pin"),
                         other[0] ? ", " : "", other, other[0] ? " not enabled" : "");
            fact(&fs, "Interrupts", "PCI config", 1, "%s", buf);
        }

        {
            const gj *rb = gj_get(d, "resizable_bar");
            const char *st = gj_get_s(rb, "status");
            if (st && !strcmp(st, "ok"))
            {
                const gj *b = gj_at(gj_get(rb, "bars"), 0);
                long long idx = 0, cur = 0;
                char sz[32];
                gj_get_i(b, "index", &idx);
                gj_get_i(b, "current_size", &cur);
                gi_format_bytes(sz, sizeof(sz), cur);
                fact(&fs, "Resizable BAR", "PCI config", 1, "supported, BAR %lld is %s", idx, sz);
            }
            else if (st)
            {
                int absent = !strcmp(st, "not present") || !strcmp(st, "absent");
                fact(&fs, "Resizable BAR", "PCI config", absent, "%s%s%s", absent ? "not supported by the device" : st,
                     !absent && gj_get_s(rb, "reason") ? ": " : "", absent ? "" : nz(gj_get_s(rb, "reason"), ""));
            }
        }
    }
    else
    {
        drv = gj_at(gj_get(r, "drivers"), 0);
        ref = NULL;
        fact(&fs, "Name", "driver", 1, "%s", nz(gj_get_s(drv, "hardware_name"), nz(gj_get_s(drv, "name"), "?")));
        fact(&fs, "PCI", "", 0, "%s", nz(gj_get_s(gj_get(r, "pci"), "reason"), "no PCI display controller"));
    }

    /* Driver */
    if (drv)
    {
        const char *ver = gj_get_s(drv, "version");
        fact(&fs, "Driver", "system", 1, "%s%s%s", nz(gj_get_s(drv, "name"), "?"), ver ? " " : "", ver ? ver : "");
        if (driver_of(r, addr, 1))
            fact(&fs, "Second driver", "system", 1, "%s", nz(gj_get_s(driver_of(r, addr, 1), "name"), "?"));
    }
    else if (d && gj_get_s(d, "owner"))
        fact(&fs, "Driver", "pci.hidd owner", 1, "owned by %s, no graphics driver relation", gj_get_s(d, "owner"));
    else if (d)
    {
        /* Drivers that name no PCI device at all: they may drive this card
           without saying so; GPUInfo does not guess which */
        const gj *x;
        char names[120] = "";
        size_t k = 0;
        for (x = gj_get(r, "drivers") ? gj_get(r, "drivers")->first : NULL; x && k < sizeof(names) - 1; x = x->next)
        {
            const gj *pl = gj_get(x, "pci");
            const char *cls = gj_get_s(x, "class");
            if ((pl && pl->count) || (cls && !strcmp(cls, "hidd.gfx.driver")))
                continue;
            k += (size_t)snprintf(names + k, sizeof(names) - k, "%s%s", k ? ", " : "", nz(gj_get_s(x, "name"), "?"));
        }
        if (names[0])
            fact(&fs, "Driver", "", 0, "none declares this card; %s names no PCI device and may use it", names);
        else
            fact(&fs, "Driver", "", 0, "none: no driver uses this card");
    }

    /* Memory */
    if (drv)
    {
        int ht, hf;
        long long t = mem_of(drv, "total", &ht), f = mem_of(drv, "free", &hf);
        char a[32], b[32];
        if (ht)
        {
            gi_format_bytes(a, sizeof(a), t);
            if (hf && f >= 0 && f <= t)
            {
                char u[32];
                gi_format_bytes(b, sizeof(b), f);
                gi_format_bytes(u, sizeof(u), t - f);
                fact(&fs, "Video memory", "driver; in use = total - free", 1, "%s, %s in use, %s free", a, u, b);
            }
            else if (hf)
            {
                gi_format_bytes(b, sizeof(b), f);
                fact(&fs, "Video memory", "driver", 1, "%s, %s free (more than the total: no use computed)", a, b);
            }
            else
                fact(&fs, "Video memory", "driver", 1, "%s", a);
        }
        else
            fact(&fs, "Video memory", "", 0, "not reported by the driver");
    }
    if (ref)
    {
        if (!drv && gj_get_s(ref, "memory_size_mib"))
            fact(&fs, "Video memory", ref_source(ref), 1, "%s MiB", gj_get_s(ref, "memory_size_mib"));
        if (gj_get_s(ref, "memory_type") || gj_get_s(ref, "memory_bus_width"))
            fact(&fs, "Memory", ref_source(ref), 1, "%s%s%s", nz(gj_get_s(ref, "memory_type"), ""),
                 gj_get_s(ref, "memory_type") && gj_get_s(ref, "memory_bus_width") ? ", " : "",
                 nz(gj_get_s(ref, "memory_bus_width"), ""));
        ref_fact(&fs, ref, "memory_bandwidth", "Bandwidth");
        ref_fact(&fs, ref, "shader_units", "Shader units");
        if (gj_get_s(ref, "base_clock") || gj_get_s(ref, "boost_clock"))
            fact(&fs, "GPU clock", ref_source(ref), 1, "%s%s%s%s", gj_get_s(ref, "base_clock") ? "base " : "",
                 nz(gj_get_s(ref, "base_clock"), ""), gj_get_s(ref, "boost_clock") ? ", boost " : "",
                 nz(gj_get_s(ref, "boost_clock"), ""));
        ref_fact(&fs, ref, "memory_clock", "Memory clock");
        ref_fact(&fs, ref, "board_power", "Board power (spec)");
    }
    {
        long long mc = 0;
        const gj *m = gj_get(gj_get(drv, "memory"), "clock");
        if (m && gj_get_i(m, "value", &mc) && mc > 0)
        {
            char hz[32];
            gi_format_hz(hz, sizeof(hz), (unsigned long long)mc);
            fact(&fs, "Memory clock", "driver", 1, "%s", hz);
        }
    }

    /* Display */
    scr = drv ? screen_of(r, gj_get_s(drv, "id")) : NULL;
    if (scr)
    {
        long long w = 0, h = 0, dp = 0, rr = 0, mr = 0;
        const gj *tm = gj_get(scr, "timing");
        char hz[32] = "", mz[32] = "";
        gj_get_i(scr, "width", &w);
        gj_get_i(scr, "height", &h);
        gj_get_i(scr, "depth", &dp);
        if (gj_get_i(tm, "refresh_mhz", &rr) && rr > 0)
        {
            long long ht = 0, hd = 0, vt = 0, vd = 0;
            const gj *sy = gj_get(tm, "sync");
            gj_get_i(sy, "htotal", &ht);
            gj_get_i(sy, "hdisp", &hd);
            gj_get_i(sy, "vtotal", &vt);
            gj_get_i(sy, "vdisp", &vd);
            gi_format_mhz(hz, sizeof(hz), rr);
            if (ht == hd && vt == vd)
                strncat(hz, " nominal", sizeof(hz) - strlen(hz) - 1);
        }
        if (gj_get_i(gj_get(tm, "measured"), "refresh_mhz", &mr) && mr > 0)
            gi_format_mhz(mz, sizeof(mz), mr);
        if (hz[0] && mz[0])
            fact(&fs, "Screen", "graphics.library", 1, "%lldx%lld, %lld bit, %s from the mode, %s counted", w, h, dp,
                 hz, mz);
        else if (mz[0])
            fact(&fs, "Screen", "graphics.library", 1, "%lldx%lld, %lld bit, %s counted (the mode gives no rate)", w,
                 h, dp, mz);
        else
            fact(&fs, "Screen", "graphics.library", 1, "%lldx%lld, %lld bit%s%s%s", w, h, dp, hz[0] ? ", " : "", hz,
                 hz[0] ? "" : (mz[0] ? "" : ", refresh rate unknown"));
        if (gj_get_s(scr, "display"))
            fact(&fs, "Output", "driver", 1, "%s", gj_get_s(scr, "display"));
    }
    else if (drv)
        fact(&fs, "Screen", "", 0, "no open screen uses this card");

    if (d)
        sensors_line(r, addr, &fs);
    fact(&fs, "VBIOS", "", 0, "not exposed by AROS drivers");
    return fs.n;
}

/*
 * GPUInfo: the summary and the warnings of a report.
 *
 * Works on the report tree alone, so a loaded report is analysed the same
 * way as a fresh one. Raw values are never changed: a warning says what
 * looks inconsistent and leaves the numbers as the provider gave them.
 */
#include "gpuinfo.h"
#include "vulkan.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/*** Units ******************************************************************/

/* telemetry.hidd unit codes (hidd/telemetry.h, vHW_TelemetryUnit_*) */
static const struct
{
    const char *name, *symbol;
    int milli;
} units[] =
{
    { "unknown", "", 0 },
    { "boolean", "", 0 },
    { "raw", "", 0 },
    { "percent", "%", 0 },
    { "rpm", "RPM", 0 },
    { "celsius", "C", 0 },
    { "volts", "V", 0 },
    { "amps", "A", 0 },
    { "watts", "W", 0 },
    { "millicelsius", "C", 1 },
    { "millivolts", "V", 1 },
    { "milliamps", "A", 1 },
    { "milliwatts", "W", 1 },
};
#define NUNITS ((long long)(sizeof(units) / sizeof(units[0])))

const char *gi_unit_name(long long code)
{
    return (code >= 0 && code < NUNITS) ? units[code].name : "unknown";
}

const char *gi_unit_symbol(long long code)
{
    return (code >= 0 && code < NUNITS) ? units[code].symbol : "";
}

int gi_unit_is_milli(long long code)
{
    return (code >= 0 && code < NUNITS) ? units[code].milli : 0;
}

static long long unit_code_of(const gj *e)
{
    long long code = 0;
    if (gj_get_i(e, "unit_code", &code))
        return code;
    return 0;
}

void gi_format_unit_value(char *buf, size_t len, long long value, long long code)
{
    const char *sym = gi_unit_symbol(code);
    if (code == 1)
        snprintf(buf, len, "%s", value ? "yes" : "no");
    else if (gi_unit_is_milli(code))
    {
        long long a = value < 0 ? -value : value;
        long long whole = a / 1000, frac = a % 1000;
        char f[8];
        int n;
        snprintf(f, sizeof(f), "%03lld", frac);
        for (n = 3; n > 0 && f[n - 1] == '0'; n--)
            f[n - 1] = 0;
        snprintf(buf, len, "%s%lld%s%s %s", value < 0 ? "-" : "", whole, f[0] ? "." : "", f, sym);
    }
    else if (*sym)
        snprintf(buf, len, "%lld %s", value, sym);
    else
        snprintf(buf, len, "%lld", value);
}

void gi_format_bytes(char *buf, size_t len, long long bytes)
{
    if (bytes < 0)
        snprintf(buf, len, "%lld bytes", bytes);
    else if (bytes >= 1024LL * 1024 * 1024 && bytes % (1024LL * 1024 * 1024) == 0)
        snprintf(buf, len, "%lld GiB", bytes / (1024LL * 1024 * 1024));
    else if (bytes >= 1024LL * 1024 && bytes % (1024LL * 1024) == 0)
        snprintf(buf, len, "%lld MiB", bytes / (1024LL * 1024));
    else if (bytes >= 1024LL * 1024)
        snprintf(buf, len, "%lld.%lld MiB", bytes / (1024LL * 1024), (bytes % (1024LL * 1024)) * 10 / (1024LL * 1024));
    else if (bytes >= 1024)
        snprintf(buf, len, "%lld KiB", bytes / 1024);
    else
        snprintf(buf, len, "%lld bytes", bytes);
}

/*** Helpers ****************************************************************/

static void drop_member(gj *obj, const char *key)
{
    gj *n, *prev = NULL;
    for (n = obj ? obj->first : NULL; n; prev = n, n = n->next)
    {
        if (n->key && !strcmp(n->key, key))
        {
            if (prev)
                prev->next = n->next;
            else
                obj->first = n->next;
            if (obj->last == n)
                obj->last = prev;
            obj->count--;
            n->next = NULL;
            gj_free(n);
            return;
        }
    }
}

static void warn(gj *list, const char *code, const char *sev, const char *subject, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));

static void warn(gj *list, const char *code, const char *sev, const char *subject, const char *fmt, ...)
{
    char msg[512];
    va_list ap;
    gj *w = gj_push(list, gj_obj());
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    gj_set_str(w, "code", code);
    gj_set_str(w, "severity", sev);
    gj_set_str(w, "message", msg);
    gj_set(w, "subject", subject ? gj_str(subject) : gj_null());
}

static const char *nz(const char *s, const char *fallback)
{
    return (s && *s) ? s : fallback;
}

/* "name 20.3 (date)" or "20.3" -> major, minor */
static int parse_version(const char *s, long *maj, long *min)
{
    const char *p;
    if (!s)
        return 0;
    for (p = s; *p; p++)
    {
        if (*p >= '0' && *p <= '9' && (p == s || p[-1] == ' '))
        {
            char *end;
            *maj = strtol(p, &end, 10);
            if (*end == '.')
            {
                *min = strtol(end + 1, NULL, 10);
                return 1;
            }
        }
    }
    return 0;
}

static const char *basename_of(const char *path)
{
    const char *b = path, *p;
    for (p = path; p && *p; p++)
        if (*p == '/' || *p == ':')
            b = p + 1;
    return b;
}

/*** The checks *************************************************************/

static void check_pci(const gj *r, gj *w)
{
    const gj *pci = gj_get(r, "pci"), *list, *d;
    const char *st = gj_get_s(pci, "status");
    int n = 0;
    if (!pci)
        return;
    if (st && strcmp(st, "ok"))
    {
        warn(w, "PCI_UNAVAILABLE", "info", NULL, "PCI devices could not be listed: %s.",
             nz(gj_get_s(pci, "reason"), "no reason given"));
        return;
    }
    list = gj_get(pci, "display_controllers");
    for (d = list ? list->first : NULL; d; d = d->next)
    {
        const gj *drv = gj_get(d, "drivers");
        n++;
        if ((!drv || !drv->count) && !gj_get_s(d, "owner") && gj_get_s(d, "kind") &&
            !strcmp(gj_get_s(d, "kind"), "virtual"))
            warn(w, "ADAPTER_UNCLAIMED", "info", gj_get_s(d, "address"),
                 "No driver declares the emulated display device at %s (%s). Some drivers for virtual hardware do "
                 "not declare their PCI device; the screen can still come from it.", nz(gj_get_s(d, "address"), "?"),
                 gj_get_s(d, "kind_basis"));
        else if ((!drv || !drv->count) && !gj_get_s(d, "owner"))
            warn(w, "ADAPTER_UNCLAIMED", "info", gj_get_s(d, "address"),
                 "No driver claims the display controller at %s (%s %s). The screen may come from a generic "
                 "or firmware display, or the card is not used.", nz(gj_get_s(d, "address"), "?"),
                 nz(gj_get_s(d, "vendor_id"), "?"), nz(gj_get_s(d, "product_id"), "?"));
    }
    if (!n)
        warn(w, "NO_DISPLAY_CONTROLLER", "info", NULL,
             "No PCI display controller was found. The display may be a firmware framebuffer or a hosted window.");
    else if (n > 1)
        warn(w, "MULTIPLE_ADAPTERS", "info", NULL,
             "%d display controllers. Check which one shows the affected program.", n);
}

static void check_drivers(const gj *r, gj *w)
{
    const gj *drivers = gj_get(r, "drivers"), *d;
    for (d = drivers ? drivers->first : NULL; d; d = d->next)
    {
        const gj *mem = gj_get(d, "memory");
        long long total = -1, freev = -1;
        gj_get_i(gj_get(mem, "total"), "value", &total);
        gj_get_i(gj_get(mem, "free"), "value", &freev);
        if (total >= 0 && freev > total)
            warn(w, "GFX_MEMORY_INCONSISTENT", "warning", gj_get_s(d, "id"),
                 "%s reports more free video memory (%lld) than in total (%lld).",
                 nz(gj_get_s(d, "name"), "A driver"), freev, total);
    }
}

/* The VirGL client's counters are a telemetry object, but no hardware sensor */
static int is_counter_provider(const gj *s)
{
    const char *n = gj_get_s(s, "name"), *hw = gj_get_s(s, "hardware_name");
    return (n && !strcmp(n, "virgl.hidd")) || (hw && strstr(hw, "VirGL client counters"));
}

static long long entry_by_id(const gj *s, const char *id, int *found)
{
    const gj *e;
    long long v = 0;
    *found = 0;
    for (e = gj_get(s, "entries") ? gj_get(s, "entries")->first : NULL; e; e = e->next)
        if (gj_get_s(e, "id") && !strcmp(gj_get_s(e, "id"), id) && gj_get_i(e, "value", &v))
        {
            *found = 1;
            return v;
        }
    return 0;
}

static void check_sensors(const gj *r, gj *w)
{
    const gj *sens = gj_get(r, "sensors"), *objs, *s;
    int unassigned = 0;
    objs = gj_get(sens, "objects");
    for (s = objs ? objs->first : NULL; s; s = s->next)
    {
        const gj *entries = gj_get(s, "entries"), *e;
        const char *sname = nz(gj_get_s(s, "hardware_name"), nz(gj_get_s(s, "name"), "sensor"));
        const char *assoc = gj_get_s(s, "association");
        int unanswered = 0;
        if (is_counter_provider(s))
        {
            int f1, f2, f3;
            long long stops = entry_by_id(s, "Host stops", &f1);
            long long fb = entry_by_id(s, "Software fallbacks", &f2);
            long long fails = entry_by_id(s, "Open failures", &f3);
            if (f1 && stops > 0)
                warn(w, "VIRGL_HOST_STOPPED", "warning", gj_get_s(s, "id"),
                     "Since the VirGL driver started, the host stopped answering %lld time%s "
                     "(a command was given up on).", stops, stops == 1 ? "" : "s");
            if (f2 && fb > 0)
                warn(w, "VIRGL_FALLBACKS", "warning", gj_get_s(s, "id"),
                     "Since the VirGL driver started, %lld OpenGL program%s got the software renderer instead "
                     "(%lld could not get a VirGL context).", fb, fb == 1 ? "" : "s", f3 ? fails : 0);
            continue;
        }
        if (assoc && !strcmp(assoc, "none"))
            unassigned++;
        for (e = entries ? entries->first : NULL; e; e = e->next)
        {
            long long value = 0, max = 0, min = 0;
            const char *st = gj_get_s(e, "status");
            const char *kind = gj_get_s(e, "kind");
            if (st && strcmp(st, "ok"))
            {
                unanswered++;
                continue;
            }
            if (!gj_get_i(e, "value", &value) || !gj_get_i(e, "max", &max))
                continue;
            gj_get_i(e, "min", &min);
            if (gi_check_entry_units(s, e, w))
                continue;
            if (kind && !strcmp(kind, "reading") && max > 0 && value > max)
            {
                char v[48], m[48];
                long long code = unit_code_of(e);
                gi_format_unit_value(v, sizeof(v), value, code);
                gi_format_unit_value(m, sizeof(m), max, code);
                warn(w, "SENSOR_ABOVE_MAXIMUM", "warning", gj_get_s(s, "id"),
                     "%s: %s reads %s but reports a maximum of %s (raw %lld and %lld %s). The provider may "
                     "give the two in different units; the raw values are kept unchanged.",
                     sname, nz(gj_get_s(e, "id"), "entry"), v, m, value, max, gi_unit_name(code));
            }
            if (kind && !strcmp(kind, "reading") && max > 0 && min > max)
                warn(w, "SENSOR_RANGE_INVERTED", "warning", gj_get_s(s, "id"),
                     "%s: %s has a minimum above its maximum (%lld > %lld).", sname,
                     nz(gj_get_s(e, "id"), "entry"), min, max);
        }
        if (unanswered)
            warn(w, "SENSOR_ENTRY_UNANSWERED", "info", gj_get_s(s, "id"),
                 "%s: %d of its entries did not answer.", sname, unanswered);
    }
    /* Identical providers: no serial number tells them apart, only order */
    for (s = objs ? objs->first : NULL; s; s = s->next)
    {
        const gj *x, *m = gj_get(s, "monitors");
        const char *hn = nz(gj_get_s(s, "hardware_name"), "?"), *cl = nz(gj_get_s(s, "class"), "?");
        const char *pci = (m && m->first) ? nz(gj_get_s(m->first, "pci"), "") : "";
        int same = 0, earlier = 0;
        if (is_counter_provider(s))
            continue;
        for (x = objs->first; x; x = x->next)
        {
            const gj *mx = gj_get(x, "monitors");
            if (strcmp(hn, nz(gj_get_s(x, "hardware_name"), "?")) || strcmp(cl, nz(gj_get_s(x, "class"), "?")) ||
                strcmp(pci, (mx && mx->first) ? nz(gj_get_s(mx->first, "pci"), "") : ""))
                continue;
            same++;
            if (x == s && same > 1)
                earlier = 1;
        }
        if (same > 1 && !earlier)
            warn(w, "IDENTICAL_SENSOR_PROVIDERS", "info", gj_get_s(s, "id"),
                 "%d sensor objects of %s %s. They carry no serial number, so they are told apart only by "
                 "their order, which can change between boots.", same, hn,
                 *pci ? "declare the same device" : "declare no device");
    }
    if (unassigned)
        warn(w, "SENSOR_UNASSIGNED", "info", NULL,
             "%d sensor object%s declare%s no device %s measure%s (for example ACPI zones of the board); they "
             "are listed as unassigned.", unassigned, unassigned == 1 ? "" : "s", unassigned == 1 ? "s" : "",
             unassigned == 1 ? "it" : "they", unassigned == 1 ? "s" : "");
}

static void check_virgl(const gj *r, gj *w)
{
    const char *status = gj_sval(gj_get(gj_path(r, "virgl.env.VirGL-Status"), "value"));
    if (!status)
        return;
    if (!strncmp(status, "softpipe", 8))
        warn(w, "VIRGL_FALLBACK", "warning", "virgl",
             "The last OpenGL program got the software renderer instead of VirGL: \"%s\". "
             "This is the last program's result, of unknown age; the affected program may differ.", status);
    else if (strstr(status, "stopped") || strstr(status, "waiting"))
        warn(w, "VIRGL_HOST_DELAY", "warning", "virgl",
             "VirGL reported a slow or stopped host: \"%s\" (last OpenGL program, unknown age).", status);
}

static void check_environment(const gj *r, gj *w)
{
    const gj *env = gj_get(r, "environment"), *e;
    for (e = env ? env->first : NULL; e; e = e->next)
    {
        const char *name = gj_get_s(e, "name");
        const char *a = gj_get_s(e, "env"), *b = gj_get_s(e, "envarc");
        if (!name || !strncmp(name, "VirGL-", 6))
            continue;
        if ((a && b && strcmp(a, b)) || (!a && b))
            warn(w, "ENV_NOT_SAVED_VALUE", "info", name,
                 "%s is \"%s\" now but \"%s\" is saved in ENVARC: for the next start.", name, a ? a : "(unset)", b);
    }
}

static void check_components(const gj *r, gj *w)
{
    const gj *loaded = gj_path(r, "components.loaded"), *files = gj_path(r, "components.files"), *l, *f;
    for (l = loaded ? loaded->first : NULL; l; l = l->next)
    {
        const char *name = gj_get_s(l, "name");
        long lmaj, lmin;
        if (!name || !parse_version(gj_get_s(l, "version"), &lmaj, &lmin))
            continue;
        for (f = files ? files->first : NULL; f; f = f->next)
        {
            const char *path = gj_get_s(f, "path");
            long fmaj, fmin;
            if (!path || strcmp(basename_of(path), name))
                continue;
            if (parse_version(gj_get_s(f, "version"), &fmaj, &fmin) && (fmaj != lmaj || fmin != lmin))
                warn(w, "COMPONENT_VERSION_DIFFERS", "warning", name,
                     "%s in memory is %ld.%ld but %s is %ld.%ld. The system has not been restarted since "
                     "an update, or another copy was loaded.", name, lmaj, lmin, path, fmaj, fmin);
        }
    }
}

static const gj *default_screen(const gj *r)
{
    const gj *list = gj_get(r, "screens"), *s;
    for (s = list ? list->first : NULL; s; s = s->next)
        if (gj_is_true(gj_get(s, "default")))
            return s;
    return list ? list->first : NULL;
}

static void check_screens(const gj *r, gj *w)
{
    const gj *s = default_screen(r);
    long long depth = 0;
    if (s && gj_get_i(s, "depth", &depth) && depth > 0 && depth <= 8)
        warn(w, "SCREEN_PALETTE", "info", nz(gj_get_s(s, "public_name"), NULL),
             "The default screen has %lld bit colour. OpenGL programs need a true-colour (15 bit or more) screen.",
             depth);
    if (s && !gj_get_s(s, "driver_name") && gj_get(s, "width"))
        warn(w, "SCREEN_DRIVER_UNKNOWN", "info", nz(gj_get_s(s, "public_name"), NULL),
             "The driver behind the default screen could not be identified.");
}

static void check_probe(const gj *r, gj *w)
{
    const gj *p = gj_get(r, "probe");
    const char *st = gj_get_s(p, "status");
    if (!p || !st)
        return;
    if (!strcmp(st, "fail"))
        warn(w, "PROBE_FAILED", "warning", "probe", "The render test found a problem: %s.",
             nz(gj_get_s(p, "first_failure"), "see the render test section"));
    else if (!strcmp(st, "incomplete"))
        warn(w, "PROBE_INCOMPLETE", "error", "probe",
             "The render test did not finish; the last step it started was \"%s\".",
             nz(gj_get_s(p, "last_step"), "unknown"));
    else if (!strcmp(st, "no_context"))
        warn(w, "PROBE_NO_CONTEXT", "warning", "probe", "The render test could not create an OpenGL context: %s.",
             nz(gj_get_s(p, "first_failure"), "no reason given"));
}

/*** Presentation modes and their comparison ********************************/

static const char *const mode_keys[GI_MODE_COUNT] = { "system", "scanout3", "scanout2", "off" };
static const char *const mode_labels[GI_MODE_COUNT] = { "Current settings", "Scan-out (3 buffers)",
                                                         "Scan-out (2 buffers)", "Scan-out off" };

const char *gi_mode_key(int mode)
{
    return (mode >= 0 && mode < GI_MODE_COUNT) ? mode_keys[mode] : mode_keys[0];
}

const char *gi_mode_label(int mode)
{
    return (mode >= 0 && mode < GI_MODE_COUNT) ? mode_labels[mode] : mode_labels[0];
}

int gi_mode_from_key(const char *k)
{
    int i;
    if (!k)
        return -1;
    for (i = 0; i < GI_MODE_COUNT; i++)
        if (!strcasecmp(k, mode_keys[i]))
            return i;
    if (!strcmp(k, "3"))
        return GI_MODE_SCANOUT3;
    if (!strcmp(k, "2"))
        return GI_MODE_SCANOUT2;
    return -1;
}

static int mode_of_run(const gj *run)
{
    int m = gi_mode_from_key(gj_get_s(run, "mode"));
    return m < 0 ? GI_MODE_SYSTEM : m;
}

static const gj *find_test_named(const gj *run, const char *name)
{
    const gj *t, *tests = gj_get(run, "tests");
    for (t = tests ? tests->first : NULL; t; t = t->next)
        if (gj_get_s(t, "name") && !strcmp(gj_get_s(t, "name"), name))
            return t;
    return NULL;
}

/* Time per frame in hundredths of a millisecond, -1 when unknown */
static long frame_centi_ms(const gj *run)
{
    const gj *t = find_test_named(run, "frame-time"), *v;
    long long ms;
    if (!t)
        return -1;
    v = gj_get(t, "frame_ms_avg");
    if (v && (v->type == GJ_REAL || v->type == GJ_STR) && v->s)
        return (long)(atof(v->s) * 100.0 + 0.5);
    if (v && v->type == GJ_INT)
        return (long)(v->i * 100);
    if (gj_get_i(t, "ms_per_frame", &ms))
        return (long)(ms * 100);
    return -1;
}

int gi_modes_worth_running(const gj *r, char *why, size_t len)
{
    const gj *p = gj_get(r, "probe"), *so;
    const char *st = gj_get_s(p, "status"), *q, *sysv;
    if (!p || !st)
    {
        snprintf(why, len, "the test in the current settings has not run");
        return 0;
    }
    if (!strcmp(st, "no_context") || !strcmp(st, "incomplete"))
    {
        snprintf(why, len, "the test in the current settings %s", !strcmp(st, "no_context") ?
                 "got no OpenGL context" : "did not finish");
        return 0;
    }
    so = gj_get(p, "scanout");
    q = gj_get_s(so, "query");
    if (!q || strcmp(q, "ok"))
    {
        snprintf(why, len, "this system cannot tell whether scan-out is used (%s), so the modes cannot be told apart",
                 q ? q : "not reported");
        return 0;
    }
    if (gj_is_true(gj_get(so, "active")))
        return 1;
    sysv = gj_sval(gj_path(p, "env_system.MESA3DGL_NOSCANOUT"));
    if (sysv && *sysv)
        return 1;
    snprintf(why, len, "scan-out was not used for the test window: the screen's driver does not offer it here. "
             "The other modes would give the same result");
    return 0;
}

struct runinfo
{
    const gj *run;
    int mode, done, render_ok, win_fail, win_inconclusive, scanout, plane;
    long frame;
    char fail_test[40];
};

static void run_info(const gj *run, struct runinfo *ri)
{
    static const char *const win_tests[] = { "presentation", "resize-cycles", "frame-sequence", NULL };
    const char *st = gj_get_s(run, "status");
    const gj *t, *tests = gj_get(run, "tests");
    const gj *steps = gj_get(find_test_named(run, "resize-cycles"), "steps");
    const gj *active = gj_path(run, "scanout.active");
    const char *query = gj_get_s(gj_get(run, "scanout"), "query");
    int i;
    memset(ri, 0, sizeof(*ri));
    ri->run = run;
    ri->mode = mode_of_run(run);
    ri->done = st && (!strcmp(st, "pass") || !strcmp(st, "fail"));
    ri->render_ok = ri->done;
    for (t = tests ? tests->first : NULL; t; t = t->next)
    {
        const char *res = gj_get_s(t, "result"), *stage = gj_get_s(t, "stage");
        if (stage && !strcmp(stage, "readback") && res && !strcmp(res, "fail"))
            ri->render_ok = 0;
    }
    /* Older probes grouped GL and window mismatches under presentation. */
    for (t = steps ? steps->first : NULL; t; t = t->next)
    {
        const char *gl = gj_get_s(t, "gl");
        if (gl && strcmp(gl, "ok"))
            ri->render_ok = 0;
    }
    for (i = 0; win_tests[i]; i++)
    {
        const char *res = gj_get_s(find_test_named(run, win_tests[i]), "result");
        if (res && !strcmp(res, "fail"))
        {
            if (!ri->win_fail)
                snprintf(ri->fail_test, sizeof(ri->fail_test), "%s", win_tests[i]);
            ri->win_fail = 1;
        }
        else if (!res || strcmp(res, "pass"))
            ri->win_inconclusive = 1;
    }
    ri->scanout = query && !strcmp(query, "ok") && active && active->type == GJ_BOOL
                      ? gj_is_true(active) : -1;
    ri->plane = gj_is_true(gj_path(run, "scanout.on_plane"));
    ri->frame = frame_centi_ms(run);
}

static void modes_list(char *out, size_t n, const struct runinfo *ri, int count, int (*pick)(const struct runinfo *))
{
    int i;
    out[0] = 0;
    for (i = 0; i < count; i++)
    {
        size_t l = strlen(out);
        if (!pick(&ri[i]))
            continue;
        snprintf(out + l, n - l, "%s%s", l ? ", " : "", gi_mode_label(ri[i].mode));
    }
}

static int pick_scan_fail(const struct runinfo *r) { return r->done && r->scanout == 1 && r->win_fail; }
static int pick_scan_pass(const struct runinfo *r) { return r->done && r->scanout == 1 && !r->win_fail && !r->win_inconclusive; }
static int pick_done(const struct runinfo *r) { return !r->done; }
static int pick_scan_plane(const struct runinfo *r) { return r->done && r->scanout == 1 && r->win_inconclusive; }

static void diag(gj *d, gj *w, const char *code, const char *sev, const char *fmt, ...)
    __attribute__((format(printf, 5, 6)));

static void diag(gj *d, gj *w, const char *code, const char *sev, const char *fmt, ...)
{
    char msg[600];
    va_list ap;
    gj *x = gj_push(d, gj_obj());
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    gj_set_str(x, "code", code);
    gj_set_str(x, "severity", sev);
    gj_set_str(x, "text", msg);
    if (w && strcmp(sev, "info"))
        warn(w, code, sev, "probe", "%s", msg);
}

/* report["render_diagnosis"]: what the runs in the different modes say
   together. Rebuilt on every analysis. */
static void diagnose(gj *r, gj *w)
{
    struct runinfo ri[1 + 8];
    const gj *p = gj_get(r, "probe"), *modes = gj_get(r, "probe_modes"), *x;
    gj *d;
    int n = 0, i, plain_pass = 0, plain_fail = 0, scan_done = 0, scan_fail = 0, verified_pass = 0, render_bad = 0,
        render_runs = 0;
    char list[300], list2[300];
    if (!p && !modes)
        return;
    d = gj_arr();
    if (p)
        run_info(p, &ri[n++]);
    for (x = modes ? modes->first : NULL; x && n < (int)(sizeof(ri) / sizeof(ri[0])); x = x->next)
        run_info(x, &ri[n++]);
    for (i = 0; i < n; i++)
    {
        if (!ri[i].done)
            continue;
        render_runs++;
        if (!ri[i].render_ok)
            render_bad++;
        if (ri[i].scanout < 0)
            continue;
        if (!ri[i].win_inconclusive && !ri[i].win_fail && !strcmp(gj_get_s(ri[i].run, "status"), "pass"))
        {
            verified_pass++;
            if (!ri[i].scanout)
                plain_pass++;
        }
        if (ri[i].scanout)
        {
            scan_done++;
            scan_fail += ri[i].win_fail;
        }
        else
            plain_fail += ri[i].win_fail;
    }

    if (n == 1)
    {
        if (ri[0].render_ok && ri[0].plane && ri[0].win_inconclusive)
            diag(d, NULL, "PRESENTATION_ON_PLANE", "info",
                 "The test window was shown by a hardware plane (scan-out). GPUInfo cannot read that picture, so "
                 "the window checks are inconclusive. Compare the modes in OpenGL diagnostics.");
        goto store;
    }

    modes_list(list, sizeof(list), ri, n, pick_done);
    if (list[0])
        diag(d, NULL, "MODE_RUN_INCOMPLETE", "info", "Not finished: %s. Those runs are left out below.", list);
    if (!render_runs)
        goto store;

    if (render_bad == render_runs)
        diag(d, w, "RENDERING_WRONG_ALL_MODES", "warning",
             "OpenGL read back wrong pixels in every completed run. Check rendering before comparing windows.");
    else if (render_bad)
        diag(d, w, "RENDERING_DIFFERS_BY_MODE", "warning",
             "OpenGL read back wrong pixels in some completed runs. See the render test section for the modes.");
    else if (!scan_done && plain_pass == n)
        diag(d, NULL, "SCANOUT_NOT_USED", "info", "No test window used scan-out.");
    else if (scan_fail && plain_pass && !plain_fail)
    {
        modes_list(list, sizeof(list), ri, n, pick_scan_fail);
        modes_list(list2, sizeof(list2), ri, n, pick_scan_pass);
        diag(d, w, "SCANOUT_SUSPECTED", "warning",
             "The window shows wrong pictures only with scan-out on (%s). Without scan-out it is right. "
             "Workaround: start the program with scan-out off (OpenGL diagnostics, Start program).%s%s%s",
             list, list2[0] ? " Passed with scan-out: " : "", list2, list2[0] ? "." : "");
    }
    else if (plain_fail)
        diag(d, w, "WINDOW_WRONG_WITHOUT_SCANOUT", "warning",
             "The window showed wrong pixels with scan-out off. Check the copy from OpenGL to the window.");
    else if (verified_pass == n && plain_pass && scan_done)
        diag(d, NULL, "ALL_MODES_PASS", "info", "All tested modes passed.");
    else if (plain_pass && !plain_fail && scan_done && !scan_fail)
    {
        modes_list(list, sizeof(list), ri, n, pick_scan_plane);
        diag(d, w, "SCANOUT_CHECK_BY_EYE", "info",
             "Without scan-out the window is right. With scan-out (%s) a hardware plane shows it, so GPUInfo "
             "cannot read the picture. If a program looks wrong only with scan-out, start it with scan-out off "
             "(OpenGL diagnostics, Start program).", list[0] ? list : "on");
    }
    else
        diag(d, NULL, "SCANOUT_UNVERIFIED", "info",
             "GPUInfo could not verify the picture with scan-out both on and off. "
             "Compare the program in both modes visually.");

    {
        char t[400];
        t[0] = 0;
        for (i = 0; i < n; i++)
        {
            size_t l = strlen(t);
            if (ri[i].frame < 0)
                continue;
            snprintf(t + l, sizeof(t) - l, "%s%s %ld.%02ld ms", l ? ", " : "", gi_mode_label(ri[i].mode),
                     ri[i].frame / 100, ri[i].frame % 100);
        }
        if (t[0])
            diag(d, NULL, "FRAME_TIMES", "info", "Time per frame: %s.", t);
    }
store:
    if (d->count)
        gj_set(r, "render_diagnosis", d);
    else
        gj_free(d);
}

/*** The summary ************************************************************/

static void summary(gj *r, gj *sum)
{
    const gj *pci = gj_get(r, "pci"), *list, *d, *s, *sens, *o;
    const char *vg;
    int nsens = 0, assigned = 0;

    list = gj_get(pci, "display_controllers");
    for (d = list ? list->first : NULL; d; d = d->next)
    {
        const gj *drv = gj_get(d, "drivers"), *p = gj_get(d, "pcie");
        const char *dn = (drv && drv->first) ? gj_sval(drv->first) : NULL;
        char link[100] = "";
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
            snprintf(link, sizeof(link), ", %s @ %s", a, b);
        }
        gj_push(sum, gj_strf("Adapter %s: %s %s%s%s%s%s", nz(gj_get_s(d, "address"), "?"),
                             nz(gj_get_s(d, "vendor_name"), nz(gj_get_s(d, "vendor_id"), "?")),
                             nz(gj_get_s(d, "product_name"), nz(gj_get_s(d, "product_id"), "?")),
                             gj_get_s(d, "kind") && !strcmp(gj_get_s(d, "kind"), "virtual") ? " (virtual)" : "",
                             dn ? ", driven by " : (gj_get_s(d, "owner") ? ", owner " : ", no driver declares it"),
                             dn ? dn : nz(gj_get_s(d, "owner"), ""), link));
    }
    if (list && !list->count)
        gj_push(sum, gj_str("No PCI display controller"));

    if ((s = default_screen(r)))
    {
        long long wv = 0, hv = 0, dv = 0;
        gj_get_i(s, "width", &wv);
        gj_get_i(s, "height", &hv);
        gj_get_i(s, "depth", &dv);
        long long rr = 0;
        char hz[72] = "";
        if (gj_get_i(gj_get(s, "timing"), "refresh_mhz", &rr) && rr > 0)
        {
            const gj *sy = gj_get(gj_get(s, "timing"), "sync");
            long long ht = 0, hd = 0, vt = 0, vd = 0;
            gj_get_i(sy, "htotal", &ht);
            gj_get_i(sy, "hdisp", &hd);
            gj_get_i(sy, "vtotal", &vt);
            gj_get_i(sy, "vdisp", &vd);
            hz[0] = ',';
            hz[1] = ' ';
            gi_format_mhz(hz + 2, sizeof(hz) - 10, rr);
            if (ht == hd && vt == vd)
                strncat(hz, " nominal", sizeof(hz) - strlen(hz) - 1);
        }
        {
            long long mr = 0;
            if (gj_get_i(gj_get(gj_get(s, "timing"), "measured"), "refresh_mhz", &mr) && mr > 0)
            {
                char m[24];
                gi_format_mhz(m, sizeof(m), mr);
                snprintf(hz + strlen(hz), sizeof(hz) - strlen(hz), " (%s counted)", m);
            }
        }
        gj_push(sum, gj_strf("Desktop %lldx%lld, %lld bit%s, %s, driver %s", wv, hv, dv, hz,
                             nz(gj_get_s(s, "pixel_format"), "?"), nz(gj_get_s(s, "driver_name"), "unknown")));
    }

    vg = gj_sval(gj_get(gj_path(r, "virgl.env.VirGL-Status"), "value"));
    if (vg)
        gj_push(sum, gj_strf("VirGL, last OpenGL program: %s", vg));

    sens = gj_get(r, "sensors");
    o = gj_get(sens, "objects");
    for (d = o ? o->first : NULL; d; d = d->next)
    {
        const char *a = gj_get_s(d, "association");
        if (is_counter_provider(d))
        {
            int f1, f2, f3, f4;
            long long c = entry_by_id(d, "Live contexts", &f1), res = entry_by_id(d, "Live resources", &f2);
            long long st = entry_by_id(d, "Host stops", &f3), fb = entry_by_id(d, "Software fallbacks", &f4);
            gj_push(sum, gj_strf("VirGL driver counters: %lld live context%s, %lld live resource%s, %lld host stop%s, "
                                 "%lld software fallback%s since the driver started", c, c == 1 ? "" : "s", res,
                                 res == 1 ? "" : "s", st, st == 1 ? "" : "s", fb, fb == 1 ? "" : "s"));
            (void)f1; (void)f2; (void)f3; (void)f4;
            continue;
        }
        nsens++;
        if (a && !strcmp(a, "relation"))
            assigned++;
    }
    if (nsens)
        gj_push(sum, gj_strf("Sensors: %d object%s, %d tied to a device", nsens, nsens == 1 ? "" : "s", assigned));
    else if (sens)
        gj_push(sum, gj_strf("Sensors: none%s", gj_get_s(sens, "reason") ? " (telemetry unavailable)" : ""));

    if (gj_get(r, "probe"))
    {
        const gj *p = gj_get(r, "probe");
        gj_push(sum, gj_strf("Render test: %s%s%s", nz(gj_get_s(p, "status"), "?"),
                             gj_get_s(p, "renderer") ? ", renderer " : "", nz(gj_get_s(p, "renderer"), "")));
    }
    else
        gj_push(sum, gj_str("Render test: not run (passive report)"));
    {
        const gj *d = gj_get(r, "render_diagnosis"), *x;
        for (x = d ? d->first : NULL; x; x = x->next)
        {
            const char *c = gj_get_s(x, "code");
            if (c && strcmp(c, "FRAME_TIMES") && strcmp(c, "MODE_RUN_INCOMPLETE"))
                gj_push(sum, gj_str(nz(gj_get_s(x, "text"), "?")));
        }
    }
}

void gi_analyse(gj *r)
{
    gj *w, *s;
    if (!r || r->type != GJ_OBJ)
        return;
    drop_member(r, "summary");
    drop_member(r, "warnings");
    drop_member(r, "render_diagnosis");
    s = gj_arr();
    w = gj_arr();
    check_probe(r, w);
    diagnose(r, w);
    check_virgl(r, w);
    check_sensors(r, w);
    check_components(r, w);
    check_drivers(r, w);
    check_pci(r, w);
    check_screens(r, w);
    check_environment(r, w);
    gi_check_consistency(r, w);
    gi_vulkan_analyse(r, w);
    summary(r, s);
    /* errors first, then warnings, then notes; order kept within each */
    {
        static const char *const order[] = { "error", "warning", "info", NULL };
        gj *sorted = gj_arr(), *n, *next;
        int k;
        for (k = 0; order[k]; k++)
        {
            gj *prev = NULL;
            for (n = w->first; n; n = next)
            {
                const char *sev = gj_get_s(n, "severity");
                next = n->next;
                if (order[k + 1] && (!sev || strcmp(sev, order[k])))
                {
                    prev = n;
                    continue;
                }
                if (prev)
                    prev->next = next;
                else
                    w->first = next;
                if (w->last == n)
                    w->last = prev;
                w->count--;
                n->next = NULL;
                gj_push(sorted, n);
            }
        }
        gj_free(w);
        w = sorted;
    }
    /* summary and warnings come right after the incident notes */
    {
        gj *inc = gj_get(r, "incident");
        if (inc)
        {
            s->key = strdup("summary");
            w->key = strdup("warnings");
            s->next = w;
            w->next = inc->next;
            inc->next = s;
            if (r->last == inc)
                r->last = w;
            r->count += 2;
        }
        else
        {
            gj_set(r, "summary", s);
            gj_set(r, "warnings", w);
        }
    }
}

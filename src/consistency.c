/*
 * GPUInfo: checks between values that depend on each other.
 *
 * Each finding keeps the values it was computed from, unchanged, and says
 * what it suggests. Nothing here corrects a value. Where two values come
 * from the same calculation in the system, agreement between them proves
 * only the arithmetic, and the text says so.
 */
#include "gpuinfo.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Refresh rates a display mode can plausibly have, in millihertz */
#define REFRESH_MIN_MHZ  20000LL
#define REFRESH_MAX_MHZ  500000LL

void gi_warning(gj *list, const char *code, const char *sev, const char *subject, gj *values, const char *fmt, ...)
{
    char msg[600];
    va_list ap;
    gj *w = gj_push(list, gj_obj());
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    gj_set_str(w, "code", code);
    gj_set_str(w, "severity", sev);
    gj_set_str(w, "message", msg);
    gj_set(w, "subject", subject ? gj_str(subject) : gj_null());
    if (values)
        gj_set(w, "values", values);
}

static const char *nz(const char *s, const char *fallback)
{
    return (s && *s) ? s : fallback;
}

static int geti(const gj *o, const char *key, long long *v)
{
    *v = 0;
    return gj_get_i(o, key, v);
}

static int plausible(long long mhz)
{
    return mhz >= REFRESH_MIN_MHZ && mhz <= REFRESH_MAX_MHZ;
}

/* The refresh rate the same mode would have with the clock scaled by 1000
   (up: mul 1, down: mul 0), computed again rather than scaled, so that
   rates like 59.94 Hz keep their fraction */
static long long scaled_refresh(long long pc, long long htotal, long long vtotal, long long flags, int up)
{
    unsigned long long c = up ? (unsigned long long)pc * 1000ull : (unsigned long long)pc / 1000ull;
    if (pc <= 0 || (up && pc > 4294967LL))
        return 0;
    return gi_refresh_mhz(c, (unsigned long)htotal, (unsigned long)vtotal, (unsigned long)flags);
}

/*** Display timing *********************************************************/

struct timing
{
    long long pc, hdisp, hss, hse, htotal, vdisp, vss, vse, vtotal, flags;
    int have_pc, have_totals;
    long long refresh;      /* derived, mHz; 0 when not computable */
};

static void read_timing(const gj *sync, struct timing *t)
{
    memset(t, 0, sizeof(*t));
    t->have_pc = geti(sync, "pixel_clock_hz", &t->pc);
    geti(sync, "hdisp", &t->hdisp);
    geti(sync, "hsync_start", &t->hss);
    geti(sync, "hsync_end", &t->hse);
    geti(sync, "vdisp", &t->vdisp);
    geti(sync, "vsync_start", &t->vss);
    geti(sync, "vsync_end", &t->vse);
    geti(sync, "flags", &t->flags);
    t->have_totals = geti(sync, "htotal", &t->htotal) & geti(sync, "vtotal", &t->vtotal);
    if (t->have_pc && t->have_totals && t->pc > 0 && t->htotal > 0 && t->vtotal > 0)
        t->refresh = gi_refresh_mhz((unsigned long long)t->pc, (unsigned long)t->htotal, (unsigned long)t->vtotal,
                                    (unsigned long)t->flags);
}

static gj *timing_values(const struct timing *t)
{
    gj *v = gj_obj();
    char buf[48];
    gj_set_int(v, "pixel_clock_hz", t->pc);
    gj_set_int(v, "htotal", t->htotal);
    gj_set_int(v, "vtotal", t->vtotal);
    gj_set_int(v, "hdisp", t->hdisp);
    gj_set_int(v, "vdisp", t->vdisp);
    gj_set_int(v, "flags", t->flags);
    if (t->refresh)
    {
        gi_format_mhz(buf, sizeof(buf), t->refresh);
        gj_set_str(v, "refresh_from_these_values", buf);
    }
    return v;
}

/* A measured rate and a rate from figures agree within the measurement's
   own error plus 2% for rounding in the driver's figures */
static int rates_agree(long long figures, long long measured, const gj *meas)
{
    long long interval = 0, un = 0, diff = figures > measured ? figures - measured : measured - figures;
    geti(meas, "interval_ms", &interval);
    if (!geti(meas, "uncertainty_mhz", &un) || un <= 0)
        un = interval > 0 ? gi_measure_tolerance_mhz(measured, interval, 0) : 2000;
    return diff <= un + figures / 50;
}

/* A refresh rate outside the plausible range: is a factor of 1000 the
   reason? Returns 1 when reported, with the rate the corrected clock
   gives in *corrected (0 when no factor explains it). */
static int unit_check(gj *w, const char *subject, const char *what, const struct timing *t, long long pixel_speed,
                      int have_ps, long long measured, const gj *meas, int name_hz, long long *corrected)
{
    char got[48], fixed[48], ms[48];
    gj *v;
    *corrected = 0;
    if (!t->refresh || plausible(t->refresh))
        return 0;
    v = timing_values(t);
    gi_format_mhz(got, sizeof(got), t->refresh);
    if (have_ps)
        gj_set_int(v, "displayinfo_pixel_speed_ns", pixel_speed);
    if (measured > 0)
    {
        gi_format_mhz(ms, sizeof(ms), measured);
        gj_set_str(v, "measured_refresh", ms);
    }
    if (name_hz > 0)
        gj_set_int(v, "mode_name_refresh_hz", name_hz);
    if (plausible(scaled_refresh(t->pc, t->htotal, t->vtotal, t->flags, 1)))
    {
        *corrected = scaled_refresh(t->pc, t->htotal, t->vtotal, t->flags, 1);
        gi_format_mhz(fixed, sizeof(fixed), *corrected);
        gj_set_str(v, "refresh_if_clock_were_in_hz", fixed);
        {
            char extra[300] = "";
            size_t n = 0;
            /* Supporting evidence, each named for what it is. The mode
               name is the driver's own rounded figure, not a measurement;
               PixelSpeed comes from the same clock and proves nothing. */
            if (measured > 0 && rates_agree(*corrected, measured, meas))
                n += (size_t)snprintf(extra + n, sizeof(extra) - n, " The display counted %s, which agrees.", ms);
            if (name_hz > 0 && n < sizeof(extra))
                n += (size_t)snprintf(extra + n, sizeof(extra) - n, " The driver's mode name says %d Hz.", name_hz);
            if (have_ps && n < sizeof(extra))
                snprintf(extra + n, sizeof(extra) - n, " DisplayInfo.PixelSpeed is %lld ns, so programs "
                         "that use it see the wrong clock too.", pixel_speed);
            gi_warning(w, "PIXEL_CLOCK_UNIT_KHZ", "error", subject, v,
                       "%s: pixel clock %lld Hz with totals %lldx%lld gives %s. Read as kHz it gives %s, so the "
                       "driver probably reports the clock in kHz where Hz is expected.%s The reported values are "
                       "kept.", what, t->pc, t->htotal, t->vtotal, got, fixed, extra);
        }
        return 1;
    }
    {
        if (plausible(scaled_refresh(t->pc, t->htotal, t->vtotal, t->flags, 0)))
        {
            *corrected = scaled_refresh(t->pc, t->htotal, t->vtotal, t->flags, 0);
            gi_format_mhz(fixed, sizeof(fixed), *corrected);
            gj_set_str(v, "refresh_if_clock_were_divided_by_1000", fixed);
            gi_warning(w, "PIXEL_CLOCK_UNIT_SUSPECT", "error", subject, v,
                       "%s: the pixel clock %lld with %lldx%lld totals gives %s. A clock 1000 times smaller would "
                       "give %s. The driver may report the clock in the wrong unit. The values are kept as reported.",
                       what, t->pc, t->htotal, t->vtotal, got, fixed);
            return 1;
        }
    }
    gi_warning(w, "REFRESH_IMPLAUSIBLE", "warning", subject, v,
               "%s: the pixel clock and totals give %s, outside 20 to 500 Hz. The values are kept as reported.",
               what, got);
    return 1;
}

static void check_sync_shape(gj *w, const char *subject, const char *what, const struct timing *t)
{
    if (!t->have_totals)
        return;
    if ((t->htotal && t->hdisp > t->htotal) || (t->vtotal && t->vdisp > t->vtotal))
    {
        gi_warning(w, "TIMING_TOTAL_BELOW_ACTIVE", "warning", subject, timing_values(t),
                   "%s: a total (%lld x %lld) is smaller than the visible area (%lld x %lld).", what, t->htotal,
                   t->vtotal, t->hdisp, t->vdisp);
        return;
    }
    if (t->hss && t->hse && t->htotal &&
        !(t->hdisp <= t->hss && t->hss <= t->hse && t->hse <= t->htotal))
        gi_warning(w, "TIMING_SYNC_ORDER", "warning", subject, timing_values(t),
                   "%s: horizontal sync %lld-%lld does not lie between the visible width %lld and the total %lld.",
                   what, t->hss, t->hse, t->hdisp, t->htotal);
    else if (t->vss && t->vse && t->vtotal &&
             !(t->vdisp <= t->vss && t->vss <= t->vse && t->vse <= t->vtotal))
        gi_warning(w, "TIMING_SYNC_ORDER", "warning", subject, timing_values(t),
                   "%s: vertical sync %lld-%lld does not lie between the visible height %lld and the total %lld.",
                   what, t->vss, t->vse, t->vdisp, t->vtotal);
}

static void check_screen_timing(const gj *s, gj *w)
{
    const char *name = nz(gj_get_s(s, "public_name"), nz(gj_get_s(s, "title"), "screen"));
    const gj *tm = gj_get(s, "timing"), *sync = gj_get(tm, "sync"), *meas = gj_get(tm, "measured");
    struct timing t;
    long long ps = 0, measured = 0, sw = 0, sh = 0, corrected = 0;
    int have_ps, reported, name_hz;
    char what[120];

    if (!sync || (gj_get_s(sync, "status") && strcmp(gj_get_s(sync, "status"), "ok")))
        return;
    snprintf(what, sizeof(what), "Screen %s", name);
    read_timing(sync, &t);
    have_ps = geti(tm, "pixel_speed_ns", &ps);
    /* A count from a display that may show another screen says nothing
       about this screen's mode */
    if (meas && gj_get_s(meas, "status") && !strcmp(gj_get_s(meas, "status"), "ok") &&
        !gj_is_true(gj_get(meas, "screen_shown_unknown")))
        geti(meas, "refresh_mhz", &measured);
    name_hz = gi_name_refresh_hz(gj_get_s(sync, "description"));

    if (!t.have_pc || !t.pc || !t.have_totals || !t.htotal || !t.vtotal)
    {
        gj *v = timing_values(&t);
        gi_warning(w, "TIMING_INCOMPLETE", "info", name, v,
                   "%s: the driver gives no %s, so the refresh rate cannot be computed from the mode.", what,
                   (!t.have_pc || !t.pc) ? "pixel clock" : "totals");
    }
    else if (t.htotal == t.hdisp && t.vtotal == t.vdisp)
    {
        char a[48];
        gj *v = timing_values(&t);
        gi_format_mhz(a, sizeof(a), t.refresh);
        gi_warning(w, "TIMING_NOMINAL", "info", name, v,
                   "%s: the mode has no blanking (the totals equal the visible size), so its figures are nominal, "
                   "as with VESA and virtual displays. The %s computed from them is the driver's nominal rate.",
                   what, a);
        unit_check(w, name, what, &t, ps, have_ps, measured, meas, name_hz, &corrected);
    }
    else
    {
        check_sync_shape(w, name, what, &t);
        reported = unit_check(w, name, what, &t, ps, have_ps, measured, meas, name_hz, &corrected);
        /* The measured rate is independent of the driver's mode figures.
           After a unit error it is compared with the corrected rate: the
           unit may explain the scale but not all of the difference. */
        if (measured > 0 && (!reported || corrected > 0))
        {
            long long figures = reported ? corrected : t.refresh, interval = 0;
            geti(meas, "interval_ms", &interval);
            if (!rates_agree(figures, measured, meas))
            {
                char a[48], b[48];
                gj *v = timing_values(&t);
                gi_format_mhz(a, sizeof(a), figures);
                gi_format_mhz(b, sizeof(b), measured);
                gj_set_str(v, "measured_refresh", b);
                gj_set_int(v, "measured_interval_ms", interval);
                if (reported)
                {
                    gj_set_str(v, "refresh_with_corrected_clock", a);
                    gi_warning(w, "REFRESH_MISMATCH", "warning", name, v,
                               "%s: even with the clock unit corrected the mode gives %s, but the display counted "
                               "%s. The unit explains the scale, not this difference.", what, a, b);
                }
                else
                    gi_warning(w, "REFRESH_MISMATCH", "warning", name, v,
                               "%s: the mode figures give %s, the display counted %s. One of the two is wrong, or "
                               "the mode changed during the measurement.", what, a, b);
            }
        }
        /* The driver's mode name, when it carries a rate, is its own
           rounded figure for the same mode */
        if (!reported && name_hz > 0 && t.refresh > 0)
        {
            long long nm = (long long)name_hz * 1000, diff = t.refresh > nm ? t.refresh - nm : nm - t.refresh;
            if (diff > 1000)
            {
                char a[48];
                gj *v = timing_values(&t);
                gi_format_mhz(a, sizeof(a), t.refresh);
                gj_set_int(v, "mode_name_refresh_hz", name_hz);
                gj_set_str(v, "mode_name", gj_get_s(sync, "description"));
                gi_warning(w, "MODE_NAME_REFRESH_DIFFERS", "info", name, v,
                           "%s: the mode figures give %s, the driver's mode name %s says %d Hz.", what, a,
                           gj_get_s(sync, "description"), name_hz);
            }
        }
    }

    /* DisplayInfo.PixelSpeed is 1000000000 / PixelClock in graphics.library:
       the same source, so this checks the arithmetic and shows what old
       programs see */
    if (have_ps && t.have_pc)
    {
        long long expect = t.pc > 0 ? 1000000000LL / t.pc : 0;
        if (ps != expect)
        {
            gj *v = gj_obj();
            gj_set_int(v, "pixel_clock_hz", t.pc);
            gj_set_int(v, "displayinfo_pixel_speed_ns", ps);
            gj_set_int(v, "expected_pixel_speed_ns", expect);
            gi_warning(w, "PIXEL_SPEED_MISMATCH", "warning", name, v,
                       "%s: DisplayInfo.PixelSpeed is %lld ns, 1000000000 / %lld Hz gives %lld ns. graphics.library "
                       "computes one from the other, so they should agree.", what, ps, t.pc, expect);
        }
        else if (t.pc > 1000000000LL && ps == 0)
        {
            gj *v = gj_obj();
            gj_set_int(v, "pixel_clock_hz", t.pc);
            gj_set_int(v, "displayinfo_pixel_speed_ns", ps);
            gi_warning(w, "PIXEL_SPEED_ZERO", "info", name, v,
                       "%s: the pixel clock is above 1 GHz, so DisplayInfo.PixelSpeed (whole nanoseconds) is 0. "
                       "Old programs that divide by it can fail in this mode.", what);
        }
    }

    /* The mode's visible size against the screen */
    if (geti(s, "width", &sw) && geti(s, "height", &sh) && t.hdisp && t.vdisp && (sw != t.hdisp || sh != t.vdisp))
    {
        gj *v = gj_obj();
        gj_set_int(v, "screen_width", sw);
        gj_set_int(v, "screen_height", sh);
        gj_set_int(v, "mode_hdisp", t.hdisp);
        gj_set_int(v, "mode_vdisp", t.vdisp);
        gi_warning(w, "SCREEN_SIZE_NOT_MODE_SIZE", "info", name, v,
                   "%s: the screen is %lldx%lld, its display mode %lldx%lld. This is normal for a scrolling "
                   "or centred screen.", what, sw, sh, t.hdisp, t.vdisp);
    }
}

/* All modes of one display or driver: one finding for the whole list */
static void check_mode_list(const gj *modes, const char *subject, const char *owner, gj *w)
{
    const gj *list = gj_get(modes, "list"), *m;
    int n = 0, small = 0, big = 0, other = 0;
    long long ex_refresh = 0;
    struct timing ex;
    memset(&ex, 0, sizeof(ex));
    for (m = list ? list->first : NULL; m; m = m->next)
    {
        struct timing t;
        read_timing(m, &t);
        if (!t.refresh)
            continue;
        n++;
        if (plausible(t.refresh))
            continue;
        if (plausible(scaled_refresh(t.pc, t.htotal, t.vtotal, t.flags, 1)))
            small++;
        else if (plausible(scaled_refresh(t.pc, t.htotal, t.vtotal, t.flags, 0)))
            big++;
        else
            other++;
        if (!ex_refresh)
        {
            ex = t;
            ex_refresh = t.refresh;
        }
    }
    if (small || big || other)
    {
        char a[48];
        gj *v = timing_values(&ex);
        gj_set_int(v, "modes_with_timing", n);
        gj_set_int(v, "modes_1000_times_too_slow", small);
        gj_set_int(v, "modes_1000_times_too_fast", big);
        gj_set_int(v, "modes_implausible_otherwise", other);
        gi_format_mhz(a, sizeof(a), ex_refresh);
        if (small && small >= n / 2)
            gi_warning(w, "MODES_PIXEL_CLOCK_UNIT_KHZ", "error", subject, v,
                       "%s: %d of %d display modes give a refresh rate 1000 times too low (for example %lldx%lld: "
                       "%s). The driver probably reports pixel clocks in kHz instead of Hz.", owner, small, n,
                       ex.hdisp, ex.vdisp, a);
        else
            gi_warning(w, "MODES_REFRESH_IMPLAUSIBLE", "warning", subject, v,
                       "%s: %d of %d display modes give a refresh rate outside 20 to 500 Hz (for example "
                       "%lldx%lld: %s).", owner, small + big + other, n, ex.hdisp, ex.vdisp, a);
    }
}

/*** Screen bitmap geometry *************************************************/

static int format_bytes(const char *f)
{
    static const struct { const char *name; int bpp; } fm[] =
    {
        { "LUT8", 1 }, { "RGB15", 2 }, { "BGR15", 2 }, { "RGB15PC", 2 }, { "BGR15PC", 2 }, { "RGB16", 2 },
        { "BGR16", 2 }, { "RGB16PC", 2 }, { "BGR16PC", 2 }, { "RGB24", 3 }, { "BGR24", 3 }, { "ARGB32", 4 },
        { "BGRA32", 4 }, { "RGBA32", 4 }
    };
    size_t i;
    for (i = 0; f && i < sizeof(fm) / sizeof(fm[0]); i++)
        if (!strcmp(f, fm[i].name))
            return fm[i].bpp;
    return 0;
}

static void check_screen_geometry(const gj *s, gj *w)
{
    const char *name = nz(gj_get_s(s, "public_name"), nz(gj_get_s(s, "title"), "screen"));
    long long width = 0, height = 0, bpp = 0, row = 0, bw = 0, bh = 0, depth = 0;
    int fb = format_bytes(gj_get_s(s, "pixel_format"));
    if (!geti(s, "bytes_per_pixel", &bpp) || !geti(s, "bytes_per_row", &row))
        return;
    geti(s, "width", &width);
    geti(s, "height", &height);
    geti(s, "depth", &depth);
    if (!geti(s, "bitmap_width", &bw))
        bw = width;
    geti(s, "bitmap_height", &bh);
    if (fb && bpp != fb)
    {
        gj *v = gj_obj();
        gj_set_str(v, "pixel_format", gj_get_s(s, "pixel_format"));
        gj_set_int(v, "bytes_per_pixel", bpp);
        gi_warning(w, "SCREEN_FORMAT_BPP_MISMATCH", "warning", name, v,
                   "Screen %s: pixel format %s has %d bytes per pixel, the bitmap reports %lld.", name,
                   gj_get_s(s, "pixel_format"), fb, bpp);
    }
    if (bpp > 0 && bw > 0 && row > 0 && row < bw * bpp)
    {
        gj *v = gj_obj();
        gj_set_int(v, "bytes_per_row", row);
        gj_set_int(v, "bitmap_width", bw);
        gj_set_int(v, "bytes_per_pixel", bpp);
        gi_warning(w, "SCREEN_ROW_TOO_SHORT", "error", name, v,
                   "Screen %s: a row is %lld bytes, but %lld pixels of %lld bytes need %lld.", name, row, bw, bpp,
                   bw * bpp);
    }
    if (bw > 0 && bh > 0 && width > 0 && height > 0 && (bw < width || bh < height))
    {
        gj *v = gj_obj();
        gj_set_int(v, "screen_width", width);
        gj_set_int(v, "screen_height", height);
        gj_set_int(v, "bitmap_width", bw);
        gj_set_int(v, "bitmap_height", bh);
        gi_warning(w, "SCREEN_BITMAP_SMALLER", "warning", name, v,
                   "Screen %s is %lldx%lld, its bitmap only %lldx%lld.", name, width, height, bw, bh);
    }
    if (bpp > 0 && depth > bpp * 8)
    {
        gj *v = gj_obj();
        gj_set_int(v, "depth", depth);
        gj_set_int(v, "bytes_per_pixel", bpp);
        gi_warning(w, "SCREEN_DEPTH_ABOVE_FORMAT", "warning", name, v,
                   "Screen %s has depth %lld, more than %lld bytes per pixel can hold.", name, depth, bpp);
    }
}

/*** Telemetry units ********************************************************/

static int is_power_unit(long long code) { return code == 8 || code == 12; }

/* Returns 1 when a specific finding replaced the generic one */
static int check_entry_units(const gj *sensor, const gj *e, gj *w)
{
    long long value = 0, max = 0, code = 0;
    const char *sname = nz(gj_get_s(sensor, "hardware_name"), nz(gj_get_s(sensor, "name"), "sensor"));
    const char *id = nz(gj_get_s(e, "id"), "entry");
    const char *kind = gj_get_s(e, "kind");
    char vtxt[48], mtxt[48];
    gj *v;
    if (!kind || strcmp(kind, "reading") || !geti(e, "value", &value))
        return 0;
    geti(e, "max", &max);
    geti(e, "unit_code", &code);
    gi_format_unit_value(vtxt, sizeof(vtxt), value, code);
    gi_format_unit_value(mtxt, sizeof(mtxt), max, code);

    if (is_power_unit(code) && max > 0 && value > max)
    {
        v = gj_obj();
        gj_set_int(v, "value", value);
        gj_set_int(v, "max", max);
        gj_set_str(v, "unit", gi_unit_name(code));
        if (value >= max * 20 && value <= max * 1500)
        {
            char fixed[48];
            gi_format_unit_value(fixed, sizeof(fixed), max * 1000, code);
            gj_set_str(v, "limit_if_1000_times_larger", fixed);
            gi_warning(w, "POWER_LIMIT_UNIT_SUSPECT", "error", gj_get_s(sensor, "id"), v,
                       "%s: %s reads %s against a limit of %s. The limit is probably given 1000 times too small "
                       "(%s would fit). The values are kept as reported.", sname, id, vtxt, mtxt, fixed);
            return 1;
        }
        if (value <= max + max / 4)
        {
            gi_warning(w, "POWER_ABOVE_LIMIT", "info", gj_get_s(sensor, "id"), v,
                       "%s: %s reads %s, above its limit of %s. A short peak above the limit is normal.", sname,
                       id, vtxt, mtxt);
            return 1;
        }
        return 0;
    }
    if (is_power_unit(code) && max > 0 && ((code == 12 && max < 1000) || (code == 8 && max < 1)))
    {
        v = gj_obj();
        gj_set_int(v, "max", max);
        gj_set_str(v, "unit", gi_unit_name(code));
        gi_warning(w, "POWER_LIMIT_IMPLAUSIBLE", "warning", gj_get_s(sensor, "id"), v,
                   "%s: %s has a limit of %s, below 1 W. A graphics card limit is usually tens of watts or more; "
                   "the unit may be wrong.", sname, id, mtxt);
        return 0;
    }
    if (code == 9 && value > 0 && value < 1000)
    {
        v = gj_obj();
        gj_set_int(v, "value", value);
        gj_set_str(v, "unit", gi_unit_name(code));
        gi_warning(w, "TEMPERATURE_UNIT_SUSPECT", "warning", gj_get_s(sensor, "id"), v,
                   "%s: %s reads %s. A working chip below 1 C is unlikely; the provider may give whole degrees "
                   "where thousandths are expected.", sname, id, vtxt);
        return 0;
    }
    return 0;
}

/*** PCI Express and interrupts *********************************************/

static void link_text(char *buf, size_t len, const gj *o, const char *sp, const char *wd)
{
    long long s = 0, wv = 0;
    geti(o, sp, &s);
    geti(o, wd, &wv);
    gi_pcie_link_text(buf, len, (int)s, (int)wv);
}

static void check_pcie(const gj *d, gj *w)
{
    const char *addr = nz(gj_get_s(d, "address"), "?");
    const gj *p = gj_get(d, "pcie"), *up;
    long long ms = 0, mw = 0, cs = 0, cw = 0;
    char maxt[48], curt[48];
    gj *v;
    if (!p || !gj_get_s(p, "status") || strcmp(gj_get_s(p, "status"), "ok"))
        return;
    if (!geti(p, "max_speed", &ms) || !geti(p, "max_width", &mw) || !geti(p, "current_speed", &cs) ||
        !geti(p, "current_width", &cw))
        return;
    link_text(maxt, sizeof(maxt), p, "max_speed", "max_width");
    link_text(curt, sizeof(curt), p, "current_speed", "current_width");
    v = gj_obj();
    gj_set_str(v, "link_capabilities", gj_get_s(p, "link_capabilities"));
    gj_set_str(v, "link_status", gj_get_s(p, "link_status"));
    gj_set_str(v, "maximum", maxt);
    gj_set_str(v, "current", curt);

    if (cw == 0)
    {
        gi_warning(w, "PCIE_LINK_DOWN", "warning", addr, v,
                   "%s: the PCI Express link reports width 0, so it is down or not trained.", addr);
        return;
    }
    if (!gi_pcie_generation((int)cs) || !gi_pcie_width_valid((int)cw) || !gi_pcie_generation((int)ms) ||
        !gi_pcie_width_valid((int)mw))
    {
        gi_warning(w, "PCIE_LINK_UNKNOWN_CODE", "warning", addr, v,
                   "%s: the link registers hold codes the PCI Express specification does not define "
                   "(maximum %s, current %s).", addr, maxt, curt);
        return;
    }
    if (cs > ms || cw > mw)
    {
        gi_warning(w, "PCIE_LINK_ABOVE_CAPABILITY", "warning", addr, v,
                   "%s: the link runs at %s, more than the device reports it can (%s).", addr, curt, maxt);
        return;
    }
    if (cs < ms || cw < mw)
    {
        const char *why = "";
        char upt[48] = "";
        up = gj_get(p, "upstream");
        if (up && geti(up, "max_speed", &ms) && geti(up, "max_width", &mw))
        {
            long long ums = ms, umw = mw;
            link_text(upt, sizeof(upt), up, "max_speed", "max_width");
            gj_set_str(v, "upstream_port_maximum", upt);
            geti(p, "max_speed", &ms);
            geti(p, "max_width", &mw);
            if (ums < ms || umw < mw)
                why = " The port it is connected to supports only ";
        }
        if (*why)
            gi_warning(w, "PCIE_LINK_LIMITED_BY_PORT", "info", addr, v,
                       "%s: link %s, the card supports %s.%s%s, so the slot or the platform sets the limit.",
                       addr, curt, maxt, why, upt);
        else if (cw < mw)
            gi_warning(w, "PCIE_LINK_NARROWER", "info", addr, v,
                       "%s: link %s, the card supports %s. A narrower link often comes from the slot, a riser or "
                       "the board's lane sharing.", addr, curt, maxt);
        else
            gi_warning(w, "PCIE_LINK_SLOWER", "info", addr, v,
                       "%s: link %s, the card supports %s. Graphics cards lower the link speed when idle, so this "
                       "is normal without load.", addr, curt, maxt);
        return;
    }
    gj_free(v);
}

static void check_interrupts(const gj *d, gj *w)
{
    const char *addr = nz(gj_get_s(d, "address"), "?");
    if (gj_is_true(gj_path(d, "msi.enabled")) && gj_is_true(gj_path(d, "msix.enabled")))
    {
        gj *v = gj_obj();
        gj_set_bool(v, "msi_enabled", 1);
        gj_set_bool(v, "msix_enabled", 1);
        gi_warning(w, "MSI_AND_MSIX_ENABLED", "warning", addr, v,
                   "%s: both MSI and MSI-X are enabled. A device should use only one of them.", addr);
    }
}

/* A structure whose registers contradict the specification: the raw
   values stay in the report, nothing is decoded from them */
static void invalid_one(const char *addr, const char *what, const gj *o, gj *w)
{
    gj *v;
    if (!o || !gj_get_s(o, "status") || strcmp(gj_get_s(o, "status"), "invalid"))
        return;
    v = gj_obj();
    gj_set_str(v, "structure", what);
    if (gj_get_s(o, "control"))
        gj_set_str(v, "control", gj_get_s(o, "control"));
    gi_warning(w, "PCI_CONFIG_INVALID", "warning", addr, v, "%s: %s: %s. GPUInfo shows no values decoded from it.",
               addr, what, nz(gj_get_s(o, "reason"), "the registers contradict the specification"));
}

static void check_config_valid(const gj *d, gj *w)
{
    const char *addr = nz(gj_get_s(d, "address"), "?");
    const gj *b;
    invalid_one(addr, "PCI Express capability", gj_get(d, "pcie"), w);
    invalid_one(addr, "upstream port's PCI Express capability", gj_path(d, "pcie.upstream"), w);
    invalid_one(addr, "MSI capability", gj_get(d, "msi"), w);
    invalid_one(addr, "MSI-X capability", gj_get(d, "msix"), w);
    invalid_one(addr, "interrupt pin", gj_get(d, "intx"), w);
    invalid_one(addr, "Resizable BAR capability", gj_get(d, "resizable_bar"), w);
    for (b = gj_path(d, "resizable_bar.bars") ? gj_path(d, "resizable_bar.bars")->first : NULL; b; b = b->next)
        invalid_one(addr, "Resizable BAR entry", b, w);
}

static void check_rebar(const gj *d, gj *w)
{
    const char *addr = nz(gj_get_s(d, "address"), "?");
    const gj *rb = gj_get(d, "resizable_bar"), *b, *bars = gj_get(d, "bars"), *x;
    for (b = gj_get(rb, "bars") ? gj_get(rb, "bars")->first : NULL; b; b = b->next)
    {
        long long idx = 0, cur = 0, size = 0;
        const gj *sup = gj_get(b, "supported_sizes"), *s;
        int ok = 0;
        if (!geti(b, "index", &idx) || !geti(b, "current_size", &cur))
            continue;
        for (s = sup ? sup->first : NULL; s; s = s->next)
            if (s->type == GJ_INT && s->i == cur)
                ok = 1;
        if (sup && sup->count && !ok)
        {
            gj *v = gj_obj();
            gj_set_int(v, "bar", idx);
            gj_set_int(v, "current_size", cur);
            gi_warning(w, "REBAR_SIZE_NOT_SUPPORTED", "warning", addr, v,
                       "%s: BAR %lld is set to a size its Resizable BAR capability does not list.", addr, idx);
        }
        for (x = bars ? bars->first : NULL; x; x = x->next)
        {
            long long xi = -1;
            geti(x, "index", &xi);
            if (xi == idx && geti(x, "size", &size) && size != cur)
            {
                gj *v = gj_obj();
                gj_set_int(v, "bar", idx);
                gj_set_int(v, "pci_hidd_size", size);
                gj_set_int(v, "rebar_current_size", cur);
                gi_warning(w, "REBAR_SIZE_DIFFERS", "info", addr, v,
                           "%s: BAR %lld is %lld bytes for pci.hidd and %lld bytes in the Resizable BAR "
                           "control. The size may have changed after the system read it.", addr, idx, size, cur);
            }
        }
    }
}

/*** Video memory ***********************************************************/

static long long mem_value(const gj *mem, const char *key, int *have)
{
    long long v = 0;
    const gj *m = gj_get(mem, key);
    const char *st = gj_get_s(m, "status");
    *have = (!st || !strcmp(st, "ok")) && gj_get_i(m, "value", &v);
    return v;
}

static void check_memory(const gj *drv, gj *w)
{
    const gj *mem = gj_get(drv, "memory");
    const char *id = gj_get_s(drv, "id"), *name = nz(gj_get_s(drv, "name"), "driver");
    int ht, hf, hat, haf;
    long long total = mem_value(mem, "total", &ht), freev = mem_value(mem, "free", &hf);
    long long at = mem_value(mem, "addressable_total", &hat), af = mem_value(mem, "addressable_free", &haf);
    (void)freev;
    (void)hf;
    if (ht && hat && at > total && total > 0)
    {
        char a[32], b[32];
        gj *v = gj_obj();
        gj_set_int(v, "total", total);
        gj_set_int(v, "addressable_total", at);
        gi_format_bytes(a, sizeof(a), at);
        gi_format_bytes(b, sizeof(b), total);
        if (!strncmp(name, "nvgfx", 5))
            gi_warning(w, "GFX_MEMORY_ADDRESSABLE_ABOVE_TOTAL", "info", id, v,
                       "%s reports %s of addressable memory and %s of video memory. nvgfx gives the size of the "
                       "GPU's system memory window as addressable memory, so it is not video memory.", name, a, b);
        else
            gi_warning(w, "GFX_MEMORY_ADDRESSABLE_ABOVE_TOTAL", "info", id, v,
                       "%s reports %s of addressable memory and %s of video memory. Drivers fill the addressable "
                       "value differently, so it need not be video memory.", name, a, b);
    }
    if (hat && haf && af > at)
    {
        gj *v = gj_obj();
        gj_set_int(v, "addressable_total", at);
        gj_set_int(v, "addressable_free", af);
        gi_warning(w, "GFX_MEMORY_INCONSISTENT", "warning", id, v,
                   "%s reports more free addressable video memory (%lld) than in total (%lld).", name, af, at);
    }
}

/*** Adapters ***************************************************************/

static void check_identical(const gj *list, gj *w)
{
    const gj *a, *b;
    for (a = list ? list->first : NULL; a; a = a->next)
        for (b = a->next; b; b = b->next)
        {
            const char *k[] = { "vendor_id", "product_id", "subsystem_vendor_id", "subsystem_id", NULL };
            int i, same = 1;
            for (i = 0; k[i]; i++)
                if (!gj_get_s(a, k[i]) || !gj_get_s(b, k[i]) || strcmp(gj_get_s(a, k[i]), gj_get_s(b, k[i])))
                    same = 0;
            if (same)
            {
                gj *v = gj_obj();
                gj_set_str(v, "first", gj_get_s(a, "address"));
                gj_set_str(v, "second", gj_get_s(b, "address"));
                gi_warning(w, "IDENTICAL_ADAPTERS", "info", gj_get_s(b, "address"), v,
                           "%s and %s are the same model. They are told apart by PCI address only; drivers and "
                           "sensors are matched to each through declared relations.", nz(gj_get_s(a, "address"), "?"),
                           nz(gj_get_s(b, "address"), "?"));
                return;
            }
        }
}

/* The driver's memory size against the reference database */
static void check_reference(const gj *r, const gj *d, gj *w)
{
    const char *ref = gj_get_s(gj_path(d, "reference.fields"), "memory_size_mib");
    const gj *drivers = gj_get(r, "drivers"), *x;
    long long refmib;
    if (!ref)
        return;
    refmib = atoll(ref);
    for (x = drivers ? drivers->first : NULL; x; x = x->next)
    {
        const gj *pl = gj_get(x, "pci"), *p;
        for (p = pl ? pl->first : NULL; p; p = p->next)
        {
            int have;
            long long total;
            if (!p->s || !gj_get_s(d, "address") || strcmp(p->s, gj_get_s(d, "address")))
                continue;
            total = mem_value(gj_get(x, "memory"), "total", &have);
            /* drivers report usable memory, a little below the chips' size */
            if (have && refmib > 0 && total > 0 &&
                (total / (1024 * 1024) > refmib + refmib / 20 || total / (1024 * 1024) < refmib - refmib / 20))
            {
                gj *v = gj_obj();
                gj_set_int(v, "driver_total_bytes", total);
                gj_set_int(v, "reference_mib", refmib);
                gi_warning(w, "MEMORY_DIFFERS_FROM_REFERENCE", "info", gj_get_s(d, "address"), v,
                           "%s: the driver reports %lld MiB of video memory, the reference data for this model "
                           "%lld MiB. Boards of one model can differ; the driver's value is the measured one.",
                           gj_get_s(d, "address"), total / (1024 * 1024), refmib);
            }
        }
    }
}

void gi_check_consistency(const gj *r, gj *w)
{
    const gj *list = gj_path(r, "pci.display_controllers"), *d, *s, *x, *disp;

    for (d = list ? list->first : NULL; d; d = d->next)
    {
        check_config_valid(d, w);
        check_pcie(d, w);
        check_interrupts(d, w);
        check_rebar(d, w);
        check_reference(r, d, w);
    }
    check_identical(list, w);

    for (x = gj_get(r, "drivers") ? gj_get(r, "drivers")->first : NULL; x; x = x->next)
    {
        char owner[120];
        snprintf(owner, sizeof(owner), "%s", nz(gj_get_s(x, "name"), "driver"));
        check_memory(x, w);
        if (gj_get(x, "modes"))
            check_mode_list(gj_get(x, "modes"), gj_get_s(x, "id"), owner, w);
        for (disp = gj_get(x, "displays") ? gj_get(x, "displays")->first : NULL; disp; disp = disp->next)
            if (gj_get(disp, "modes"))
            {
                snprintf(owner, sizeof(owner), "%s, display %s", nz(gj_get_s(x, "name"), "driver"),
                         nz(gj_get_s(disp, "name"), "?"));
                check_mode_list(gj_get(disp, "modes"), gj_get_s(x, "id"), owner, w);
            }
    }

    for (s = gj_get(r, "screens") ? gj_get(r, "screens")->first : NULL; s; s = s->next)
    {
        check_screen_timing(s, w);
        check_screen_geometry(s, w);
    }
}

/* Used by analysis.c for the sensor entries */
int gi_check_entry_units(const gj *sensor, const gj *entry, gj *warnings)
{
    return check_entry_units(sensor, entry, warnings);
}

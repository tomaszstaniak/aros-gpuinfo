/*
 * GPUInfo: the screens that are open, and which graphics driver shows each.
 *
 * Only public information: size, depth, mode, pixel layout, row length and
 * the monitor's timing figures. Screen contents are never read.
 */
#include "platform.h"
#include "collect.h"
#include "gpuinfo.h"

#include <intuition/monitorclass.h>
#include <devices/timer.h>
#include <proto/exec.h>

#include <stdio.h>
#include <string.h>

extern struct IntuitionBase *IntuitionBase;
extern struct Library *CyberGfxBase;

int gi_gfx_bases(void);

static const char *pixfmt_name(IPTR f)
{
    static const char *const names[] =
    {
        "LUT8", "RGB15", "BGR15", "RGB15PC", "BGR15PC", "RGB16", "BGR16", "RGB16PC",
        "BGR16PC", "RGB24", "BGR24", "ARGB32", "BGRA32", "RGBA32"
    };
    return f < sizeof(names) / sizeof(names[0]) ? names[f] : "other";
}

#if GI_HAVE_DISPLAY_CLASS
/* Displays already measured in this collection: a display shows one
   screen, the frontmost of those on it, so only that one is measured */
static OOP_Object *measured_disp[16];
static int nmeasured;
static int private_in_front;    /* a private screen, not inspected, lies in front */

/* A 1 ms sleep between looks at the frame counter, so finding a frame's
   edge costs no processor time */
struct pause
{
    struct MsgPort *port;
    struct timerequest *req;
};

static int pause_open(struct pause *p)
{
    memset(p, 0, sizeof(*p));
    if (!(p->port = CreateMsgPort()))
        return 0;
    if (!(p->req = (struct timerequest *)CreateIORequest(p->port, sizeof(struct timerequest))) ||
        OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest *)p->req, 0))
    {
        if (p->req)
            DeleteIORequest((struct IORequest *)p->req);
        DeleteMsgPort(p->port);
        memset(p, 0, sizeof(*p));
        return 0;
    }
    return 1;
}

static void pause_close(struct pause *p)
{
    if (!p->req)
        return;
    CloseDevice((struct IORequest *)p->req);
    DeleteIORequest((struct IORequest *)p->req);
    DeleteMsgPort(p->port);
}

static void pause_1ms(struct pause *p)
{
    p->req->tr_node.io_Command = TR_ADDREQUEST;
    p->req->tr_time.tv_secs = 0;
    p->req->tr_time.tv_micro = 1000;
    DoIO((struct IORequest *)p->req);
}

/* Wait until the frame counter moves, at most limit_ms */
static int wait_frame_edge(struct pause *p, OOP_Object *disp, IPTR *count, long *when, long limit_ms)
{
    IPTR start = *count, v = 0;
    long t0 = gi_now_ms(), t;
    do
    {
        OOP_GetAttr(disp, aHidd_Display_VBlankCount, &v);
        t = gi_now_ms();
        if (v != start)
        {
            *count = v;
            *when = t;
            return 1;
        }
        pause_1ms(p);
    } while (t - t0 < limit_ms);
    return 0;
}

/* The refresh rate the display really runs at, from the driver's frame
   counter over about a second, started and ended on a counter change so
   that the error is the clock's, not a whole frame. Independent of the
   mode figures. Drivers that do not count return 0, and nothing is
   measured. */
static void measure_vblank(OOP_Object *disp, gj *timing, const char *driver)
{
    IPTR a = 0, b = 0;
    long t0, t1;
    int aligned = 0;
    long long rate;
    gj *m;
    struct pause p;
    OOP_GetAttr(disp, aHidd_Display_VBlankCount, &a);
    if (!a)
    {
        gj_set(timing, "measured", gi_meas_none("unavailable", (driver && !strncmp(driver, "nvgfx", 5)) ?
                                                "nvgfx counts no frames: counting is off with NOUVEAU_VBLANK=0 "
                                                "or after a wait for a frame failed" :
                                                "the driver does not count frames", NULL));
        return;
    }
    /* frames are at most 50 ms apart above 20 Hz; without a timer the
       interval is not aligned to frames (one frame of error) */
    if (pause_open(&p))
        aligned = wait_frame_edge(&p, disp, &a, &t0, 60);
    if (!aligned)
        t0 = gi_now_ms();
    Delay(50);
    OOP_GetAttr(disp, aHidd_Display_VBlankCount, &b);
    if (aligned)
        aligned = wait_frame_edge(&p, disp, &b, &t1, 60);
    pause_close(&p);
    if (!aligned)
    {
        OOP_GetAttr(disp, aHidd_Display_VBlankCount, &b);
        t1 = gi_now_ms();
    }
    m = gj_set_obj(timing, "measured");
    gj_set_str(m, "source", "display frame counter (VBlankCount) over about 1 s");
    gj_set_int(m, "frames", (long long)(ULONG)(b - a));
    gj_set_int(m, "interval_ms", t1 - t0);
    gj_set_bool(m, "edge_aligned", aligned);
    if (t1 > t0 && b > a)
    {
        rate = (long long)((unsigned long long)(ULONG)(b - a) * 1000000ull / (unsigned long long)(t1 - t0));
        gj_set_str(m, "status", "ok");
        gj_set_int(m, "refresh_mhz", rate);
        gj_set_int(m, "uncertainty_mhz", gi_measure_tolerance_mhz(rate, t1 - t0, aligned));
    }
    else
    {
        gj_set_str(m, "status", "unavailable");
        gj_set_str(m, "reason", "the counter did not advance");
    }
}

static void measure_once(OOP_Object *disp, gj *timing, int front, const char *driver)
{
    int i;
    for (i = 0; i < nmeasured; i++)
        if (measured_disp[i] == disp)
        {
            gj_set(timing, "measured", gi_meas_none("not_shown", "a screen in front of it is shown on this display",
                                                    NULL));
            return;
        }
    if (nmeasured < 16)
        measured_disp[nmeasured++] = disp;
    measure_vblank(disp, timing, driver);
    /* the count belongs to whatever the display shows; a private screen in
       front may be that, so this screen's mode is not compared with it */
    if (!front && private_in_front && gj_get(timing, "measured"))
        gj_set_bool(gj_get(timing, "measured"), "screen_shown_unknown", 1);
}
#endif

struct scr_info
{
    struct Screen *s;
    char title[80];
    char pubname[64];
    int is_default;
};

static void add_screen(struct gi_coll *c, gj *list, struct scr_info *si, int front)
{
    struct Screen *s = si->s;
    struct BitMap *bm = s->RastPort.BitMap;
    ULONG modeid = GetVPModeID(&s->ViewPort);
    gj *e = gj_push(list, gj_obj()), *timing;
    struct NameInfo ni;
    struct MonitorInfo mi;
    struct DimensionInfo di;

    gj_set(e, "public_name", si->pubname[0] ? gj_str(si->pubname) : gj_null());
    gj_set(e, "title", si->title[0] ? gj_str(si->title) : gj_null());
    gj_set_bool(e, "default", si->is_default);
    gj_set_bool(e, "frontmost", front);
    gj_set_int(e, "width", s->Width);
    gj_set_int(e, "height", s->Height);
    gj_set_int(e, "depth", (long long)GetBitMapAttr(bm, BMA_DEPTH));
    gj_set(e, "mode_id", gj_strf("0x%08lx", (unsigned long)modeid));

    if (modeid != (ULONG)INVALID_ID)
    {
        if (GetDisplayInfoData(NULL, (UBYTE *)&ni, sizeof(ni), DTAG_NAME, modeid) > 0)
            gj_set(e, "mode_name", gi_safe_str((const char *)ni.Name, sizeof(ni.Name)));
        if (GetDisplayInfoData(NULL, (UBYTE *)&di, sizeof(di), DTAG_DIMS, modeid) > 0)
        {
            gj_set_int(e, "mode_max_depth", di.MaxDepth);
            gj_set_int(e, "mode_nominal_width", di.Nominal.MaxX - di.Nominal.MinX + 1);
            gj_set_int(e, "mode_nominal_height", di.Nominal.MaxY - di.Nominal.MinY + 1);
        }
        timing = gj_set_obj(e, "timing");
        if (GetDisplayInfoData(NULL, (UBYTE *)&mi, sizeof(mi), DTAG_MNTR, modeid) > 0)
        {
            if (mi.Mspc && mi.Mspc->ms_Node.xln_Name)
                gj_set(e, "monitor", gi_safe_str((const char *)mi.Mspc->ms_Node.xln_Name, 48));
            gj_set_int(timing, "total_rows", mi.TotalRows);
            gj_set_int(timing, "total_colorclocks", mi.TotalColorClocks);
            gj_set_str(timing, "source", "graphics.library DTAG_MNTR and DTAG_DISP; the system computes them from the driver's sync");
        }
        else
            gj_set_str(timing, "status", "unavailable");
        {
            struct DisplayInfo dinfo;
            if (GetDisplayInfoData(NULL, (UBYTE *)&dinfo, sizeof(dinfo), DTAG_DISP, modeid) > 0)
            {
                gj_set_int(timing, "pixel_speed_ns", dinfo.PixelSpeed);
                gj_set(timing, "property_flags", gj_strf("0x%08lx", (unsigned long)dinfo.PropertyFlags));
            }
        }
    }

    if (CyberGfxBase && GetCyberMapAttr(bm, CYBRMATTR_ISCYBERGFX))
    {
        IPTR f = GetCyberMapAttr(bm, CYBRMATTR_PIXFMT);
        gj_set_str(e, "pixel_format", pixfmt_name(f));
        gj_set_int(e, "pixel_format_code", (long long)f);
        gj_set_int(e, "bytes_per_pixel", (long long)GetCyberMapAttr(bm, CYBRMATTR_BPPIX));
        gj_set_int(e, "bytes_per_row", (long long)GetCyberMapAttr(bm, CYBRMATTR_XMOD));
        gj_set_int(e, "bitmap_width", (long long)GetCyberMapAttr(bm, CYBRMATTR_WIDTH));
        gj_set_int(e, "bitmap_height", (long long)GetCyberMapAttr(bm, CYBRMATTR_HEIGHT));
    }
    else
        gj_set_str(e, "pixel_format", "planar or not a CyberGraphX bitmap");

    /* Which driver draws it: the HIDD object behind the bitmap */
    gj_set(e, "driver", gj_null());
    if (gi_gfx_bases() && IS_HIDD_BM(bm) && HIDD_BM_OBJ(bm))
    {
        OOP_Object *gfx = NULL;
#if GI_HAVE_DISPLAY_CLASS
        OOP_Object *disp = NULL;
        OOP_GetAttr(HIDD_BM_OBJ(bm), aHidd_BitMap_Display, (IPTR *)&disp);
        if (disp)
        {
            IPTR dn = 0;
            OOP_Object *dm = NULL;
            OOP_GetAttr(disp, aHidd_Display_GfxHidd, (IPTR *)&gfx);
            OOP_GetAttr(disp, aHidd_Display_Name, &dn);
            if (dn)
                gj_set(e, "display", gi_safe_str((const char *)dn, 64));
            OOP_GetAttr(disp, aHidd_Display_DMEnumerator, (IPTR *)&dm);
            if (modeid != (ULONG)INVALID_ID && gj_get(e, "timing"))
            {
                gi_collect_mode_sync(dm, modeid, gj_get(e, "timing"), "display mode enumerator (GetMode)");
                {
                    IPTR gn = 0;
                    if (gfx)
                        OOP_GetAttr(gfx, aHidd_Name, &gn);
                    measure_once(disp, gj_get(e, "timing"), front, (const char *)gn);
                }
            }
        }
#else
        OOP_GetAttr(HIDD_BM_OBJ(bm), aHidd_BitMap_GfxHidd, (IPTR *)&gfx);
        if (gfx && modeid != (ULONG)INVALID_ID && gj_get(e, "timing"))
        {
            gi_collect_mode_sync(gfx, modeid, gj_get(e, "timing"), "graphics driver (GetMode)");
            gj_set(gj_get(e, "timing"), "measured",
                   gi_meas_none("unavailable", "this system has no frame counter for displays", NULL));
        }
#endif
        if (gfx)
        {
            const struct gi_objref *r = gi_find_ref(c->drivers, c->ndrivers, gfx);
            IPTR nm = 0;
            OOP_GetAttr(gfx, aHidd_Name, &nm);
            gj_put(e, "driver", r ? gj_str(r->id) : gj_null());
            gj_set(e, "driver_name", nm ? gi_safe_str((const char *)nm, 64) : gj_null());
            if (r)
                gj_push(gj_get(r->node, "screens") ? gj_get(r->node, "screens") : gj_set_arr(r->node, "screens"),
                        gj_str(si->pubname[0] ? si->pubname : si->title));
        }
    }
}

void gi_collect_screens(struct gi_coll *c)
{
    gj *list = gj_set_arr(c->report, "screens");
    struct scr_info si[16];
    struct List *pubs;
    struct PubScreenNode *psn;
    struct Screen *s, *front, *def;
    ULONG lock;
    int n = 0, i;

#if GI_HAVE_DISPLAY_CLASS
    nmeasured = 0;
    private_in_front = 0;
#endif
    /* Names first, under the public screen list lock */
    def = LockPubScreen(NULL);
    pubs = LockPubScreenList();
    lock = LockIBase(0);
    front = IntuitionBase->FirstScreen;
    for (s = IntuitionBase->FirstScreen; s && n < 16; s = s->NextScreen)
    {
        memset(&si[n], 0, sizeof(si[n]));
        si[n].s = s;
        gi_copy_str(si[n].title, sizeof(si[n].title), (const char *)s->DefaultTitle);
        si[n].is_default = s == def;
        for (psn = (struct PubScreenNode *)pubs->lh_Head; psn->psn_Node.ln_Succ;
             psn = (struct PubScreenNode *)psn->psn_Node.ln_Succ)
        {
            if (psn->psn_Screen == s)
            {
                gi_copy_str(si[n].pubname, sizeof(si[n].pubname), psn->psn_Node.ln_Name);
                break;
            }
        }
        n++;
    }
    UnlockIBase(lock);
    UnlockPubScreenList();

    /* The default public screen is locked, so it stays open; others are
       read while the list was known a moment ago: lock each public one */
    for (i = 0; i < n; i++)
    {
        struct Screen *locked = NULL;
        if (si[i].pubname[0])
        {
            locked = LockPubScreen((CONST_STRPTR)si[i].pubname);
            if (locked != si[i].s)
            {
                if (locked)
                    UnlockPubScreen(NULL, locked);
                continue;   /* closed meanwhile */
            }
        }
        else if (si[i].s != def)
        {
            /* a private screen: only listed, its fields are not read safely */
            gj *e = gj_push(list, gj_obj());
            gj_set(e, "title", si[i].title[0] ? gj_str(si[i].title) : gj_null());
            gj_set_str(e, "status", "private screen, not inspected");
#if GI_HAVE_DISPLAY_CLASS
            private_in_front = 1;
#endif
            continue;
        }
        add_screen(c, list, &si[i], si[i].s == front);
        if (locked)
            UnlockPubScreen(NULL, locked);
    }
    if (def)
        UnlockPubScreen(NULL, def);

    /* Intuition's monitor objects: one per display the drivers offer */
    {
        Object **ml = GetMonitorList(NULL);
        gj *mons = gj_set_arr(c->report, "monitors");
        int k;
        for (k = 0; ml && ml[k] && k < 16; k++)
        {
            IPTR v = 0;
            gj *m = gj_push(mons, gj_obj());
            if (GetAttr(MA_MonitorName, ml[k], &v) && v)
                gj_set(m, "name", gi_safe_str((const char *)v, 64));
            v = 0;
            if (GetAttr(MA_DriverName, ml[k], &v) && v)
                gj_set(m, "driver_name", gi_safe_str((const char *)v, 64));
            v = 0;
            if (GetAttr(MA_Manufacturer, ml[k], &v) && v)
                gj_set(m, "manufacturer", gi_safe_str((const char *)v, 64));
            v = 0;
            if (GetAttr(MA_MemorySize, ml[k], &v))
                gj_set_int(m, "memory_size", (long long)v);
        }
        if (ml)
            FreeMonitorList(ml);
    }
    snprintf(c->step_note, sizeof(c->step_note), "%d screens", n);
}

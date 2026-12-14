/*
 * GPUInfo: display modes and their timing, as the driver describes them.
 *
 * Mainline asks each display's mode enumerator (hidd.gfx.dmenum); ABIv11
 * asks the graphics driver itself (hidd.gfx.driver GetMode/NextModeID).
 * The values are stored as the driver gives them. The refresh rate here is
 * derived from them, and marked so.
 */
#include "platform.h"
#include "collect.h"
#include "gpuinfo.h"

#include <stdio.h>
#include <string.h>

OOP_AttrBase HiddSyncAttrBase;
OOP_AttrBase HiddPixFmtAttrBase;

#define MAX_MODES 160

static int bases(void)
{
    static int done, ok;
    if (!done)
    {
        done = 1;
        HiddSyncAttrBase = OOP_ObtainAttrBase((CONST_STRPTR)IID_Hidd_Sync);
        HiddPixFmtAttrBase = OOP_ObtainAttrBase((CONST_STRPTR)IID_Hidd_PixFmt);
        ok = HiddSyncAttrBase && HiddPixFmtAttrBase;
    }
    return ok;
}

static const char *cgx_name(IPTR f)
{
    static const char *const names[] =
    {
        "LUT8", "RGB15", "BGR15", "RGB15PC", "BGR15PC", "RGB16", "BGR16", "RGB16PC",
        "BGR16PC", "RGB24", "BGR24", "ARGB32", "BGRA32", "RGBA32"
    };
    return f < sizeof(names) / sizeof(names[0]) ? names[f] : "other";
}

static void flag_names(char *buf, size_t len, IPTR f)
{
    snprintf(buf, len, "%s%s%s%s", (f & GI_SYNC_INTERLACED) ? "interlaced" : "progressive",
             (f & GI_SYNC_DBLSCAN) ? ", double scan" : "",
             (f & GI_SYNC_HSYNCPLUS) ? ", +hsync" : ", -hsync",
             (f & GI_SYNC_VSYNCPLUS) ? ", +vsync" : ", -vsync");
}

/* The figures of one sync object */
static void read_sync(OOP_Object *sync, gj *o)
{
    IPTR pc = 0, hd = 0, hss = 0, hse = 0, ht = 0, vd = 0, vss = 0, vse = 0, vt = 0, fl = 0, desc = 0;
    long long r;
    char fn[80];
    OOP_GetAttr(sync, aHidd_Sync_PixelClock, &pc);
    OOP_GetAttr(sync, aHidd_Sync_HDisp, &hd);
    OOP_GetAttr(sync, aHidd_Sync_HSyncStart, &hss);
    OOP_GetAttr(sync, aHidd_Sync_HSyncEnd, &hse);
    OOP_GetAttr(sync, aHidd_Sync_HTotal, &ht);
    OOP_GetAttr(sync, aHidd_Sync_VDisp, &vd);
    OOP_GetAttr(sync, aHidd_Sync_VSyncStart, &vss);
    OOP_GetAttr(sync, aHidd_Sync_VSyncEnd, &vse);
    OOP_GetAttr(sync, aHidd_Sync_VTotal, &vt);
    OOP_GetAttr(sync, aHidd_Sync_Flags, &fl);
    OOP_GetAttr(sync, aHidd_Sync_Description, &desc);
    gj_set_int(o, "hdisp", (long long)hd);
    gj_set_int(o, "vdisp", (long long)vd);
    gj_set_int(o, "pixel_clock_hz", (long long)(ULONG)pc);
    gj_set_int(o, "hsync_start", (long long)hss);
    gj_set_int(o, "hsync_end", (long long)hse);
    gj_set_int(o, "htotal", (long long)ht);
    gj_set_int(o, "vsync_start", (long long)vss);
    gj_set_int(o, "vsync_end", (long long)vse);
    gj_set_int(o, "vtotal", (long long)vt);
    gj_set_int(o, "flags", (long long)fl);
    flag_names(fn, sizeof(fn), fl);
    gj_set_str(o, "scan", fn);
    if (desc)
        gj_set(o, "description", gi_safe_str((const char *)desc, 64));
    r = gi_refresh_mhz((unsigned long long)(ULONG)pc, (unsigned long)ht, (unsigned long)vt, (unsigned long)fl);
    if (r)
        gj_set_int(o, "refresh_mhz", r);
}

/* One mode lookup: the enumerator is a dmenum (mainline) or a driver (ABIv11) */
static int get_mode(OOP_Object *en, HIDDT_ModeID id, OOP_Object **sync, OOP_Object **pf)
{
#if GI_HAVE_DISPLAY_CLASS
    return HIDD_DMEnum_GetMode(en, id, sync, pf) ? 1 : 0;
#else
    static OOP_MethodID mid;
    struct { OOP_MethodID mID; HIDDT_ModeID modeID; OOP_Object **syncPtr; OOP_Object **pixFmtPtr; } p;
    if (!mid)
        mid = OOP_GetMethodID((CONST_STRPTR)IID_Hidd_Gfx, moHidd_Gfx_GetMode);
    p.mID = mid;
    p.modeID = id;
    p.syncPtr = sync;
    p.pixFmtPtr = pf;
    return OOP_DoMethod(en, &p.mID) ? 1 : 0;
#endif
}

static HIDDT_ModeID next_mode(OOP_Object *en, HIDDT_ModeID id, OOP_Object **sync, OOP_Object **pf)
{
#if GI_HAVE_DISPLAY_CLASS
    return HIDD_DMEnum_NextModeID(en, id, sync, pf);
#else
    static OOP_MethodID mid;
    struct { OOP_MethodID mID; HIDDT_ModeID modeID; OOP_Object **syncPtr; OOP_Object **pixFmtPtr; } p;
    if (!mid)
        mid = OOP_GetMethodID((CONST_STRPTR)IID_Hidd_Gfx, moHidd_Gfx_NextModeID);
    p.mID = mid;
    p.modeID = id;
    p.syncPtr = sync;
    p.pixFmtPtr = pf;
    return (HIDDT_ModeID)OOP_DoMethod(en, &p.mID);
#endif
}

void gi_collect_mode_list(OOP_Object *en, gj *owner, const char *source)
{
    gj *modes = gj_set_obj(owner, "modes"), *list, *fmts;
    OOP_Object *seen[MAX_MODES], *fseen[24];
    int nseen = 0, nf = 0, total = 0, guard;
    HIDDT_ModeID id = vHidd_ModeID_Invalid;

    if (!en || !bases())
    {
        gj_set_str(modes, "status", "unavailable");
        return;
    }
    gj_set_str(modes, "source", source);
    list = gj_set_arr(modes, "list");
    fmts = gj_set_arr(modes, "pixel_formats");
    for (guard = 0; guard < 4096; guard++)
    {
        OOP_Object *sync = NULL, *pf = NULL;
        int k, known = 0;
        id = next_mode(en, id, &sync, &pf);
        if (id == vHidd_ModeID_Invalid)
            break;
        total++;
        for (k = 0; k < nseen; k++)
            if (seen[k] == sync)
                known = 1;
        if (sync && !known && nseen < MAX_MODES)
        {
            seen[nseen++] = sync;
            read_sync(sync, gj_push(list, gj_obj()));
        }
        known = 0;
        for (k = 0; k < nf; k++)
            if (fseen[k] == pf)
                known = 1;
        if (pf && !known && nf < 24)
        {
            IPTR cgx = 0, depth = 0;
            fseen[nf++] = pf;
            OOP_GetAttr(pf, aHidd_PixFmt_CgxPixFmt, &cgx);
            OOP_GetAttr(pf, aHidd_PixFmt_Depth, &depth);
            gj_push(fmts, gj_strf("%s (depth %lu)", cgx_name(cgx), (unsigned long)depth));
        }
    }
    gj_set_str(modes, "status", "ok");
    gj_set_int(modes, "mode_ids", total);
    gj_set_int(modes, "syncs", nseen);
    if (nseen >= MAX_MODES)
        gj_set_bool(modes, "truncated", 1);
}

/* The timing of a screen's mode: hiddmode is the part of the display ID
   that the driver gave (the low 16 bits; graphics.library adds the
   monitor number above them, see rom/graphics/dispinfo.h) */
int gi_collect_mode_sync(OOP_Object *en, ULONG modeid, gj *timing, const char *source)
{
    OOP_Object *sync = NULL, *pf = NULL;
    gj *s;
    if (!en || !bases())
        return 0;
    s = gj_set_obj(timing, "sync");
    gj_set_str(s, "source", source);
    if (!get_mode(en, (HIDDT_ModeID)(modeid & 0xffff), &sync, &pf) || !sync)
    {
        gj_set_str(s, "status", "unavailable");
        gj_set_str(s, "reason", "the driver did not return the mode");
        return 0;
    }
    gj_set_str(s, "status", "ok");
    read_sync(sync, s);
    {
        long long r = 0;
        if (gj_get_i(s, "refresh_mhz", &r) && r > 0)
        {
            gj_set_int(timing, "refresh_mhz", r);
            gj_set_str(timing, "refresh_source", "derived: pixel clock / (htotal x vtotal)");
        }
    }
    return 1;
}

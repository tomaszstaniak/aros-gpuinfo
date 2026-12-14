/*
 * GPUInfo: system headers, and what differs between the two x86_64 ABIs.
 *
 * Mainline (ABIv1) SDKs have the OOP and HIDD headers. The ABIv11 2026.09
 * SDK has none: compat/abiv11/include holds copies of the generated OOP,
 * HIDD base, PCI and telemetry headers of mainline, whose function and
 * attribute numbering is the same as ABIv11 2026.09's (see
 * compat/abiv11/README). The graphics HIDD interfaces are numbered
 * differently, so their few attributes are defined here per ABI.
 */
#ifndef GPUINFO_PLATFORM_H
#define GPUINFO_PLATFORM_H

#include <exec/types.h>
#include <exec/execbase.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/var.h>
#include <dos/datetime.h>
#include <utility/hooks.h>
#include <utility/tagitem.h>
#include <graphics/gfxbase.h>
#include <graphics/displayinfo.h>
#include <graphics/monitor.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <intuition/intuitionbase.h>
#include <cybergraphx/cybergraphics.h>
#include <aros/asmcall.h>

#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <proto/cybergraphics.h>
#include <proto/oop.h>
#include <proto/utility.h>

#include <oop/oop.h>
#include <hidd/hidd.h>
#include <hidd/pci.h>
#include <hidd/telemetry.h>

#if defined(GI_ABI_V1)

#include <hidd/gfx.h>
#define GI_HAVE_DISPLAY_CLASS 1

#elif defined(GI_ABI_V11)

/* rom/hidds/gfx/gfx.conf and include/gfx.h at deadwood2/AROS ABIv11_2026.09 */
#define IID_Hidd_Gfx            "hidd.gfx.driver"
#define CLID_Hidd_Gfx           IID_Hidd_Gfx
#define IID_Hidd_BitMap         "hidd.gfx.bitmap"
#define aoHidd_Gfx_MemoryAttribs 0
#define aoHidd_Gfx_IsWindowed    3
#define aoHidd_Gfx_MemorySize   12
#define aoHidd_Gfx_MemoryClock  13
#define aoHidd_Gfx_DriverName   14
#define aoHidd_BitMap_GfxHidd    0
#define tHidd_Gfx_BASE          TAG_USER
#define tHidd_Gfx_MemAttribBASE (tHidd_Gfx_BASE + 0x3000)
enum
{
    tHidd_Gfx_MemTotal = tHidd_Gfx_MemAttribBASE,
    tHidd_Gfx_MemFree,
    tHidd_Gfx_MemAddressableTotal,
    tHidd_Gfx_MemAddressableFree,
    tHidd_Gfx_MemClock
};
#define HIDD_BM_PAD_MAGIC       0x6148
#define IS_HIDD_BM(bitmap)      ((bitmap)->pad == HIDD_BM_PAD_MAGIC)
#define HIDD_BM_EXTRAPLANES     8
/* The HIDD bitmap object sits where the ninth plane pointer is */
static inline OOP_Object *gi_bm_obj(struct BitMap *bm)
{
    OOP_Object *o;
    __builtin_memcpy(&o, &bm->Planes[HIDD_BM_EXTRAPLANES], sizeof(o));
    return o;
}
#define HIDD_BM_OBJ(bitmap)     gi_bm_obj(bitmap)
extern OOP_AttrBase HiddGfxAttrBase;
extern OOP_AttrBase HiddBitMapAttrBase;
#define aHidd_Gfx_MemoryAttribs (HiddGfxAttrBase + aoHidd_Gfx_MemoryAttribs)
#define aHidd_Gfx_IsWindowed    (HiddGfxAttrBase + aoHidd_Gfx_IsWindowed)
#define aHidd_Gfx_MemorySize    (HiddGfxAttrBase + aoHidd_Gfx_MemorySize)
#define aHidd_Gfx_MemoryClock   (HiddGfxAttrBase + aoHidd_Gfx_MemoryClock)
#define aHidd_Gfx_DriverName    (HiddGfxAttrBase + aoHidd_Gfx_DriverName)
#define aHidd_BitMap_GfxHidd    (HiddBitMapAttrBase + aoHidd_BitMap_GfxHidd)
#define GI_HAVE_DISPLAY_CLASS 0

/* Sync and pixel format interfaces: the same attribute order in both ABIs
   (rom/hidds/gfx/gfx.conf); GetMode and NextModeID are methods of the
   driver here, of the display mode enumerator in mainline */
typedef IPTR HIDDT_ModeID;
#define vHidd_ModeID_Invalid    ((HIDDT_ModeID)-1)
#define IID_Hidd_Sync           "hidd.gfx.sync"
#define IID_Hidd_PixFmt         "hidd.gfx.pixfmt"
#define moHidd_Gfx_NextModeID   4
#define moHidd_Gfx_GetMode      5
extern OOP_AttrBase HiddSyncAttrBase;
extern OOP_AttrBase HiddPixFmtAttrBase;
#define aHidd_Sync_PixelClock   (HiddSyncAttrBase + 7)
#define aHidd_Sync_HDisp        (HiddSyncAttrBase + 8)
#define aHidd_Sync_HSyncStart   (HiddSyncAttrBase + 9)
#define aHidd_Sync_HSyncEnd     (HiddSyncAttrBase + 10)
#define aHidd_Sync_HTotal       (HiddSyncAttrBase + 11)
#define aHidd_Sync_VDisp        (HiddSyncAttrBase + 12)
#define aHidd_Sync_VSyncStart   (HiddSyncAttrBase + 13)
#define aHidd_Sync_VSyncEnd     (HiddSyncAttrBase + 14)
#define aHidd_Sync_VTotal       (HiddSyncAttrBase + 15)
#define aHidd_Sync_Description  (HiddSyncAttrBase + 16)
#define aHidd_Sync_Flags        (HiddSyncAttrBase + 21)
#define aHidd_PixFmt_Depth      (HiddPixFmtAttrBase + 9)
#define aHidd_PixFmt_CgxPixFmt  (HiddPixFmtAttrBase + 17)

#else
#error "Build with -DGI_ABI_V1 or -DGI_ABI_V11"
#endif

/* Version of a library or HIDD module in the system's list, 0 if absent */
ULONG gi_resident_version(const char *name, UWORD *revision);

#endif

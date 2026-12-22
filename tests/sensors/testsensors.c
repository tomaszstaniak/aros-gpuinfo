/*
 * GPUInfoTestSensors: a telemetry provider for test machines only.
 *
 * Adds sensor objects (a hidd.telemetry subclass made at run time) to the
 * system's hardware tree, related to the first PCI display controllers, so
 * GPUInfo can be tested against providers that are slow, hang, report the
 * wrong units, disappear or come in identical pairs. Not part of the GPUInfo
 * package. Runs until Ctrl-C or SECONDS, then removes what it added; the
 * objects' code lives in this program, so it must not be stopped any other
 * way while a program reads the sensors.
 *
 *   GPUInfoTestSensors [DELAY=ms] [HANG] [HANGAFTER=s] [BADUNITS] [VANISH=s]
 *                      [RETURN=s] [TWIN] [SPIKES] [SECONDS=s]
 *
 * DELAY     every entry answers after this many milliseconds
 * HANG      no entry ever answers (the reading process waits forever)
 * HANGAFTER answers for so many seconds, then never again
 * BADUNITS  the power limit is given in watts while the reading is in mW
 * VANISH    the first object is removed after this many seconds
 * RETURN    and added again after this many seconds
 * SPIKES    the power rises to 190 W for 0.3 s every 10 s
 * TWIN      two identical objects that measure the same card
 *
 * AROS x86_64 ABIv1 (hiddclass relations); MIT licence like GPUInfo.
 */
#include <exec/types.h>
#include <dos/dos.h>
#include <dos/rdargs.h>
#include <oop/oop.h>
#include <hidd/hidd.h>
#include <hidd/pci.h>
#include <hidd/system.h>
#include <hidd/telemetry.h>
#include <utility/tagitem.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/oop.h>
#include <proto/utility.h>

#include <stdio.h>
#include <string.h>

struct Library *OOPBase;

OOP_AttrBase HiddAttrBase;
OOP_AttrBase HiddTelemetryAB;
OOP_AttrBase MetaAttrBase;
OOP_AttrBase HiddPCIDeviceAttrBase;

static LONG opt_delay, opt_hang, opt_badunits, opt_spikes, opt_hangafter = -1;
static long t_start;

struct sdata
{
    int number;     /* 1 or 2 */
};

static long now_ms(void) /* since 1978 */
{
    struct DateStamp ds;
    long ms;
    DateStamp(&ds);
    ms = ds.ds_Days * 86400000L + ds.ds_Minute * 60000L + ds.ds_Tick * 20L;
    /* the system time may be set back while this runs */
    if (ms < t_start)
        t_start = ms;
    return ms;
}

/* A value that moves between lo and hi with a period of about 20 s */
static LONG wave(LONG lo, LONG hi, int phase)
{
    long t = ((now_ms() - t_start) / 100 + phase * 37) % 200;
    long tri = t < 100 ? t : 200 - t;
    return lo + (LONG)((hi - lo) * tri / 100);
}

static const struct
{
    const char *id;
    ULONG units;
} entries[] =
{
    { "GPU Temperature", vHW_TelemetryUnit_MilliCelsius },
    { "Fan Speed",       vHW_TelemetryUnit_RPM },
    { "Board Power",     vHW_TelemetryUnit_MilliWatts },
};
#define NENTRIES 3

static IPTR S_New(OOP_Class *cl, OOP_Object *o, OOP_Msg msg)
{
    struct pRoot_New *m = (struct pRoot_New *)msg;
    o = (OOP_Object *)OOP_DoSuperMethod(cl, o, msg);
    if (o)
    {
        struct sdata *d = OOP_INST_DATA(cl, o);
        d->number = (int)GetTagData(TAG_USER + 1, 1, m->attrList);
    }
    return (IPTR)o;
}

static IPTR S_Get(OOP_Class *cl, OOP_Object *o, OOP_Msg msg)
{
    struct pRoot_Get *m = (struct pRoot_Get *)msg;
    if (m->attrID == aHidd_Telemetry_EntryCount)
    {
        *m->storage = NENTRIES;
        return TRUE;
    }
    return OOP_DoSuperMethod(cl, o, msg);
}

static IPTR S_GetEntryAttribs(OOP_Class *cl, OOP_Object *o, OOP_Msg msg)
{
    struct pHidd_Telemetry_GetEntryAttribs *m = (struct pHidd_Telemetry_GetEntryAttribs *)msg;
    struct sdata *d = OOP_INST_DATA(cl, o);
    struct TagItem *tstate = m->tags, *tag;
    LONG value = 0, min = 0, max = 0;

    if (m->index >= NENTRIES)
        return FALSE;
    if (opt_hang || (opt_hangafter >= 0 && now_ms() - t_start > opt_hangafter * 1000L))
        Wait(SIGBREAKF_CTRL_F);     /* the reader never gets an answer */
    if (opt_delay > 0)
        Delay(opt_delay / 20 > 0 ? opt_delay / 20 : 1);
    switch (m->index)
    {
    case 0: value = wave(40000, 70000, d->number); max = 95000; break;
    case 1: value = wave(800, 2500, d->number); max = 3000; break;
    case 2: value = wave(30000, 150000, d->number); max = opt_badunits ? 200 : 200000;
            if (opt_spikes && (now_ms() - t_start) % 10000 < 300)
                value = 190000;
            break;
    }
    while ((tag = NextTagItem(&tstate)))
    {
        switch (tag->ti_Tag)
        {
        case tHidd_Telemetry_EntryID:       *(CONST_STRPTR *)tag->ti_Data = (CONST_STRPTR)entries[m->index].id; break;
        case tHidd_Telemetry_EntryUnits:    *(ULONG *)tag->ti_Data = entries[m->index].units; break;
        case tHidd_Telemetry_EntryMin:      *(LONG *)tag->ti_Data = min; break;
        case tHidd_Telemetry_EntryMax:      *(LONG *)tag->ti_Data = max; break;
        case tHidd_Telemetry_EntryValue:    *(LONG *)tag->ti_Data = value; break;
        case tHidd_Telemetry_EntryReadOnly: *(BOOL *)tag->ti_Data = TRUE; break;
        }
    }
    return TRUE;
}

static const struct OOP_MethodDescr root_methods[] =
{
    { S_New, moRoot_New },
    { S_Get, moRoot_Get },
    { NULL, 0 }
};

static const struct OOP_MethodDescr telemetry_methods[] =
{
    { S_GetEntryAttribs, moHidd_Telemetry_GetEntryAttribs },
    { NULL, 0 }
};

static const struct OOP_InterfaceDescr interfaces[] =
{
    { root_methods, (CONST_STRPTR)IID_Root, 2 },
    { telemetry_methods, (CONST_STRPTR)IID_Hidd_Telemetry, 1 },
    { NULL, NULL, 0 }
};

/* The first display controllers on the PCI bus */
struct finder
{
    OOP_Object *dev[2];
    int n;
};

AROS_UFH3(void, find_display, AROS_UFHA(struct Hook *, h, A0), AROS_UFHA(OOP_Object *, dev, A2),
          AROS_UFHA(APTR, unused, A1))
{
    AROS_USERFUNC_INIT
    struct finder *f = h->h_Data;
    IPTR cls = 0;
    (void)unused;
    OOP_GetAttr(dev, aHidd_PCIDevice_Class, &cls);
    if (cls == 3 && f->n < 2)
        f->dev[f->n++] = dev;
    AROS_USERFUNC_EXIT
}

int main(void)
{
    static const char template_[] = "DELAY/K/N,HANG/S,BADUNITS/S,VANISH/K/N,TWIN/S,SECONDS/K/N,RETURN/K/N,"
        "SPIKES/S,HANGAFTER/K/N";
    SIPTR a[9] = { 0 };
    struct RDArgs *rd;
    OOP_Class *cls = NULL;
    OOP_Object *root = NULL, *pci = NULL, *sensor[2] = { NULL, NULL };
    struct finder f = { { NULL, NULL }, 0 };
    struct Hook hook;
    LONG vanish = -1, seconds = -1, again = -1;
    int i, n, rc = RETURN_FAIL;

    if (!(rd = ReadArgs((CONST_STRPTR)template_, a, NULL)))
    {
        PrintFault(IoErr(), (CONST_STRPTR)"GPUInfoTestSensors");
        return RETURN_ERROR;
    }
    opt_delay = a[0] ? *(LONG *)a[0] : 0;
    opt_hang = a[1] != 0;
    opt_badunits = a[2] != 0;
    if (a[3])
        vanish = *(LONG *)a[3];
    if (a[5])
        seconds = *(LONG *)a[5];
    if (a[6])
        again = *(LONG *)a[6];
    opt_spikes = a[7] != 0;
    if (a[8])
        opt_hangafter = *(LONG *)a[8];
    n = a[4] ? 2 : 1;
    t_start = now_ms();

    if (!(OOPBase = OpenLibrary((CONST_STRPTR)"oop.library", 0)))
        goto out;
    HiddAttrBase = OOP_ObtainAttrBase((CONST_STRPTR)IID_Hidd);
    HiddTelemetryAB = OOP_ObtainAttrBase((CONST_STRPTR)IID_Hidd_Telemetry);
    MetaAttrBase = OOP_ObtainAttrBase((CONST_STRPTR)IID_Meta);
    HiddPCIDeviceAttrBase = OOP_ObtainAttrBase((CONST_STRPTR)IID_Hidd_PCIDevice);
    if (!HiddAttrBase || !HiddTelemetryAB || !MetaAttrBase || !HiddPCIDeviceAttrBase)
    {
        printf("GPUInfoTestSensors: telemetry.hidd or pci.hidd is missing\n");
        goto out;
    }
    {
        struct TagItem tags[] =
        {
            { aMeta_SuperID,        (IPTR)CLID_Hidd_Telemetry },
            { aMeta_InterfaceDescr, (IPTR)interfaces },
            { aMeta_InstSize,       sizeof(struct sdata) },
            { TAG_DONE, 0 }
        };
        if (!(cls = (OOP_Class *)OOP_NewObject(NULL, (CONST_STRPTR)CLID_HiddMeta, tags)))
        {
            printf("GPUInfoTestSensors: the sensor class could not be made\n");
            goto out;
        }
    }
    root = OOP_NewObject(NULL, (CONST_STRPTR)CLID_Hidd_System, NULL);
    if (!root)
        root = OOP_NewObject(NULL, (CONST_STRPTR)CLID_HW_Root, NULL);
    if ((pci = OOP_NewObject(NULL, (CONST_STRPTR)CLID_Hidd_PCI, NULL)))
    {
        hook.h_Entry = (APTR)find_display;
        hook.h_Data = &f;
        HIDD_PCI_EnumDevices(pci, &hook, NULL);
    }
    for (i = 0; i < n && root; i++)
    {
        struct TagItem tags[] =
        {
            { aHidd_Name,         (IPTR)"GPUInfoTestSensors" },
            { aHidd_HardwareName, (IPTR)"GPUInfo test sensor" },
            { TAG_USER + 1,       (IPTR)(i + 1) },
            { TAG_DONE, 0 }
        };
        if ((sensor[i] = HW_AddDriver(root, cls, tags)))
        {
            /* TWIN: both on the same card, as two indistinguishable objects;
               without it the one object goes to the second display
               controller when there is one (a PCI Express card on q35) */
            OOP_Object *dev = f.dev[(n == 1 && f.n > 1) ? 1 : 0];
            if (dev)
                HIDD_AddRelation(sensor[i], vHidd_Relation_Monitors, dev, NULL);
        }
    }
    printf("GPUInfoTestSensors: %d object%s added (%d display controller%s found)%s%s%s. Ctrl-C removes them.\n",
           (sensor[0] != NULL) + (sensor[1] != NULL), n == 1 ? "" : "s", f.n, f.n == 1 ? "" : "s",
           opt_delay ? ", slow" : "", opt_hang ? ", hanging" : "", opt_badunits ? ", power limit in W" : "");
    fflush(stdout);

    /* wait: a second at a time, for Ctrl-C, VANISH and SECONDS */
    for (i = 0;; i++)
    {
        if (SetSignal(0, SIGBREAKF_CTRL_C) & SIGBREAKF_CTRL_C)
            break;
        if (seconds >= 0 && i >= seconds)
            break;
        if (vanish >= 0 && i == vanish && sensor[0])
        {
            HW_RemoveDriver(root, sensor[0]);
            sensor[0] = NULL;
            printf("GPUInfoTestSensors: the first object was removed\n");
            fflush(stdout);
        }
        if (again >= 0 && i == again && !sensor[0])
        {
            struct TagItem tags[] =
            {
                { aHidd_Name,         (IPTR)"GPUInfoTestSensors" },
                { aHidd_HardwareName, (IPTR)"GPUInfo test sensor" },
                { TAG_USER + 1,       1 },
                { TAG_DONE, 0 }
            };
            OOP_Object *dev = f.dev[(n == 1 && f.n > 1) ? 1 : 0];
            if ((sensor[0] = HW_AddDriver(root, cls, tags)) && dev)
                HIDD_AddRelation(sensor[0], vHidd_Relation_Monitors, dev, NULL);
            printf("GPUInfoTestSensors: the first object is back\n");
            fflush(stdout);
        }
        Delay(50);
    }
    rc = RETURN_OK;
out:
    for (i = 0; i < 2; i++)
        if (sensor[i])
            HW_RemoveDriver(root, sensor[i]);
    if (pci)
        OOP_DisposeObject(pci);
    if (cls)
        OOP_DisposeObject((OOP_Object *)cls);
    if (OOPBase)
    {
        if (HiddPCIDeviceAttrBase)
            OOP_ReleaseAttrBase((CONST_STRPTR)IID_Hidd_PCIDevice);
        if (MetaAttrBase)
            OOP_ReleaseAttrBase((CONST_STRPTR)IID_Meta);
        if (HiddTelemetryAB)
            OOP_ReleaseAttrBase((CONST_STRPTR)IID_Hidd_Telemetry);
        if (HiddAttrBase)
            OOP_ReleaseAttrBase((CONST_STRPTR)IID_Hidd);
        CloseLibrary(OOPBase);
    }
    FreeArgs(rd);
    printf("GPUInfoTestSensors: done\n");
    return rc;
}

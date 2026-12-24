/*
 * GPUInfo: PCI display controllers, graphics drivers, displays and sensors.
 *
 * Sensors are tied to a device only through relations the providers
 * declared (Monitors from the sensor, Exposes from the driver; hiddclass
 * 1.3 and later). Labels, names and enumeration order are never used to
 * pair them. A sensor without such a relation is reported as unassigned.
 */
#include "platform.h"
#include "collect.h"
#include "gpuinfo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

OOP_AttrBase HiddAttrBase;
OOP_AttrBase HWAttrBase;
OOP_AttrBase HiddPCIDeviceAttrBase;
OOP_AttrBase HiddTelemetryAB;
OOP_AttrBase HiddGfxAttrBase;
OOP_AttrBase HiddBitMapAttrBase;
#if GI_HAVE_DISPLAY_CLASS
OOP_AttrBase HiddDisplayAttrBase;
#endif

static int haveHidd, haveHW, havePCIDev, haveTelemetry, haveGfx, haveBitMap;
static int light_walk;      /* sensors only: skip the mode lists */
#if GI_HAVE_DISPLAY_CLASS
static int haveDisplay;
#endif

static void obtain_bases(void)
{
    static int done;
    if (done)
        return;
    done = 1;
    haveHidd      = (HiddAttrBase = OOP_ObtainAttrBase((CONST_STRPTR)IID_Hidd)) != 0;
    haveHW        = (HWAttrBase = OOP_ObtainAttrBase((CONST_STRPTR)IID_HW)) != 0;
    havePCIDev    = (HiddPCIDeviceAttrBase = OOP_ObtainAttrBase((CONST_STRPTR)IID_Hidd_PCIDevice)) != 0;
    haveTelemetry = (HiddTelemetryAB = OOP_ObtainAttrBase((CONST_STRPTR)IID_Hidd_Telemetry)) != 0;
    haveGfx       = (HiddGfxAttrBase = OOP_ObtainAttrBase((CONST_STRPTR)IID_Hidd_Gfx)) != 0;
    haveBitMap    = (HiddBitMapAttrBase = OOP_ObtainAttrBase((CONST_STRPTR)IID_Hidd_BitMap)) != 0;
#if GI_HAVE_DISPLAY_CLASS
    haveDisplay   = (HiddDisplayAttrBase = OOP_ObtainAttrBase((CONST_STRPTR)IID_Hidd_Display)) != 0;
#endif
}

/* Attribute bases for the screen step too */
int gi_gfx_bases(void)
{
    obtain_bases();
    return haveGfx && haveBitMap && haveHidd;
}

const struct gi_objref *gi_find_ref(const struct gi_objref *refs, int n, const void *object)
{
    int i;
    for (i = 0; i < n; i++)
        if (refs[i].object == object)
            return &refs[i];
    return NULL;
}

/* Is the object of this class or a subclass of it? */
static int is_a(OOP_Object *o, const char *classID)
{
    OOP_Class *cl;
    for (cl = OOP_OCLASS(o); cl; cl = cl->superclass)
        if (cl->ClassNode.ln_Name && !strcmp(cl->ClassNode.ln_Name, classID))
            return 1;
    return 0;
}

static const char *class_name(OOP_Object *o)
{
    OOP_Class *cl = OOP_OCLASS(o);
    return (cl && cl->ClassNode.ln_Name) ? (const char *)cl->ClassNode.ln_Name : "?";
}

static gj *get_str_attr(OOP_Object *o, OOP_AttrID attr, size_t max)
{
    IPTR v = 0;
    OOP_GetAttr(o, attr, &v);
    return v ? gi_safe_str((const char *)v, max) : gj_null();
}

/*** PCI *******************************************************************/

struct pciwalk
{
    struct gi_coll *c;
    gj *devices;
    int total;
    struct { OOP_Object *o; UBYTE secbus; } bridges[GI_MAX_OBJS];
    int nbridges;
    UBYTE devbus[GI_MAX_OBJS];
};

static void pci_hex(gj *o, const char *key, IPTR v, int digits)
{
    gj_set(o, key, gj_strf("0x%0*lx", digits, (unsigned long)v));
}

AROS_UFH3S(void, pciEnumFunc,
    AROS_UFHA(struct Hook *, hook, A0),
    AROS_UFHA(OOP_Object *, dev, A2),
    AROS_UFHA(APTR, msg, A1))
{
    AROS_USERFUNC_INIT

    struct pciwalk *w = hook->h_Data;
    IPTR cls = 0, sub = 0, ifc = 0, bus = 0, d = 0, fn = 0, v = 0;
    gj *e, *bars;
    char addr[40];
    int i;

    (void)msg;
    w->total++;
    {
        IPTR isb = 0, sb = 0;
        OOP_GetAttr(dev, aHidd_PCIDevice_isBridge, &isb);
        if (isb && w->nbridges < GI_MAX_OBJS)
        {
            OOP_GetAttr(dev, aHidd_PCIDevice_SecBus, &sb);
            w->bridges[w->nbridges].o = dev;
            w->bridges[w->nbridges].secbus = (UBYTE)sb;
            w->nbridges++;
        }
    }
    OOP_GetAttr(dev, aHidd_PCIDevice_Class, &cls);
    OOP_GetAttr(dev, aHidd_PCIDevice_SubClass, &sub);
    OOP_GetAttr(dev, aHidd_PCIDevice_Interface, &ifc);
    /* Display controllers: VGA, XGA, 3D and other (class 0x03) */
    if (cls != 0x03 || w->c->npci >= GI_MAX_OBJS)
        return;

    OOP_GetAttr(dev, aHidd_PCIDevice_Bus, &bus);
    OOP_GetAttr(dev, aHidd_PCIDevice_Dev, &d);
    OOP_GetAttr(dev, aHidd_PCIDevice_Sub, &fn);
    snprintf(addr, sizeof(addr), "%02lx:%02lx.%lx", (unsigned long)bus, (unsigned long)d, (unsigned long)fn);

    e = gj_push(w->devices, gj_obj());
    gj_set_str(e, "address", addr);
    gj_set_int(e, "bus", (long long)bus);
    gj_set_int(e, "device", (long long)d);
    gj_set_int(e, "function", (long long)fn);
    v = 0; OOP_GetAttr(dev, aHidd_PCIDevice_VendorID, &v); pci_hex(e, "vendor_id", v, 4);
    v = 0; OOP_GetAttr(dev, aHidd_PCIDevice_ProductID, &v); pci_hex(e, "product_id", v, 4);
    v = 0; OOP_GetAttr(dev, aHidd_PCIDevice_SubsystemVendorID, &v); pci_hex(e, "subsystem_vendor_id", v, 4);
    v = 0; OOP_GetAttr(dev, aHidd_PCIDevice_SubsystemID, &v); pci_hex(e, "subsystem_id", v, 4);
    v = 0; OOP_GetAttr(dev, aHidd_PCIDevice_RevisionID, &v); pci_hex(e, "revision", v, 2);
    gj_set(e, "class_code", gj_strf("0x%02lx%02lx%02lx", (unsigned long)cls, (unsigned long)sub, (unsigned long)ifc));
    gj_set(e, "class_name", get_str_attr(dev, aHidd_PCIDevice_ClassDesc, 64));
    gj_set(e, "subclass_name", get_str_attr(dev, aHidd_PCIDevice_SubClassDesc, 64));
    gj_set(e, "owner", get_str_attr(dev, aHidd_PCIDevice_Owner, 64));
    if (w->c->relations)
        gj_set(e, "device_path", get_str_attr(dev, aHidd_DevicePath, 96));

    /* Address windows the device decodes; not the size of its memory */
    bars = gj_set_arr(e, "bars");
    for (i = 0; i < 6; i++)
    {
        IPTR size = 0, type = 0;
        OOP_GetAttr(dev, aHidd_PCIDevice_Size0 + i * 3, &size);
        OOP_GetAttr(dev, aHidd_PCIDevice_Type0 + i * 3, &type);
        if (size)
        {
            gj *b = gj_push(bars, gj_obj());
            gj_set_int(b, "index", i);
            gj_set_int(b, "size", (long long)size);
            gj_set_str(b, "kind", (type & 1) ? "io" : "memory");
            gj_set_bool(b, "prefetchable", (type & 8) != 0);
        }
    }
    v = 0;
    OOP_GetAttr(dev, aHidd_PCIDevice_CapabilityPCIE, &v);
    gj_set_bool(e, "pci_express", v != 0);
    gi_pci_details(dev, e);
    gj_set_arr(e, "drivers");   /* filled from relations by the HW walk */
    w->devbus[w->c->npci] = (UBYTE)bus;

    w->c->pci[w->c->npci].object = dev;
    snprintf(w->c->pci[w->c->npci].id, sizeof(w->c->pci[0].id), "%s", addr);
    w->c->pci[w->c->npci].node = e;
    w->c->npci++;

    AROS_USERFUNC_EXIT
}

/* Vendor, device and board names from DEVS:pci.ids, when that file is
   installed. One pass, at most 4 MB read; numeric IDs stay the reference.
   The board name is the subsystem line under the device; the board maker
   is the vendor entry of the subsystem vendor ID. */
static unsigned hexid(const gj *node, const char *key)
{
    const char *s = gj_get_s(node, key);
    return s ? (unsigned)strtoul(s, NULL, 16) : 0xffffffffu;
}

static char *name_after(char *line, int skip)
{
    char *name = line + skip;
    name[strcspn(name, "\r\n")] = 0;
    while (*name == ' ')
        name++;
    return name;
}

static void pci_names(struct gi_coll *c, gj *pciobj)
{
    BPTR fh;
    char line[256];
    unsigned vend = 0xffffffffu, prod = 0xffffffffu;
    int i;
    long bytes = 0;

    if (!c->npci)
        return;
    if (!(fh = Open((CONST_STRPTR)"DEVS:pci.ids", MODE_OLDFILE)))
    {
        gj_set_str(pciobj, "names_source", "none (DEVS:pci.ids not found)");
        return;
    }
    gj_set_str(pciobj, "names_source", "DEVS:pci.ids");
    while (bytes < 4L * 1024 * 1024 && FGets(fh, (STRPTR)line, sizeof(line)))
    {
        bytes += (long)strlen(line);
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r')
            continue;
        if (line[0] == 'C' && line[1] == ' ')
            break;      /* class list follows the devices */
        if (line[0] != '\t')
        {
            vend = (unsigned)strtoul(line, NULL, 16);
            prod = 0xffffffffu;
            for (i = 0; i < c->npci; i++)
            {
                gj *n = c->pci[i].node;
                if (hexid(n, "vendor_id") == vend && !gj_get(n, "vendor_name"))
                    gj_set(n, "vendor_name", gi_safe_str(name_after(line, 4), 96));
                if (hexid(n, "subsystem_vendor_id") == vend && !gj_get(n, "subsystem_vendor_name"))
                    gj_set(n, "subsystem_vendor_name", gi_safe_str(name_after(line, 4), 96));
            }
        }
        else if (line[1] != '\t')
        {
            prod = (unsigned)strtoul(line + 1, NULL, 16);
            for (i = 0; i < c->npci; i++)
            {
                gj *n = c->pci[i].node;
                if (hexid(n, "vendor_id") == vend && hexid(n, "product_id") == prod && !gj_get(n, "product_name"))
                    gj_set(n, "product_name", gi_safe_str(name_after(line, 6), 120));
            }
        }
        else
        {
            unsigned sv = 0, sd = 0;
            if (sscanf(line + 2, "%x %x", &sv, &sd) != 2)
                continue;
            for (i = 0; i < c->npci; i++)
            {
                gj *n = c->pci[i].node;
                if (hexid(n, "vendor_id") == vend && hexid(n, "product_id") == prod &&
                    hexid(n, "subsystem_vendor_id") == sv && hexid(n, "subsystem_id") == sd &&
                    !gj_get(n, "subsystem_name"))
                    gj_set(n, "subsystem_name", gi_safe_str(name_after(line, 12), 120));
            }
        }
    }
    Close(fh);
}

/* Reference specifications from the file beside the program */
static void pci_reference(struct gi_coll *c, gj *pciobj)
{
    static const char path[] = "PROGDIR:Data/gpu-specs.txt";
    char err[160];
    size_t len = 0;
    char *text;
    int i;
    if (!c->npci)
        return;
    text = gi_load_file(path, 2L * 1024 * 1024, &len, err, sizeof(err));
    if (!text)
    {
        gj_set(pciobj, "reference_source", gj_strf("none (%s)", err));
        return;
    }
    gj_set_str(pciobj, "reference_source", path);
    for (i = 0; i < c->npci; i++)
    {
        gj *n = c->pci[i].node;
        gj *ref = gi_specdb_lookup(text, hexid(n, "vendor_id"), hexid(n, "product_id"),
                                   hexid(n, "subsystem_vendor_id"), hexid(n, "subsystem_id"));
        if (ref)
            gj_set(n, "reference", ref);
    }
    free(text);
}

void gi_collect_pci(struct gi_coll *c)
{
    gj *pciobj = gj_set_obj(c->report, "pci");
    struct pciwalk w;
    struct Hook hook;
    OOP_Object *pci;

    obtain_bases();
    memset(&w, 0, sizeof(w));
    w.c = c;
    if (!haveHidd || !havePCIDev)
    {
        gj_set_str(pciobj, "status", "unavailable");
        gj_set_str(pciobj, "reason", "pci.hidd interfaces are not in the system");
        c->step_status = "unavailable";
        return;
    }
    if (!(pci = OOP_NewObject(NULL, (CONST_STRPTR)CLID_Hidd_PCI, NULL)))
    {
        gj_set_str(pciobj, "status", "unavailable");
        gj_set_str(pciobj, "reason", "no PCI subsystem object (no PCI bus or pci.hidd not started)");
        c->step_status = "unavailable";
        return;
    }
    w.devices = gj_arr();
    memset(&hook, 0, sizeof(hook));
    hook.h_Entry = (HOOKFUNC)(APTR)pciEnumFunc;
    hook.h_Data = &w;
    HIDD_PCI_EnumDevices(pci, &hook, NULL);
    OOP_DisposeObject(pci);

    /* The bridge whose secondary bus a display controller is on */
    {
        int i, k;
        for (i = 0; i < c->npci; i++)
        {
            gj *pcie = gj_get(c->pci[i].node, "pcie");
            if (!pcie || !gj_get_s(pcie, "status") || strcmp(gj_get_s(pcie, "status"), "ok"))
                continue;
            for (k = 0; k < w.nbridges; k++)
                if (w.bridges[k].secbus == w.devbus[i] && w.bridges[k].o != c->pci[i].object)
                {
                    gi_pci_upstream(w.bridges[k].o, pcie);
                    break;
                }
        }
    }

    gj_set_str(pciobj, "status", "ok");
    gj_set_int(pciobj, "device_count", w.total);
    gj_set(pciobj, "display_controllers", w.devices);
    pci_names(c, pciobj);
    pci_reference(c, pciobj);
    snprintf(c->step_note, sizeof(c->step_note), "%d devices, %d display controllers", w.total, c->npci);
}

/*** Relations **************************************************************/

struct relmsg
{
    struct gi_coll *c;
    ULONG type;
    OOP_Object *found[16];
    int nfound;
};

AROS_UFH3S(BOOL, relEnumFunc,
    AROS_UFHA(struct Hook *, hook, A0),
    AROS_UFHA(struct HIDD_Relation *, rel, A2),
    AROS_UFHA(struct relmsg *, m, A1))
{
    AROS_USERFUNC_INIT

    (void)hook;
    if (rel->hr_Object && m->nfound < 16)
        m->found[m->nfound++] = rel->hr_Object;
    return FALSE;

    AROS_USERFUNC_EXIT
}

/* Objects related to o by type, as declared by the providers */
static int related(struct gi_coll *c, OOP_Object *o, ULONG type, struct relmsg *m)
{
    struct Hook hook;
    m->c = c;
    m->type = type;
    m->nfound = 0;
    if (!c->relations || !is_a(o, CLID_Hidd))
        return 0;
    memset(&hook, 0, sizeof(hook));
    hook.h_Entry = (HOOKFUNC)(APTR)relEnumFunc;
    HIDD_EnumRelations(o, type, &hook, m);
    return m->nfound;
}

/* A PCI device object's address; it may be a device GPUInfo did not list
   (not a display controller), then the address is read from it */
static void pci_label(struct gi_coll *c, OOP_Object *dev, char *buf, size_t len)
{
    const struct gi_objref *r = gi_find_ref(c->pci, c->npci, dev);
    IPTR bus = 0, d = 0, fn = 0;
    if (r)
    {
        snprintf(buf, len, "%s", r->id);
        return;
    }
    OOP_GetAttr(dev, aHidd_PCIDevice_Bus, &bus);
    OOP_GetAttr(dev, aHidd_PCIDevice_Dev, &d);
    OOP_GetAttr(dev, aHidd_PCIDevice_Sub, &fn);
    snprintf(buf, len, "%02lx:%02lx.%lx", (unsigned long)bus, (unsigned long)d, (unsigned long)fn);
}

/*** The HW tree: drivers and sensors ***************************************/

struct hwwalk
{
    struct gi_coll *c;
    OOP_Object *objs[GI_MAX_OBJS * 2];
    int nobjs;
    int depth;
};

static void walk(struct hwwalk *w, OOP_Object *o);
static const char *unit_kind(const char *id);

AROS_UFH3S(BOOL, hwEnumFunc,
    AROS_UFHA(struct Hook *, hook, A0),
    AROS_UFHA(OOP_Object *, driver, A2),
    AROS_UFHA(struct hwwalk *, w, A1))
{
    AROS_USERFUNC_INIT

    (void)hook;
    walk(w, driver);
    return FALSE;

    AROS_USERFUNC_EXIT
}

static void walk(struct hwwalk *w, OOP_Object *o)
{
    int i;
    if (!o || w->depth > 8)
        return;
    for (i = 0; i < w->nobjs; i++)
        if (w->objs[i] == o)
            return;
    if (w->nobjs < (int)(sizeof(w->objs) / sizeof(w->objs[0])))
        w->objs[w->nobjs++] = o;
    if (haveHW && is_a(o, CLID_HW))
    {
        struct Hook hook;
        memset(&hook, 0, sizeof(hook));
        hook.h_Entry = (HOOKFUNC)(APTR)hwEnumFunc;
        w->depth++;
        HW_EnumDrivers(o, &hook, w);
        w->depth--;
    }
}

/* For the monitoring sources (mon_sources.c): the same walk, relations and
   addresses, without building a report */
int gi_hw_objects(OOP_Object **objs, int max)
{
    static OOP_Object *root;
    struct hwwalk *w;
    int n;
    obtain_bases();
    if (!haveHidd || !haveHW)
        return -1;
    if (!root && !(root = OOP_NewObject(NULL, (CONST_STRPTR)CLID_HW_Root, NULL)))
        return -1;
    if (!(w = calloc(1, sizeof(*w))))
        return -1;
    walk(w, root);
    n = w->nobjs < max ? w->nobjs : max;
    memcpy(objs, w->objs, n * sizeof(*objs));
    free(w);
    return n;
}

int gi_is_a(OOP_Object *o, const char *classID)
{
    return is_a(o, classID);
}

const char *gi_class_name(OOP_Object *o)
{
    return class_name(o);
}

int gi_related(int relations, OOP_Object *o, ULONG type, OOP_Object **found, int max)
{
    struct gi_coll *c = calloc(1, sizeof(*c));
    struct relmsg m;
    int n;
    if (!c)
        return 0;
    c->relations = relations;
    n = related(c, o, type, &m);
    if (n > max)
        n = max;
    memcpy(found, m.found, n * sizeof(*found));
    free(c);
    return n;
}

const char *gi_entry_kind(const char *id)
{
    return unit_kind(id);
}

static const char *unit_kind(const char *id)
{
    static const char *const thresholds[] = { "Passive", "Critical", "Hot", "Shutdown", NULL };
    int i;
    if (!id)
        return "reading";
    for (i = 0; thresholds[i]; i++)
        if (!strcmp(id, thresholds[i]))
            return "threshold";
    if (!strncmp(id, "Active", 6))
        return "threshold";
    return "reading";
}

static void add_sensor(struct gi_coll *c, gj *list, OOP_Object *o)
{
    gj *s, *entries;
    IPTR count = 0;
    ULONG i;
    struct relmsg m;
    char id[40];

    if (c->nsensors >= GI_MAX_OBJS || gi_find_ref(c->sensors, c->nsensors, o))
        return;
    snprintf(id, sizeof(id), "sensor:%d", c->nsensors);
    s = gj_push(list, gj_obj());
    gj_set_str(s, "id", id);
    gj_set(s, "name", get_str_attr(o, aHidd_Name, 64));
    gj_set(s, "hardware_name", get_str_attr(o, aHidd_HardwareName, 96));
    gj_set_str(s, "class", class_name(o));
    if (c->relations)
        gj_set(s, "device_path", get_str_attr(o, aHidd_DevicePath, 96));
    c->sensors[c->nsensors].object = o;
    snprintf(c->sensors[c->nsensors].id, sizeof(c->sensors[0].id), "%s", id);
    c->sensors[c->nsensors].node = s;
    c->nsensors++;

    /* What its readings are about */
    {
        gj *mon = gj_set_arr(s, "monitors");
        int k;
        if (related(c, o, vHidd_Relation_Monitors, &m))
        {
            for (k = 0; k < m.nfound; k++)
            {
                gj *t = gj_push(mon, gj_obj());
                if (havePCIDev && is_a(m.found[k], CLID_Hidd_PCIDevice))
                {
                    char addr[40];
                    pci_label(c, m.found[k], addr, sizeof(addr));
                    gj_set_str(t, "kind", "pci");
                    gj_set_str(t, "pci", addr);
                }
                else
                {
                    gj_set_str(t, "kind", "object");
                    gj_set(t, "name", get_str_attr(m.found[k], aHidd_Name, 64));
                    gj_set_str(t, "class", class_name(m.found[k]));
                }
            }
        }
        gj_set_str(s, "association", m.nfound ? "relation" : "none");
    }

    entries = gj_set_arr(s, "entries");
    OOP_GetAttr(o, aHidd_Telemetry_EntryCount, &count);
    gj_set_int(s, "entry_count", (long long)count);
    if (count > 64)
        count = 64;
    if (c->apart)
        return;
    for (i = 0; i < count; i++)
    {
        CONST_STRPTR eid = NULL;
        ULONG units = 0;
        LONG vmin = 0, vmax = 0, value = 0;
        BOOL ro = TRUE;
        struct TagItem tags[] =
        {
            { tHidd_Telemetry_EntryID,       (IPTR)&eid   },
            { tHidd_Telemetry_EntryUnits,    (IPTR)&units },
            { tHidd_Telemetry_EntryMin,      (IPTR)&vmin  },
            { tHidd_Telemetry_EntryMax,      (IPTR)&vmax  },
            { tHidd_Telemetry_EntryValue,    (IPTR)&value },
            { tHidd_Telemetry_EntryReadOnly, (IPTR)&ro    },
            { TAG_DONE, 0 }
        };
        long t0 = gi_now_ms();
        gj *e = gj_push(entries, gj_obj());
        BOOL ok = HIDD_Telemetry_GetEntryAttribs(o, i, tags);
        gj_set_int(e, "index", (long long)i);
        if (!ok)
        {
            gj_set_str(e, "status", "unavailable");
            gj_set_str(e, "reason", "the provider did not answer for this entry");
            continue;
        }
        gj_set(e, "id", eid ? gi_safe_str((const char *)eid, 48) : gj_null());
        gj_set_str(e, "kind", unit_kind((const char *)eid));
        gj_set_str(e, "unit", gi_unit_name(units));
        gj_set_int(e, "unit_code", (long long)units);
        gj_set_int(e, "value", (long long)value);
        gj_set_int(e, "min", (long long)vmin);
        gj_set_int(e, "max", (long long)vmax);
        gj_set_str(e, "access", ro ? "read-only" : "writable");
        gj_set_str(e, "status", "ok");
        gj_set_int(e, "read_ms", gi_now_ms() - t0);
    }
}

#if GI_HAVE_DISPLAY_CLASS
static const char *connector_name(IPTR t)
{
    static const char *const names[] =
    {
        "unknown", "VGA", "DVI-I", "DVI-D", "DVI-A", "Composite", "S-Video", "LVDS",
        "Component", "9-pin DIN", "DisplayPort", "HDMI-A", "HDMI-B", "TV", "eDP",
        "Virtual", "DSI", "DPI", "Writeback", "SPI", "USB"
    };
    return t < sizeof(names) / sizeof(names[0]) ? names[t] : "other";
}

static void add_display(gj *list, OOP_Object *disp)
{
    IPTR t = 0, id = 0, caps = 0, state = 0, planes = 0, vbl = 0;
    gj *d = gj_push(list, gj_obj());
    gj_set(d, "name", get_str_attr(disp, aHidd_Display_Name, 64));
    OOP_GetAttr(disp, aHidd_Display_ConnectorType, &t);
    OOP_GetAttr(disp, aHidd_Display_ConnectorID, &id);
    OOP_GetAttr(disp, aHidd_Display_CompositionCapabilities, &caps);
    OOP_GetAttr(disp, aHidd_Display_CompositionState, &state);
    OOP_GetAttr(disp, aHidd_Display_PlaneCount, &planes);
    OOP_GetAttr(disp, aHidd_Display_VBlankCount, &vbl);
    gj_set_str(d, "connector", connector_name(t));
    gj_set_int(d, "connector_type", (long long)t);
    gj_set_int(d, "connector_id", (long long)id);
    gj_set(d, "composition_capabilities", gj_strf("0x%08lx", (unsigned long)caps));
    gj_set(d, "composition_state", gj_strf("0x%08lx", (unsigned long)state));
    gj_set_int(d, "planes", (long long)planes);
    if (vbl)
        gj_set_int(d, "vblank_count", (long long)vbl);
    else
        gj_set(d, "vblank_count", gi_meas_none("unavailable", "the driver does not count frames", NULL));
    {
        OOP_Object *dm = NULL;
        OOP_GetAttr(disp, aHidd_Display_DMEnumerator, (IPTR *)&dm);
        if (!light_walk)
            gi_collect_mode_list(dm, d, "display mode enumerator of this display");
    }
}
#endif

static void mem_tag(gj *mem, const char *key, IPTR v, const char *source)
{
    if (v == (IPTR)~0)
        gj_set(mem, key, gi_meas_none("unavailable", "not reported by the driver", source));
    else if (v == (IPTR)~1)
        gj_set(mem, key, gi_meas_none("unavailable", GI_NO_VIDEO_MEMORY, source));
    else
        gj_set(mem, key, gi_meas_int((long long)v, "bytes", source));
}

static void add_driver(struct gi_coll *c, gj *list, OOP_Object *o)
{
    gj *d, *mem, *pcis;
    IPTR v;
    struct relmsg m;
    char id[40];
    struct TagItem memTags[] =
    {
        { tHidd_Gfx_MemTotal,            ~0 },
        { tHidd_Gfx_MemFree,             ~0 },
        { tHidd_Gfx_MemAddressableTotal, ~0 },
        { tHidd_Gfx_MemAddressableFree,  ~0 },
        { tHidd_Gfx_MemClock,            ~0 },
        { TAG_DONE,                      0  }
    };
    int k;

    if (c->ndrivers >= GI_MAX_OBJS || gi_find_ref(c->drivers, c->ndrivers, o))
        return;
    snprintf(id, sizeof(id), "driver:%d", c->ndrivers);
    d = gj_push(list, gj_obj());
    gj_set_str(d, "id", id);
    gj_set(d, "name", get_str_attr(o, aHidd_Name, 64));
    gj_set(d, "hardware_name", get_str_attr(o, aHidd_HardwareName, 96));
    gj_set(d, "producer", get_str_attr(o, aHidd_ProducerName, 64));
    gj_set_str(d, "class", class_name(o));
    gj_set(d, "driver_name", get_str_attr(o, aHidd_Gfx_DriverName, 64));
    {
        IPTR nm = 0;
        UWORD rev = 0;
        ULONG ver;
        OOP_GetAttr(o, aHidd_Name, &nm);
        ver = nm ? gi_resident_version((const char *)nm, &rev) : 0;
        if (ver)
            gj_set(d, "version", gj_strf("%lu.%u", (unsigned long)ver, (unsigned)rev));
    }
    v = 0;
    OOP_GetAttr(o, aHidd_Gfx_IsWindowed, &v);
    gj_set_bool(d, "windowed", v != 0);
    if (c->relations)
        gj_set(d, "device_path", get_str_attr(o, aHidd_DevicePath, 96));
    c->drivers[c->ndrivers].object = o;
    snprintf(c->drivers[c->ndrivers].id, sizeof(c->drivers[0].id), "%s", id);
    c->drivers[c->ndrivers].node = d;
    c->ndrivers++;

    /* The base software class has no memory and no PCI device */
    mem = gj_set_obj(d, "memory");
    OOP_GetAttr(o, aHidd_Gfx_MemoryAttribs, (IPTR *)memTags);
    v = 0;
    OOP_GetAttr(o, aHidd_Name, &v);
    if (gi_memory_is_screen((const char *)v, memTags[0].ti_Data, memTags[1].ti_Data, memTags[2].ti_Data))
        for (k = 0; k < 4; k++)
            memTags[k].ti_Data = (IPTR)~1;
    mem_tag(mem, "total", memTags[0].ti_Data, "Gfx MemoryAttribs");
    mem_tag(mem, "free", memTags[1].ti_Data, "Gfx MemoryAttribs");
    mem_tag(mem, "addressable_total", memTags[2].ti_Data, "Gfx MemoryAttribs");
    mem_tag(mem, "addressable_free", memTags[3].ti_Data, "Gfx MemoryAttribs");
    if (memTags[4].ti_Data == (IPTR)~0)
        gj_set(mem, "clock", gi_meas_none("unavailable", "not reported by the driver", "Gfx MemoryAttribs"));
    else
        gj_set(mem, "clock", gi_meas_int((long long)memTags[4].ti_Data, "hertz", "Gfx MemoryAttribs"));

    /* The PCI device it drives: a declared relation, else aHW_Device */
    pcis = gj_set_arr(d, "pci");
    if (related(c, o, vHidd_Relation_Device, &m))
    {
        for (k = 0; k < m.nfound; k++)
        {
            if (havePCIDev && is_a(m.found[k], CLID_Hidd_PCIDevice))
            {
                char addr[40];
                const struct gi_objref *r = gi_find_ref(c->pci, c->npci, m.found[k]);
                pci_label(c, m.found[k], addr, sizeof(addr));
                gj_push(pcis, gj_str(addr));
                if (r)
                    gj_push(gj_get(r->node, "drivers"), gj_strf("%s (%s)",
                            gj_get_s(d, "name") ? gj_get_s(d, "name") : "?", id));
            }
        }
        gj_set_str(d, "pci_link", "relation");
    }
    else if (haveHW)
    {
        OOP_Object *dev = NULL;
        OOP_GetAttr(o, aHW_Device, (IPTR *)&dev);
        if (dev && havePCIDev && is_a(dev, CLID_Hidd_PCIDevice))
        {
            char addr[40];
            const struct gi_objref *r = gi_find_ref(c->pci, c->npci, dev);
            pci_label(c, dev, addr, sizeof(addr));
            gj_push(pcis, gj_str(addr));
            if (r)
                gj_push(gj_get(r->node, "drivers"), gj_strf("%s (%s)",
                        gj_get_s(d, "name") ? gj_get_s(d, "name") : "?", id));
            gj_set_str(d, "pci_link", "aHW_Device");
        }
        else
            gj_set(d, "pci_link", gj_null());
    }

#if GI_HAVE_DISPLAY_CLASS
    if (haveDisplay)
    {
        gj *disps = gj_set_arr(d, "displays");
        struct List *dl = NULL;
        OOP_Object *def = NULL;
        OOP_GetAttr(o, aHidd_Gfx_DisplayList, (IPTR *)&dl);
        if (dl)
        {
            struct Node *n;
            int guard = 0;
            for (n = dl->lh_Head; n->ln_Succ && guard < 16; n = n->ln_Succ, guard++)
                add_display(disps, (OOP_Object *)n);
        }
        else
        {
            OOP_GetAttr(o, aHidd_Gfx_DisplayDefault, (IPTR *)&def);
            if (def)
                add_display(disps, def);
        }
    }
#endif

#if !GI_HAVE_DISPLAY_CLASS
    if (!c->light)
        gi_collect_mode_list(o, d, "graphics driver (GetMode, NextModeID)");
#endif

    /* Sensors it publishes */
    {
        gj *exp = gj_set_arr(d, "exposes");
        if (related(c, o, vHidd_Relation_Exposes, &m))
            for (k = 0; k < m.nfound; k++)
                gj_push(exp, gj_strf("%p", (void *)m.found[k]));  /* resolved below */
    }
}

/* Replace object pointers in "exposes" with sensor ids, now that all
   sensors are known; a pointer that is no sensor is dropped */
static void resolve_exposes(struct gi_coll *c)
{
    int i;
    for (i = 0; i < c->ndrivers; i++)
    {
        gj *exp = gj_get(c->drivers[i].node, "exposes"), *e;
        for (e = exp ? exp->first : NULL; e; e = e->next)
        {
            void *p = NULL;
            int k;
            if (!e->s || sscanf(e->s, "%p", &p) != 1)
                continue;
            for (k = 0; k < c->nsensors; k++)
            {
                if (c->sensors[k].object == p)
                {
                    free(e->s);
                    e->s = strdup(c->sensors[k].id);
                    gj_push(gj_get(c->sensors[k].node, "exposed_by"), gj_str(c->drivers[i].id));
                    break;
                }
            }
            if (k == c->nsensors)
            {
                free(e->s);
                e->s = strdup("(not a sensor)");
            }
        }
    }
}

void gi_collect_hw(struct gi_coll *c)
{
    gj *drivers = gj_set_arr(c->report, "drivers");
    gj *sens = gj_set_obj(c->report, "sensors");
    gj *slist;
    struct hwwalk *w;
    OOP_Object *root;
    int i;

    obtain_bases();
    light_walk = c->light;
    if (!haveHidd || !haveHW || !(root = OOP_NewObject(NULL, (CONST_STRPTR)CLID_HW_Root, NULL)))
    {
        gj_set_str(sens, "status", "unavailable");
        gj_set_str(sens, "reason", "no hardware tree (hw.root) in this system");
        c->step_status = "unavailable";
        return;
    }
    if (!(w = calloc(1, sizeof(*w))))
    {
        c->step_status = "error";
        snprintf(c->step_note, sizeof(c->step_note), "out of memory");
        return;
    }
    w->c = c;
    walk(w, root);

    for (i = 0; i < w->nobjs; i++)
        if (haveGfx && is_a(w->objs[i], CLID_Hidd_Gfx))
            add_driver(c, drivers, w->objs[i]);

    if (!haveTelemetry)
    {
        gj_set_str(sens, "status", "unavailable");
        gj_set_str(sens, "reason", "telemetry.hidd is not in this system");
    }
    else
    {
        gj_set_str(sens, "status", "ok");
        gj_set_str(sens, "association_method", c->relations ?
                   "relations declared by the providers (hiddclass 1.3+)" :
                   "none: this system has no object relations, sensors cannot be tied to a device");
        slist = gj_set_arr(sens, "objects");
        for (i = 0; i < w->nobjs; i++)
            if (is_a(w->objs[i], CLID_Hidd_Telemetry))
                add_sensor(c, slist, w->objs[i]);
        /* Sensors a driver exposes but which are not in the tree */
        for (i = 0; i < c->ndrivers; i++)
        {
            struct relmsg m;
            int k;
            if (related(c, c->drivers[i].object, vHidd_Relation_Exposes, &m))
                for (k = 0; k < m.nfound; k++)
                    if (is_a(m.found[k], CLID_Hidd_Telemetry))
                        add_sensor(c, slist, m.found[k]);
        }
        for (i = 0; i < c->nsensors; i++)
            if (!gj_get(c->sensors[i].node, "exposed_by"))
                gj_set_arr(c->sensors[i].node, "exposed_by");
        resolve_exposes(c);
    }

    gj_set_int(sens, "object_count", c->nsensors);
    snprintf(c->step_note, sizeof(c->step_note), "%d objects in the tree, %d graphics drivers, %d sensor objects",
             w->nobjs, c->ndrivers, c->nsensors);

    /* A VirGL provider of counters is a telemetry object of the virgl
       driver; it is reported under virgl too */
    for (i = 0; i < c->nsensors; i++)
    {
        const char *hw = gj_get_s(c->sensors[i].node, "hardware_name");
        const char *nm = gj_get_s(c->sensors[i].node, "name");
        if ((nm && !strcmp(nm, "virgl.hidd")) || (hw && strstr(hw, "VirGL")))
        {
            gj *vg = gj_get(c->report, "virgl");
            if (vg && !gj_get(vg, "provider"))
            {
                gj *p = gj_set_obj(vg, "provider");
                gj_set_str(p, "sensor", c->sensors[i].id);
                gj_set_str(p, "source", "virgl.hidd telemetry object");
            }
        }
    }
    free(w);
}

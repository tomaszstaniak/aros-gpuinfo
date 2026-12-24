/*
 * GPUInfo: the reading processes of the monitoring.
 *
 * Every call into a driver happens here, in GPUInfo started a second time
 * (GPUInfo MONWORKER=<address>), never in the process that measures, draws
 * or writes. One process reads the graphics cards (PCI Express link, video
 * memory, frame counter), another the telemetry objects, so a sensor that
 * never answers stops neither the others nor the program: it costs one
 * waiting process with its own code, which GPUInfo may leave behind.
 *
 * The PCI devices are looked up once. Before each reading only the
 * hardware tree is walked (a list in memory), because a telemetry object
 * may have been removed since; what is not in the tree is not called.
 */
#include "mon_aros.h"
#include "collect.h"
#include "gpuinfo.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_OBJS 128
#define SEEN 88          /* card/driver/object, short enough for a channel's key */

extern OOP_AttrBase HiddAttrBase, HWAttrBase, HiddPCIDeviceAttrBase, HiddTelemetryAB, HiddGfxAttrBase;
#if GI_HAVE_DISPLAY_CLASS
extern OOP_AttrBase HiddDisplayAttrBase;
#endif

static struct mon_share *S;
static int relations;

static mon_ticks now(void)
{
    if (S->tsc)
    {
        unsigned int lo, hi;
        __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
        return ((mon_ticks)hi << 32) | lo;
    }
    return mon_uptime_us();     /* what the client uses then, whatever this process would measure */
}

static void doing(const char *what, const char *more)
{
    ObtainSemaphore(&S->sem);
    snprintf(S->busy_with, sizeof(S->busy_with), "%s%s%s", what, more ? ", " : "", more ? more : "");
    ReleaseSemaphore(&S->sem);
}

/* The channel with this key, made when new; the semaphore is held */
static struct mon_chan *channel(const char *key)
{
    int i;
    for (i = 0; i < S->nchan; i++)
        if (!strcmp(S->chan[i].key, key))
            return &S->chan[i];
    if (S->nchan >= MON_MAX_CHAN)
        return NULL;
    memset(&S->chan[S->nchan], 0, sizeof(S->chan[0]));
    snprintf(S->chan[S->nchan].key, sizeof(S->chan[0].key), "%s", key);
    S->chan[S->nchan].limit = -1;
    return &S->chan[S->nchan++];
}

static void publish(const char *key, const char *card, const char *label, const char *source, int role, int unit,
                    int flags, int status, long long value, long long limit, const char *reason)
{
    struct mon_chan *c;
    mon_ticks t = now();
    ObtainSemaphore(&S->sem);
    if ((c = channel(key)))
    {
        snprintf(c->card, sizeof(c->card), "%s", card);
        snprintf(c->label, sizeof(c->label), "%s", label);
        snprintf(c->source, sizeof(c->source), "%s", source);
        snprintf(c->reason, sizeof(c->reason), "%s", reason ? reason : "");
        c->role = role;
        c->unit = unit;
        c->flags = flags;
        c->status = status;
        c->value = value;
        c->limit = limit;
        c->at = t;
    }
    ReleaseSemaphore(&S->sem);
}

static void address_of(OOP_Object *dev, char *buf, size_t len)
{
    IPTR b = 0, d = 0, f = 0;
    OOP_GetAttr(dev, aHidd_PCIDevice_Bus, &b);
    OOP_GetAttr(dev, aHidd_PCIDevice_Dev, &d);
    OOP_GetAttr(dev, aHidd_PCIDevice_Sub, &f);
    snprintf(buf, len, "%02lx:%02lx.%lx", (unsigned long)b, (unsigned long)d, (unsigned long)f);
}

/*** Graphics cards *********************************************************/

static struct
{
    OOP_Object *dev;
    unsigned cap;
    char addr[24];
} cards[MON_MAX_CARDS];
static int ncards;

AROS_UFH3S(void, find_cards, AROS_UFHA(struct Hook *, h, A0), AROS_UFHA(OOP_Object *, dev, A2), AROS_UFHA(APTR, m, A1))
{
    AROS_USERFUNC_INIT
    IPTR cls = 0, cap = 0, v = 0, p = 0;
    (void)h; (void)m;
    OOP_GetAttr(dev, aHidd_PCIDevice_Class, &cls);
    if (cls != 0x03 || ncards >= MON_MAX_CARDS)
        return;
    OOP_GetAttr(dev, aHidd_PCIDevice_CapabilityPCIE, &cap);
    OOP_GetAttr(dev, aHidd_PCIDevice_VendorID, &v);
    OOP_GetAttr(dev, aHidd_PCIDevice_ProductID, &p);
    cards[ncards].dev = dev;
    cards[ncards].cap = (unsigned)(cap & 0xffff);
    address_of(dev, cards[ncards].addr, sizeof(cards[0].addr));
    ObtainSemaphore(&S->sem);
    snprintf(S->cards[ncards].addr, sizeof(S->cards[0].addr), "%s", cards[ncards].addr);
    snprintf(S->cards[ncards].ids, sizeof(S->cards[0].ids), "%04lx:%04lx", (unsigned long)v, (unsigned long)p);
    S->ncards = ncards + 1;
    ReleaseSemaphore(&S->sem);
    ncards++;
    AROS_USERFUNC_EXIT
}

static void cards_start(void)
{
    struct Hook hook;
    OOP_Object *pci;
    if (!gi_gfx_bases() || !HiddPCIDeviceAttrBase || !(pci = OOP_NewObject(NULL, (CONST_STRPTR)CLID_Hidd_PCI, NULL)))
        return;
    memset(&hook, 0, sizeof(hook));
    hook.h_Entry = (HOOKFUNC)(APTR)find_cards;
    HIDD_PCI_EnumDevices(pci, &hook, NULL);
    OOP_DisposeObject(pci);
}

static void read_links(void)
{
    int i;
    for (i = 0; i < ncards; i++)
    {
        char kg[80], kw[80];
        int speed = 0, width = 0;
        snprintf(kg, sizeof(kg), "%s/pcie/generation", cards[i].addr);
        snprintf(kw, sizeof(kw), "%s/pcie/width", cards[i].addr);
        if (cards[i].cap >= 0x40 && cards[i].cap <= 0xec && !(cards[i].cap & 3))
            /* Link Status is the upper word at 0x10; a read changes nothing */
            gi_pcie_link_fields((unsigned long)(HIDD_PCIDevice_ReadConfigLong(cards[i].dev, (UWORD)(cards[i].cap + 0x10))
                                                >> 16), &speed, &width);
        if (gi_pcie_generation(speed) && gi_pcie_width_valid(width))
        {
            publish(kg, cards[i].addr, "PCI Express generation", "PCI config, Link Status", MON_R_PCIE_GEN,
                    MON_U_PCIE_GEN, 0, MON_OK, speed, -1, NULL);
            publish(kw, cards[i].addr, "PCI Express width", "PCI config, Link Status", MON_R_PCIE_WIDTH, MON_U_LANES, 0,
                    MON_OK, width, -1, NULL);
        }
        else
        {
            const char *why = cards[i].cap ? "the link status is not valid" : "not a PCI Express device";
            publish(kg, cards[i].addr, "PCI Express generation", "PCI config", MON_R_PCIE_GEN, MON_U_PCIE_GEN, 0,
                    MON_UNAVAILABLE, 0, -1, why);
            publish(kw, cards[i].addr, "PCI Express width", "PCI config", MON_R_PCIE_WIDTH, MON_U_LANES, 0,
                    MON_UNAVAILABLE, 0, -1, why);
        }
    }
}

/* The card a driver declares: a relation, else aHW_Device; "?" without */
static void card_of_driver(OOP_Object *o, char *buf, size_t len)
{
    OOP_Object *f[4], *dev = NULL;
    int n = gi_related(relations, o, vHidd_Relation_Device, f, 4), i;
    snprintf(buf, len, "?");
    for (i = 0; i < n; i++)
        if (gi_is_a(f[i], CLID_Hidd_PCIDevice))
        {
            address_of(f[i], buf, len);
            return;
        }
    if (!n && HWAttrBase)
    {
        OOP_GetAttr(o, aHW_Device, (IPTR *)&dev);
        if (dev && gi_is_a(dev, CLID_Hidd_PCIDevice))
            address_of(dev, buf, len);
    }
}

static void read_memory(OOP_Object *o, const char *card, const char *name, int nth)
{
    struct TagItem tags[] =
    {
        { tHidd_Gfx_MemTotal, ~0 },
        { tHidd_Gfx_MemFree,  ~0 },
        { tHidd_Gfx_MemClock, ~0 },
        { tHidd_Gfx_MemAddressableTotal, ~0 },
        { TAG_DONE, 0 }
    };
    char key[128], src[72];
    IPTR total, avail;
    OOP_GetAttr(o, aHidd_Gfx_MemoryAttribs, (IPTR *)tags);
    total = tags[0].ti_Data;
    avail = tags[1].ti_Data;
    if (total == (IPTR)~0 || !total)
        return;                 /* the session says that nobody reports it */
    snprintf(src, sizeof(src), "%s, video memory", name);
    if (gi_memory_is_screen(name, total, avail, tags[3].ti_Data))
    {
        snprintf(key, sizeof(key), "%s/%s#%d/vram/used", card, name, nth);
        publish(key, card, "Video memory used", src, MON_R_VRAM_USED, MON_U_BYTES, 0, MON_UNAVAILABLE, 0, -1,
                GI_NO_VIDEO_MEMORY);
        return;
    }
    if (avail == (IPTR)~0 || avail > total)
    {
        snprintf(key, sizeof(key), "%s/%s#%d/vram/used", card, name, nth);
        publish(key, card, "Video memory used", src, MON_R_VRAM_USED, MON_U_BYTES, 0, MON_UNAVAILABLE, 0, -1,
                "the driver reports the size but not what is free");
        return;
    }
    snprintf(key, sizeof(key), "%s/%s#%d/vram/used", card, name, nth);
    publish(key, card, "Video memory used", src, MON_R_VRAM_USED, MON_U_BYTES, 0, MON_OK, (long long)(total - avail),
            (long long)total, NULL);
    snprintf(key, sizeof(key), "%s/%s#%d/vram/free", card, name, nth);
    publish(key, card, "Video memory free", src, MON_R_VRAM_FREE, MON_U_BYTES, 0, MON_OK, (long long)avail,
            (long long)total, NULL);
    if (tags[2].ti_Data != (IPTR)~0 && tags[2].ti_Data)
    {
        snprintf(key, sizeof(key), "%s/%s#%d/vram/clock", card, name, nth);
        publish(key, card, "Memory clock", src, MON_R_MEMCLOCK, MON_U_HZ, 0, MON_OK, (long long)tags[2].ti_Data, -1,
                NULL);
    }
}

#if GI_HAVE_DISPLAY_CLASS
static void read_frames(OOP_Object *o, const char *card, const char *name, int nth)
{
    struct List *dl = NULL;
    OOP_Object *disp[4];
    int n = 0, i;
    if (!HiddDisplayAttrBase)
        return;
    OOP_GetAttr(o, aHidd_Gfx_DisplayList, (IPTR *)&dl);
    if (dl)
    {
        struct Node *x;
        for (x = dl->lh_Head; x->ln_Succ && n < 4; x = x->ln_Succ)
            disp[n++] = (OOP_Object *)x;
    }
    else
    {
        disp[0] = NULL;
        OOP_GetAttr(o, aHidd_Gfx_DisplayDefault, (IPTR *)&disp[0]);
        n = disp[0] != NULL;
    }
    for (i = 0; i < n; i++)
    {
        IPTR v = 0;
        char key[128], label[64];
        OOP_GetAttr(disp[i], aHidd_Display_VBlankCount, &v);
        if (!v)
            continue;           /* 0: the driver does not count */
        snprintf(key, sizeof(key), "%s/%s#%d/vblank/%d", card, name, nth, i);
        snprintf(label, sizeof(label), n > 1 ? "Frames shown, display %d" : "Frames shown", i + 1);
        publish(key, card, label, "driver's frame counter, difference over time", MON_R_VBLANK, MON_U_HZ, MON_CH_RATE,
                MON_OK, (long long)v, -1, NULL);
    }
}
#endif

static int same_before(char (*names)[SEEN], int n, const char *name)
{
    int i, k = 0;
    for (i = 0; i < n; i++)
        k += !strcmp(names[i], name);
    return k;
}

static void read_cards(void)
{
    OOP_Object *objs[MAX_OBJS];
    static char seen[MAX_OBJS][SEEN];
    int n, i, nseen = 0;
    doing("PCI Express link", NULL);
    read_links();
    n = gi_hw_objects(objs, MAX_OBJS);
    for (i = 0; i < n; i++)
    {
        IPTR nm = 0;
        char name[48], card[24];
        int nth;
        if (!gi_is_a(objs[i], CLID_Hidd_Gfx))
            continue;
        OOP_GetAttr(objs[i], aHidd_Name, &nm);
        gi_copy_str(name, sizeof(name), nm ? (const char *)nm : "graphics driver");
        card_of_driver(objs[i], card, sizeof(card));
        snprintf(seen[nseen], sizeof(seen[0]), "%s/%s", card, name);
        nth = same_before(seen, nseen, seen[nseen]);
        nseen++;
        doing(name, "video memory");
        read_memory(objs[i], card, name, nth);
#if GI_HAVE_DISPLAY_CLASS
        doing(name, "frame counter");
        read_frames(objs[i], card, name, nth);
#endif
    }
}

/*** Telemetry **************************************************************/

static void read_entry(OOP_Object *o, ULONG i, const char *base, const char *card, const char *name, const char *hw)
{
    CONST_STRPTR eid = NULL;
    ULONG units = 0;
    LONG vmax = 0, value = 0;
    struct TagItem tags[] =
    {
        { tHidd_Telemetry_EntryID,    (IPTR)&eid   },
        { tHidd_Telemetry_EntryUnits, (IPTR)&units },
        { tHidd_Telemetry_EntryMax,   (IPTR)&vmax  },
        { tHidd_Telemetry_EntryValue, (IPTR)&value },
        { TAG_DONE, 0 }
    };
    char key[128], id[48], label[64], src[72];
    static char skip[MON_MAX_CHAN * 2][100];    /* limits, read once */
    static int nskip;
    int k, role, virgl = !strcmp(name, "virgl.hidd") || strstr(hw, "VirGL") != NULL;

    snprintf(key, sizeof(key), "%s/%lu", base, (unsigned long)i);
    for (k = 0; k < nskip; k++)
        if (!strncmp(skip[k], key, sizeof(skip[0]) - 1))
            return;
    if (!HIDD_Telemetry_GetEntryAttribs(o, i, tags))
    {
        struct mon_chan *c;
        ObtainSemaphore(&S->sem);
        for (k = 0; k < S->nchan; k++)
        {
            c = &S->chan[k];
            if (!strncmp(c->key, key, strlen(key)) && c->key[strlen(key)] == '/')
            {
                c->status = MON_STALE;
                snprintf(c->reason, sizeof(c->reason), "the driver gave no value");
            }
        }
        ReleaseSemaphore(&S->sem);
        return;
    }
    gi_copy_str(id, sizeof(id), eid ? (const char *)eid : "?");
    if (!strcmp(gi_entry_kind(id), "threshold"))
    {
        if (nskip < (int)(sizeof(skip) / sizeof(skip[0])))
            snprintf(skip[nskip++], sizeof(skip[0]), "%.99s", key);
        return;
    }
    role = virgl ? MON_R_COUNTER : mon_role_of(hw, id, (int)units);
    mon_label_of(role, hw, id, label, sizeof(label));
    snprintf(src, sizeof(src), "%.34s, %.34s", name, hw);
    snprintf(key, sizeof(key), "%.88s/%lu/%.24s", base, (unsigned long)i, id);
    publish(key, card, label, src, role, (int)units, virgl && mon_counter_kind(id) ? MON_CH_COUNTER : 0, MON_OK, value,
            vmax > 0 ? vmax : -1, NULL);
}

static void read_sensors(void)
{
    OOP_Object *objs[MAX_OBJS], *f[4];
    static char seen[MAX_OBJS][SEEN];
    static char present[MAX_OBJS][120];
    int n, i, k, nseen = 0;

    doing("hardware tree", NULL);
    n = gi_hw_objects(objs, MAX_OBJS);
    if (n > 0 && !HiddTelemetryAB)
        n = 0;
    /* objects a driver exposes without adding them to the tree */
    for (i = 0; i < n && n < MAX_OBJS; i++)
    {
        int m, j;
        if (!gi_is_a(objs[i], CLID_Hidd_Gfx))
            continue;
        m = gi_related(relations, objs[i], vHidd_Relation_Exposes, f, 4);
        for (k = 0; k < m && n < MAX_OBJS; k++)
        {
            for (j = 0; j < n && objs[j] != f[k]; j++)
                ;
            if (j == n)
                objs[n++] = f[k];
        }
    }
    for (i = 0; i < n; i++)
    {
        IPTR nm = 0, hn = 0, count = 0;
        char name[40], hw[40], card[24];
        ULONG e;
        if (!gi_is_a(objs[i], CLID_Hidd_Telemetry))
            continue;
        OOP_GetAttr(objs[i], aHidd_Name, &nm);
        OOP_GetAttr(objs[i], aHidd_HardwareName, &hn);
        gi_copy_str(name, sizeof(name), nm ? (const char *)nm : gi_class_name(objs[i]));
        gi_copy_str(hw, sizeof(hw), hn ? (const char *)hn : "");
        snprintf(card, sizeof(card), "?");
        k = gi_related(relations, objs[i], vHidd_Relation_Monitors, f, 4);
        while (k-- > 0)
            if (gi_is_a(f[k], CLID_Hidd_PCIDevice))
                address_of(f[k], card, sizeof(card));
        /* who it is: card, driver, object name, and which of equal ones */
        snprintf(seen[nseen], sizeof(seen[0]), "%.23s/%.28s/%.28s", card, name, hw);
        snprintf(present[nseen], sizeof(present[0]), "%s#%d", seen[nseen], same_before(seen, nseen, seen[nseen]));
        doing(name, hw);
        OOP_GetAttr(objs[i], aHidd_Telemetry_EntryCount, &count);
        for (e = 0; e < count && e < 64; e++)
            read_entry(objs[i], e, present[nseen], card, name, hw);
        nseen++;
    }
    /* what was there and no longer is */
    ObtainSemaphore(&S->sem);
    for (k = 0; k < S->nchan; k++)
    {
        for (i = 0; i < nseen; i++)
            if (!strncmp(S->chan[k].key, present[i], strlen(present[i])) && S->chan[k].key[strlen(present[i])] == '/')
                break;
        if (i == nseen)
        {
            S->chan[k].status = MON_LOST;
            snprintf(S->chan[k].reason, sizeof(S->chan[k].reason), "the sensor is no longer in the system");
        }
    }
    ReleaseSemaphore(&S->sem);
}

/*** The process ************************************************************/

int mon_worker_main(const char *address)
{
    unsigned long long a = 0;
    BYTE sig;
    UWORD rev = 0;
    ULONG ver;
    int orphan;

    /* the address comes from the GPUInfo that started this one */
    if (sscanf(address, "%llx", &a) != 1 || (a & 7) || !TypeOfMem((APTR)(IPTR)a))
        return RETURN_FAIL;
    S = (struct mon_share *)(IPTR)a;
    if (S->magic != MON_SHARE_MAGIC || S->self != S)
        return RETURN_FAIL;
    if (!S->tsc)
    {
        char err[80];
        mon_clock_init(err, sizeof(err));
    }
    sig = AllocSignal(-1);
    ver = gi_resident_version("hiddclass.hidd", &rev);
    relations = ver > 1 || (ver == 1 && rev >= 3);
    gi_gfx_bases();
    if (S->kind == MON_KIND_CARD)
        cards_start();
    S->worker_sig = sig >= 0 ? 1UL << sig : SIGBREAKF_CTRL_F;
    Forbid();
    S->worker = FindTask(NULL);
    Permit();

    for (;;)
    {
        while (!S->quit && S->answered != S->asked)
        {
            ULONG no = S->asked;
            mon_ticks t0 = now();
            double ms;
            S->started = t0;
            if (S->kind == MON_KIND_CARD)
                read_cards();
            else
                read_sensors();
            ms = (double)(now() - t0) / S->per_us / 1000;
            ObtainSemaphore(&S->sem);
            S->read_ms = ms;
            if (ms > S->read_ms_max)
                S->read_ms_max = ms;
            S->busy_with[0] = 0;
            ReleaseSemaphore(&S->sem);
            S->answered = no;
            Forbid();
            if (!S->client_gone && S->client)
                Signal(S->client, S->client_sig);
            Permit();
        }
        /* A new session may take this process over until worker_gone is set:
           the last look at quit and the end are one step */
        Forbid();
        if (S->quit)
            break;
        Permit();
        Wait(S->worker_sig);
    }
    /* Still under Forbid. The last of the two frees the share */
    S->worker = NULL;
    S->worker_gone = 1;
    orphan = S->client_gone;
    if (!orphan && S->client)
        Signal(S->client, S->client_sig);
    Permit();
    if (orphan)
        FreeVec(S);
    return RETURN_OK;
}

/*
 * GPUInfo: PCI Express link, interrupts, BARs and Resizable BAR of a device.
 *
 * Only reads of the configuration space through pci.hidd: no writes, no
 * BAR sizing, no ROM enabling, no access to the device's memory. Offsets
 * come from pci.hidd's capability attributes; the extended space (0x100 and
 * up) is read only when pci.hidd says the device has it.
 */
#include "platform.h"
#include "collect.h"
#include "gpuinfo.h"

#include <stdio.h>
#include <string.h>

/* PCI Express capability registers (offsets from the capability) */
#define PCIE_FLAGS      0x02
#define PCIE_LINKCAP    0x0c
#define PCIE_LINKCTL    0x10
#define PCIE_LINKSTA    0x12
#define PCIE_LINKCAP2   0x2c

/* Extended capability IDs */
#define ECAP_REBAR      0x0015

static UWORD cfg_word(OOP_Object *dev, UWORD reg)
{
    return HIDD_PCIDevice_ReadConfigWord(dev, reg);
}

static ULONG cfg_long(OOP_Object *dev, UWORD reg)
{
    return HIDD_PCIDevice_ReadConfigLong(dev, reg);
}

static UWORD cap_offset(OOP_Object *dev, OOP_AttrID attr)
{
    IPTR v = 0;
    OOP_GetAttr(dev, attr, &v);
    /* a standard capability lies in 0x40..0xfc, dword aligned */
    return (v >= 0x40 && v <= 0xfc && !(v & 3)) ? (UWORD)v : 0;
}

/* The link of one device: its capability register fields */
static int read_link(OOP_Object *dev, gj *o)
{
    UWORD cap = cap_offset(dev, aHidd_PCIDevice_CapabilityPCIE), flags, sta, ctl;
    ULONG lcap, lcap2 = 0;
    int ms, mw, cs, cw, version, type;
    if (!cap)
        return 0;
    flags = cfg_word(dev, cap + PCIE_FLAGS);
    lcap = cfg_long(dev, cap + PCIE_LINKCAP);
    ctl = cfg_word(dev, cap + PCIE_LINKCTL);
    sta = cfg_word(dev, cap + PCIE_LINKSTA);
    version = flags & 0xf;
    type = (flags >> 4) & 0xf;
    if (version >= 2)
        lcap2 = cfg_long(dev, cap + PCIE_LINKCAP2);
    if (flags == 0xffff && lcap == 0xffffffffu)
    {
        gj_set_str(o, "status", "unreadable");
        gj_set_str(o, "reason", "the configuration space returned all ones");
        return 1;
    }
    gj_set_str(o, "status", "ok");
    gj_set(o, "capability_offset", gj_strf("0x%02x", cap));
    gj_set_int(o, "capability_version", version);
    gj_set_str(o, "port_type", gi_pcie_port_type(type));
    gj_set(o, "link_capabilities", gj_strf("0x%08lx", (unsigned long)lcap));
    gj_set(o, "link_control", gj_strf("0x%04x", ctl));
    gj_set(o, "link_status", gj_strf("0x%04x", sta));
    gi_pcie_link_fields(lcap, &ms, &mw);
    gi_pcie_link_fields(sta, &cs, &cw);
    gj_set_int(o, "max_speed", ms);
    gj_set_int(o, "max_width", mw);
    gj_set_int(o, "current_speed", cs);
    gj_set_int(o, "current_width", cw);
    if (gi_pcie_gts(ms))
        gj_set_str(o, "max_gts", gi_pcie_gts(ms));
    if (gi_pcie_gts(cs))
        gj_set_str(o, "current_gts", gi_pcie_gts(cs));
    if (version >= 2 && lcap2)
    {
        gj *sv = gj_set_arr(o, "supported_gts");
        int b;
        gj_set(o, "link_capabilities2", gj_strf("0x%08lx", (unsigned long)lcap2));
        for (b = 1; b <= 6; b++)
            if (lcap2 & (1ul << b))
                gj_push(sv, gj_str(gi_pcie_gts(b)));
    }
    {
        static const char *const aspm[] = { "off", "L0s", "L1", "L0s and L1" };
        gj_set_str(o, "aspm", aspm[ctl & 3]);
    }
    gj_set_bool(o, "link_training", (sta & 0x0800) != 0);
    return 1;
}

static void read_msi(OOP_Object *dev, gj *e)
{
    UWORD cap = cap_offset(dev, aHidd_PCIDevice_CapabilityMSI);
    UWORD capx = cap_offset(dev, aHidd_PCIDevice_CapabilityMSIX);
    gj *m = gj_set_obj(e, "msi"), *x = gj_set_obj(e, "msix");
    IPTR cnt = 0;
    gj_set_bool(m, "present", cap != 0);
    if (cap)
    {
        UWORD c = cfg_word(dev, cap + 2);
        gj_set_bool(m, "enabled", c & 1);
        gj_set_int(m, "vectors_capable", 1 << ((c >> 1) & 7));
        gj_set_int(m, "vectors_enabled", 1 << ((c >> 4) & 7));
        gj_set_bool(m, "address_64bit", (c & 0x80) != 0);
        OOP_GetAttr(dev, aHidd_PCIDevice_MSICount, &cnt);
        gj_set_int(m, "configured_by_system", (long long)cnt);
    }
    gj_set_bool(x, "present", capx != 0);
    if (capx)
    {
        UWORD c = cfg_word(dev, capx + 2);
        gj_set_bool(x, "enabled", (c & 0x8000) != 0);
        gj_set_bool(x, "function_masked", (c & 0x4000) != 0);
        gj_set_int(x, "table_size", (c & 0x7ff) + 1);
    }
}

/* Resizable BAR in the extended space */
static void read_rebar(OOP_Object *dev, gj *e)
{
    gj *rb = gj_set_obj(e, "resizable_bar");
    UWORD off = 0x100;
    int guard;
    if (!HIDD_PCIDevice_HasExtendedConfig(dev))
    {
        gj_set_str(rb, "status", "unknown: no access to the extended configuration space");
        return;
    }
    for (guard = 0; guard < 64 && off >= 0x100 && off <= 0xffc && !(off & 3); guard++)
    {
        ULONG h = cfg_long(dev, off);
        if (h == 0 || h == 0xffffffffu)
            break;
        if ((h & 0xffff) == ECAP_REBAR)
        {
            ULONG ctl0 = cfg_long(dev, off + 8);
            int n = (ctl0 >> 5) & 7, i;
            gj *bars = gj_set_arr(rb, "bars");
            gj_set_str(rb, "status", "ok");
            gj_set(rb, "capability_offset", gj_strf("0x%03x", off));
            if (n < 1 || n > 6)
                n = 1;
            for (i = 0; i < n; i++)
            {
                ULONG capr = cfg_long(dev, off + 4 + i * 8), ctl = cfg_long(dev, off + 8 + i * 8);
                gj *b = gj_push(bars, gj_obj()), *sup = gj_set_arr(b, "supported_sizes");
                int k;
                gj_set_int(b, "index", ctl & 7);
                gj_set_int(b, "current_size", 1048576LL << ((ctl >> 8) & 0x3f));
                gj_set(b, "capability", gj_strf("0x%08lx", (unsigned long)capr));
                gj_set(b, "control", gj_strf("0x%08lx", (unsigned long)ctl));
                /* bit 4 + k: 2^k MiB, k = 0 (1 MiB) .. 27 (128 TiB) */
                for (k = 0; k < 28; k++)
                    if (capr & (1ul << (4 + k)))
                        gj_push(sup, gj_int(1048576LL << k));
            }
            return;
        }
        off = (UWORD)((h >> 20) & 0xffc);
        if (!off)
            break;
    }
    gj_set_str(rb, "status", "not present");
}

void gi_pci_details(OOP_Object *dev, gj *e)
{
    IPTR v = 0;
    gj *bars = gj_get(e, "bars"), *b;
    unsigned vend = 0, prod = 0;
    const char *virt;

    /* Bus addresses and widths of the BARs listed already */
    for (b = bars ? bars->first : NULL; b; b = b->next)
    {
        long long idx = 0;
        IPTR base = 0, type = 0;
        gj_get_i(b, "index", &idx);
        OOP_GetAttr(dev, aHidd_PCIDevice_Base0 + idx * 3, &base);
        OOP_GetAttr(dev, aHidd_PCIDevice_Type0 + idx * 3, &type);
        gj_set(b, "bus_address", gj_strf("0x%llx", (unsigned long long)base));
        if (!(type & 1))
        {
            ULONG raw = cfg_long(dev, (UWORD)(0x10 + idx * 4));
            gj_set_bool(b, "address_64bit", ((raw >> 1) & 3) == 2);
        }
    }
    OOP_GetAttr(dev, aHidd_PCIDevice_RomSize, &v);
    if (v)
        gj_set_int(e, "rom_size", (long long)v);

    {
        gj *p = gj_set_obj(e, "pcie");
        if (!read_link(dev, p))
            gj_set_str(p, "status", "absent");
    }
    read_msi(dev, e);
    if (gj_is_true(gj_get(e, "pci_express")))
        read_rebar(dev, e);

    sscanf(gj_get_s(e, "vendor_id") ? gj_get_s(e, "vendor_id") : "0", "%x", &vend);
    sscanf(gj_get_s(e, "product_id") ? gj_get_s(e, "product_id") : "0", "%x", &prod);
    virt = gi_virtual_device(vend, prod);
    gj_set_str(e, "kind", virt ? "virtual" : "physical");
    if (virt)
        gj_set_str(e, "kind_basis", virt);
}

/* The port above the device, for what limits its link */
void gi_pci_upstream(OOP_Object *bridge, gj *pcie)
{
    gj *u = gj_set_obj(pcie, "upstream");
    IPTR bus = 0, d = 0, fn = 0;
    OOP_GetAttr(bridge, aHidd_PCIDevice_Bus, &bus);
    OOP_GetAttr(bridge, aHidd_PCIDevice_Dev, &d);
    OOP_GetAttr(bridge, aHidd_PCIDevice_Sub, &fn);
    gj_set(u, "address", gj_strf("%02lx:%02lx.%lx", (unsigned long)bus, (unsigned long)d, (unsigned long)fn));
    if (!read_link(bridge, u))
        gj_set_str(u, "status", "not a PCI Express port");
}

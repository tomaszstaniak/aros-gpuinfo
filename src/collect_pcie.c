/*
 * GPUInfo: PCI Express link, interrupts, BARs and Resizable BAR of a device.
 *
 * Only reads of the configuration space through pci.hidd: no writes, no
 * BAR sizing, no ROM enabling, no access to the device's memory. Offsets
 * come from pci.hidd's capability attributes; the extended space (0x100 and
 * up) is read only when pci.hidd says the device has it. The decoding and
 * its bounds checks are in pciconf.c.
 */
#include "platform.h"
#include "collect.h"
#include "gpuinfo.h"

#include <stdio.h>
#include <string.h>

static unsigned long cfg_read32(void *ud, unsigned off)
{
    return (unsigned long)HIDD_PCIDevice_ReadConfigLong((OOP_Object *)ud, (UWORD)off);
}

static ULONG cfg_long(OOP_Object *dev, UWORD reg)
{
    return HIDD_PCIDevice_ReadConfigLong(dev, reg);
}

/* pci.hidd's offset of a standard capability; range checks are pciconf.c's */
static unsigned cap_offset(OOP_Object *dev, OOP_AttrID attr)
{
    IPTR v = 0;
    OOP_GetAttr(dev, attr, &v);
    return (unsigned)(v & 0xffff);
}

/* Whether the extended space (0x100 and up) can be read. pci.hidd's
   HasExtendedConfig() method is implemented with a 16-bit BOOL result
   while it returns the device's ECAM address, so for every device whose
   address has its low 16 bits clear (device 0, function 0 on any bus: all
   cards behind PCI Express ports) it says no (up to pci.hidd 40.13; AROS
   PR 2816). The attribute carries the whole address; it is read where the
   SDK has it. */
static int cfg_extended(OOP_Object *dev, const char **source)
{
    *source = "HasExtendedConfig()";
    if (HIDD_PCIDevice_HasExtendedConfig(dev))
        return 1;
#ifdef aHidd_PCIDevice_ExtendedConfig
    {
        IPTR ecam = 0;
        OOP_GetAttr(dev, aHidd_PCIDevice_ExtendedConfig, &ecam);
        *source = "aHidd_PCIDevice_ExtendedConfig";
        if (ecam)
            return 1;
    }
#endif
    return 0;
}

static void cfg_of(OOP_Object *dev, struct gi_cfg *c, const char **source)
{
    const char *dummy;
    c->read32 = cfg_read32;
    c->ud = dev;
    c->extended = cfg_extended(dev, source ? source : &dummy);
}

void gi_pci_details(OOP_Object *dev, gj *e)
{
    IPTR v = 0;
    gj *bars = gj_get(e, "bars"), *b;
    unsigned vend = 0, prod = 0, svend = 0, sprod = 0;
    const char *basis = NULL;
    struct gi_cfg cfg;
    const char *ext_source = NULL;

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

    cfg_of(dev, &cfg, &ext_source);
    {
        gj *p = gj_set_obj(e, "pcie");
        if (!gi_pcie_read_link(&cfg, cap_offset(dev, aHidd_PCIDevice_CapabilityPCIE), p))
            gj_set_str(p, "status", "absent");
    }
    gi_pci_read_msi(&cfg, cap_offset(dev, aHidd_PCIDevice_CapabilityMSI),
                    cap_offset(dev, aHidd_PCIDevice_CapabilityMSIX), e);
    if (gj_is_true(gj_path(e, "msi.present")))
    {
        IPTR cnt = 0;
        OOP_GetAttr(dev, aHidd_PCIDevice_MSICount, &cnt);
        gj_set_int(gj_get(e, "msi"), "configured_by_system", (long long)cnt);
    }
    gi_pci_read_intx(&cfg, e);
    gj_set_bool(e, "extended_config", cfg.extended);
    gj_set_str(e, "extended_config_source", ext_source);
    if (gj_is_true(gj_get(e, "pci_express")))
        gi_pci_read_rebar(&cfg, e);

    sscanf(gj_get_s(e, "vendor_id") ? gj_get_s(e, "vendor_id") : "0", "%x", &vend);
    sscanf(gj_get_s(e, "product_id") ? gj_get_s(e, "product_id") : "0", "%x", &prod);
    sscanf(gj_get_s(e, "subsystem_vendor_id") ? gj_get_s(e, "subsystem_vendor_id") : "0", "%x", &svend);
    sscanf(gj_get_s(e, "subsystem_id") ? gj_get_s(e, "subsystem_id") : "0", "%x", &sprod);
    gj_set_str(e, "kind", gi_device_kind(vend, prod, svend, sprod, &basis));
    gj_set_str(e, "kind_basis", basis);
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
    {
        struct gi_cfg cfg;
        cfg_of(bridge, &cfg, NULL);
        if (!gi_pcie_read_link(&cfg, cap_offset(bridge, aHidd_PCIDevice_CapabilityPCIE), u))
        {
            gj_set_str(u, "status", "absent");
            gj_set_str(u, "reason", "not a PCI Express port");
        }
    }
}

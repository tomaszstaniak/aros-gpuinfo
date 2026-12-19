/*
 * GPUInfo: decoding of a device's PCI configuration space.
 *
 * Reads go through a callback, so the same code runs against pci.hidd on
 * AROS and against simulated registers in the host tests. Only reads, and
 * only of dwords that lie inside the space the device has: every structure
 * is checked against its end before any of its registers is read.
 *
 * Status values used in the report:
 *   ok           decoded
 *   absent       the device has no such capability
 *   unavailable  the system gives no access (no extended configuration space)
 *   unreadable   the registers returned all ones
 *   invalid      the registers contradict the specification; raw values kept
 */
#include "gpuinfo.h"

#include <stdio.h>
#include <string.h>

#define CFG_STD_END     0x100u
#define CFG_EXT_END     0x1000u

/* PCI Express capability registers (offsets from the capability) */
#define PCIE_FLAGS      0x02
#define PCIE_LINKCAP    0x0c
#define PCIE_LINKCTL    0x10
#define PCIE_LINKSTA    0x12
#define PCIE_LINKCAP2   0x2c
#define PCIE_V1_END     0x14    /* through Link Status */
#define PCIE_V2_END     0x30    /* through Link Capabilities 2 */

#define ECAP_REBAR      0x0015

static unsigned long rd32(const struct gi_cfg *c, unsigned off)
{
    return c->read32(c->ud, off & ~3u) & 0xffffffffUL;
}

static unsigned rd16(const struct gi_cfg *c, unsigned off)
{
    return (unsigned)((rd32(c, off) >> ((off & 2u) * 8u)) & 0xffffu);
}

/* A standard capability: dword aligned in 0x40..0xfc and, with its
   registers, inside the first 256 bytes */
static int std_cap_fits(unsigned cap, unsigned len)
{
    return cap >= 0x40 && cap <= 0xfc && !(cap & 3) && cap + len <= CFG_STD_END;
}

static void invalid(gj *o, const char *fmt, unsigned a, unsigned b)
{
    char why[160];
    snprintf(why, sizeof(why), fmt, a, b);
    gj_set_str(o, "status", "invalid");
    gj_set_str(o, "reason", why);
}

int gi_pcie_read_link(const struct gi_cfg *c, unsigned cap, gj *o)
{
    unsigned flags, sta, ctl, version, type;
    unsigned long lcap, lcap2 = 0;
    int ms, mw, cs, cw;

    if (!cap)
        return 0;
    if (!std_cap_fits(cap, PCIE_V1_END))
    {
        invalid(o, "the PCI Express capability at 0x%02x does not fit in the standard configuration space", cap, 0);
        return 1;
    }
    flags = rd16(c, cap + PCIE_FLAGS);
    lcap = rd32(c, cap + PCIE_LINKCAP);
    if (flags == 0xffff && lcap == 0xffffffffUL)
    {
        gj_set_str(o, "status", "unreadable");
        gj_set_str(o, "reason", "the configuration space returned all ones");
        return 1;
    }
    version = flags & 0xf;
    type = (flags >> 4) & 0xf;
    gj_set(o, "capability_offset", gj_strf("0x%02x", cap));
    gj_set_int(o, "capability_version", version);
    if (version < 1 || version > 2)
    {
        invalid(o, "capability version %u at 0x%02x; versions 1 and 2 are defined", version, cap);
        return 1;
    }
    if (version >= 2 && !std_cap_fits(cap, PCIE_V2_END))
    {
        invalid(o, "a version 2 PCI Express capability at 0x%02x would run past 0x%02x", cap, CFG_STD_END - 1);
        return 1;
    }
    ctl = rd16(c, cap + PCIE_LINKCTL);
    sta = rd16(c, cap + PCIE_LINKSTA);
    if (version >= 2)
        lcap2 = rd32(c, cap + PCIE_LINKCAP2);

    gj_set_str(o, "status", "ok");
    gj_set_str(o, "port_type", gi_pcie_port_type((int)type));
    gj_set(o, "link_capabilities", gj_strf("0x%08lx", lcap));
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
        gj_set(o, "link_capabilities2", gj_strf("0x%08lx", lcap2));
        for (b = 1; b <= 6; b++)
            if (lcap2 & (1UL << b))
                gj_push(sv, gj_str(gi_pcie_gts(b)));
    }
    {
        static const char *const aspm[] = { "off", "L0s", "L1", "L0s and L1" };
        gj_set_str(o, "aspm", aspm[ctl & 3]);
    }
    gj_set_bool(o, "link_training", (sta & 0x0800) != 0);
    return 1;
}

void gi_pci_read_msi(const struct gi_cfg *c, unsigned cap, unsigned capx, gj *e)
{
    gj *m = gj_set_obj(e, "msi"), *x = gj_set_obj(e, "msix");

    gj_set_bool(m, "present", cap != 0);
    if (cap && !std_cap_fits(cap, 4))
        invalid(m, "the MSI capability at 0x%02x does not fit in the standard configuration space", cap, 0);
    else if (cap)
    {
        unsigned v = rd16(c, cap + 2), mmc = (v >> 1) & 7, mme = (v >> 4) & 7;
        gj_set_bool(m, "enabled", v & 1);
        /* codes 6 and 7 are reserved: kept raw, no vector count */
        if (mmc <= 5)
            gj_set_int(m, "vectors_capable", 1 << mmc);
        else
            gj_set_int(m, "vectors_capable_code", mmc);
        if (mme <= 5)
            gj_set_int(m, "vectors_enabled", 1 << mme);
        else
            gj_set_int(m, "vectors_enabled_code", mme);
        gj_set_bool(m, "address_64bit", (v & 0x80) != 0);
    }
    gj_set_bool(x, "present", capx != 0);
    if (capx && !std_cap_fits(capx, 4))
        invalid(x, "the MSI-X capability at 0x%02x does not fit in the standard configuration space", capx, 0);
    else if (capx)
    {
        unsigned v = rd16(c, capx + 2);
        gj_set_bool(x, "enabled", (v & 0x8000) != 0);
        gj_set_bool(x, "function_masked", (v & 0x4000) != 0);
        gj_set_int(x, "table_size", (v & 0x7ff) + 1);
    }
}

void gi_pci_read_intx(const struct gi_cfg *c, gj *e)
{
    unsigned long cmd = rd32(c, 0x04), il = rd32(c, 0x3c);
    unsigned pin = (unsigned)((il >> 8) & 0xff), line = (unsigned)(il & 0xff);
    gj *o = gj_set_obj(e, "intx");
    if (cmd == 0xffffffffUL && il == 0xffffffffUL)
    {
        gj_set_str(o, "status", "unreadable");
        return;
    }
    gj_set_str(o, "status", "ok");
    gj_set_int(o, "pin_code", pin);
    if (pin >= 1 && pin <= 4)
    {
        char p[8];
        snprintf(p, sizeof(p), "INT%c", 'A' + pin - 1);
        gj_set_str(o, "pin", p);
    }
    else if (pin == 0)
        gj_set_str(o, "pin", "none");
    else
        invalid(o, "interrupt pin code %u; 0 to 4 are defined", pin, 0);
    gj_set_int(o, "line", line);
    /* Command bit 10: INTx disable; Status bit 3: an interrupt is pending */
    gj_set_bool(o, "disabled_by_command", (cmd & 0x400) != 0);
    gj_set_bool(o, "pending", (cmd & 0x80000UL) != 0);
}

/* Resizable BAR in the extended space: one structure per BAR the
   capability lists, each 8 bytes after a 4 byte header */
static void decode_rebar(const struct gi_cfg *c, unsigned off, gj *rb)
{
    unsigned long ctl0;
    unsigned n, i;
    gj *bars;

    gj_set(rb, "capability_offset", gj_strf("0x%03x", off));
    if (off + 12 > CFG_EXT_END)
    {
        invalid(rb, "the Resizable BAR capability at 0x%03x does not fit in the extended space", off, 0);
        return;
    }
    ctl0 = rd32(c, off + 8);
    n = (unsigned)((ctl0 >> 5) & 7);
    if (n < 1 || n > 6)
    {
        invalid(rb, "the capability lists %u BARs at 0x%03x; 1 to 6 are defined", n, off);
        return;
    }
    if (off + 4 + n * 8 > CFG_EXT_END)
    {
        invalid(rb, "%u BAR entries at 0x%03x run past the extended space", n, off);
        return;
    }
    gj_set_str(rb, "status", "ok");
    bars = gj_set_arr(rb, "bars");
    for (i = 0; i < n; i++)
    {
        unsigned long capr = rd32(c, off + 4 + i * 8), ctl = rd32(c, off + 8 + i * 8);
        unsigned idx = (unsigned)(ctl & 7), code = (unsigned)((ctl >> 8) & 0x1f), k;
        gj *b = gj_push(bars, gj_obj()), *sup;
        gj_set(b, "capability", gj_strf("0x%08lx", capr));
        gj_set(b, "control", gj_strf("0x%08lx", ctl));
        if (idx > 5)
        {
            invalid(b, "BAR index %u; 0 to 5 are defined", idx, 0);
            continue;
        }
        gj_set_int(b, "index", idx);
        gj_set_int(b, "size_code", code);
        /* code k means 2^k MiB; at most 31, so the shift stays below 52 */
        gj_set_int(b, "current_size", 1048576LL << code);
        sup = gj_set_arr(b, "supported_sizes");
        /* Capability bits 4..31: 1 MiB to 128 TiB; Control bits 16..19
           extend that to the largest size code */
        for (k = 0; k < 28; k++)
            if (capr & (1UL << (4 + k)))
                gj_push(sup, gj_int(1048576LL << k));
        for (k = 28; k < 32; k++)
            if (ctl & (1UL << (16 + k - 28)))
                gj_push(sup, gj_int(1048576LL << k));
    }
}

void gi_pci_read_rebar(const struct gi_cfg *c, gj *e)
{
    gj *rb = gj_set_obj(e, "resizable_bar");
    unsigned char seen[(CFG_EXT_END - CFG_STD_END) / 4 / 8 + 1];
    unsigned off = CFG_STD_END;

    if (!c->extended)
    {
        gj_set_str(rb, "status", "unavailable");
        gj_set_str(rb, "reason", "the system gives no access to the extended configuration space");
        return;
    }
    memset(seen, 0, sizeof(seen));
    for (;;)
    {
        unsigned long h;
        unsigned slot, next;
        if (off < CFG_STD_END || off + 4 > CFG_EXT_END || (off & 3))
        {
            invalid(rb, "an extended capability pointer 0x%03x lies outside 0x100..0xffc", off, 0);
            return;
        }
        slot = (off - CFG_STD_END) / 4;
        if (seen[slot / 8] & (1u << (slot % 8)))
        {
            invalid(rb, "the extended capability list returns to 0x%03x", off, 0);
            return;
        }
        seen[slot / 8] |= (unsigned char)(1u << (slot % 8));
        h = rd32(c, off);
        if (h == 0xffffffffUL)
        {
            gj_set_str(rb, "status", off == CFG_STD_END ? "unreadable" : "invalid");
            gj_set(rb, "reason", gj_strf("the extended capability header at 0x%03x reads all ones", off));
            return;
        }
        if (h == 0)
            break;  /* no extended capabilities */
        if ((h & 0xffff) == ECAP_REBAR)
        {
            decode_rebar(c, off, rb);
            return;
        }
        next = (unsigned)((h >> 20) & 0xfff);
        if (!next)
            break;
        off = next;
    }
    gj_set_str(rb, "status", "absent");
}

/* The kind of device, from its IDs. Emulated hardware sometimes carries a
   real vendor's IDs (QEMU's Cirrus and VGA), but QEMU's subsystem vendor
   gives it away; a passed-through card keeps the real board's subsystem. */
static const unsigned display_vendors[] =
{
    0x10de,     /* NVIDIA */
    0x1002,     /* AMD/ATI */
    0x8086,     /* Intel */
    0x1a03,     /* ASPEED */
    0x102b,     /* Matrox */
    0x5333,     /* S3 */
    0x1106,     /* VIA */
    0x18ca,     /* XGI */
    0x1039,     /* SiS */
    0x121a,     /* 3dfx */
    0x10c8,     /* Neomagic */
    0x1023,     /* Trident */
};

const char *gi_device_kind(unsigned vendor, unsigned device, unsigned subvendor, unsigned subdevice,
                           const char **basis)
{
    const char *virt = gi_virtual_device(vendor, device);
    size_t i;
    (void)subdevice;
    if (virt)
    {
        *basis = virt;
        return "virtual";
    }
    if (subvendor == 0x1af4 || subvendor == 0x1b36)
    {
        *basis = "subsystem vendor is QEMU (Red Hat, Inc.): an emulated card with a real chip's IDs";
        return "virtual";
    }
    if (subvendor == 0x15ad)
    {
        *basis = "subsystem vendor is VMware: an emulated card";
        return "virtual";
    }
    for (i = 0; i < sizeof(display_vendors) / sizeof(display_vendors[0]); i++)
        if (display_vendors[i] == vendor)
        {
            *basis = "a graphics chip vendor's IDs with no known emulator's subsystem; "
                     "a card passed through to a virtual machine looks the same";
            return "likely physical";
        }
    *basis = "the IDs match neither a known emulated device nor a graphics chip vendor";
    return "unknown";
}

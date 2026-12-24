/*
 * GPUInfo: decoding and arithmetic shared by the collector and the checks.
 *
 * Pure functions on numbers already read: PCI Express register fields,
 * timing arithmetic, the IDs of emulated devices. Nothing here touches
 * the system, so the host tests cover all of it.
 */
#include "gpuinfo.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

/*** PCI Express ************************************************************/

/* Link speed codes of the Link Capabilities/Status registers (PCIe base
   specification, 7.5.3.6 and 7.5.3.8): 1 = 2.5 GT/s ... 6 = 64 GT/s.
   Named by generation, not by specification version: 2.5 GT/s is the
   same in PCIe 1.0 and 1.1. */
static const struct
{
    const char *generation, *gts;
} speeds[] =
{
    { NULL, NULL },
    { "Gen1", "2.5" },
    { "Gen2", "5.0" },
    { "Gen3", "8.0" },
    { "Gen4", "16.0" },
    { "Gen5", "32.0" },
    { "Gen6", "64.0" },
};
#define NSPEEDS ((int)(sizeof(speeds) / sizeof(speeds[0])))

const char *gi_pcie_generation(int speed)
{
    return (speed > 0 && speed < NSPEEDS) ? speeds[speed].generation : NULL;
}

const char *gi_pcie_gts(int speed)
{
    return (speed > 0 && speed < NSPEEDS) ? speeds[speed].gts : NULL;
}

int gi_pcie_width_valid(int width)
{
    return width == 1 || width == 2 || width == 4 || width == 8 || width == 12 || width == 16 || width == 32;
}

void gi_pcie_link_fields(unsigned long reg, int *speed, int *width)
{
    *speed = (int)(reg & 0xf);
    *width = (int)((reg >> 4) & 0x3f);
}

const char *gi_pcie_port_type(int type)
{
    static const char *const names[] =
    {
        "endpoint", "legacy endpoint", "?", "?", "root port", "upstream switch port",
        "downstream switch port", "PCIe to PCI bridge", "PCI to PCIe bridge",
        "root complex integrated endpoint", "root complex event collector"
    };
    return (type >= 0 && type < (int)(sizeof(names) / sizeof(names[0]))) ? names[type] : "?";
}

void gi_pcie_link_text(char *buf, size_t len, int speed, int width)
{
    const char *g = gi_pcie_generation(speed);
    if (g && gi_pcie_width_valid(width))
        snprintf(buf, len, "PCIe %s x%d", g, width);
    else if (g)
        snprintf(buf, len, "PCIe %s, width code %d", g, width);
    else if (gi_pcie_width_valid(width))
        snprintf(buf, len, "speed code %d, x%d", speed, width);
    else
        snprintf(buf, len, "speed code %d, width code %d", speed, width);
}

/*** Timing *****************************************************************/

/* Refresh rate in millihertz from the sync figures, the way X11 and the
   DRM modeline arithmetic count it: an interlaced mode shows two fields
   per frame, a double-scanned one shows each row twice. 0 when it cannot
   be computed (a zero or an implausible total). No overflow: the clock is
   at most 2^32 and the totals at most 2^20 each. */
long long gi_refresh_mhz(unsigned long long pixclock_hz, unsigned long htotal, unsigned long vtotal, unsigned long flags)
{
    unsigned long long den, num;
    if (!pixclock_hz || !htotal || !vtotal || htotal > (1ul << 20) || vtotal > (1ul << 20) ||
        pixclock_hz > 0xffffffffull)
        return 0;
    num = pixclock_hz * 1000ull;
    den = (unsigned long long)htotal * vtotal;
    if (flags & GI_SYNC_INTERLACED)
        num *= 2;
    if (flags & GI_SYNC_DBLSCAN)
        den *= 2;
    return (long long)((num + den / 2) / den);
}

/* The sync flags in words. A driver that never sets the flags leaves 0,
   which reads the same as progressive with both polarities negative, so 0
   is shown as "none set" rather than as negative polarity. */
void gi_sync_flags_text(char *buf, size_t len, unsigned long f)
{
    if (!f)
    {
        snprintf(buf, len, "no flags set (progressive, polarity not stated)");
        return;
    }
    snprintf(buf, len, "%s%s%s%s", (f & GI_SYNC_INTERLACED) ? "interlaced" : "progressive",
             (f & GI_SYNC_DBLSCAN) ? ", double scan" : "",
             (f & GI_SYNC_HSYNCPLUS) ? ", +hsync" : ", -hsync",
             (f & GI_SYNC_VSYNCPLUS) ? ", +vsync" : ", -vsync");
}

/* The refresh rate in a driver's mode name such as "NV:1920x1080@60",
   in whole hertz; 0 when the name carries none */
int gi_name_refresh_hz(const char *name)
{
    const char *at = name ? strrchr(name, '@') : NULL;
    int v = 0, n = 0;
    if (!at)
        return 0;
    for (at++; *at >= '0' && *at <= '9' && n < 4; at++, n++)
        v = v * 10 + (*at - '0');
    return (n && !*at && v > 0) ? v : 0;
}

/* How far a refresh rate counted over interval_ms can be off: one frame
   when the start and end were not on frame edges, otherwise two
   milliseconds at each end (the counter is looked at every millisecond).
   Millihertz. */
long long gi_measure_tolerance_mhz(long long rate_mhz, long long interval_ms, int edge_aligned)
{
    if (interval_ms <= 0)
        return 0;
    if (edge_aligned)
        return (rate_mhz * 4 + interval_ms - 1) / interval_ms + 1;
    return (1000000LL + interval_ms - 1) / interval_ms;
}

void gi_format_mhz(char *buf, size_t len, long long mhz)
{
    long long a = mhz < 0 ? -mhz : mhz;
    /* to hundredths of a hertz, rounded */
    long long c = (a + 5) / 10;
    snprintf(buf, len, "%s%lld.%02lld Hz", mhz < 0 ? "-" : "", c / 100, c % 100);
}

void gi_format_hz(char *buf, size_t len, unsigned long long hz)
{
    if (hz >= 1000000ull)
        snprintf(buf, len, "%llu.%03llu MHz", hz / 1000000ull, (hz % 1000000ull) / 1000ull);
    else if (hz >= 1000ull)
        snprintf(buf, len, "%llu.%03llu kHz", hz / 1000ull, hz % 1000ull);
    else
        snprintf(buf, len, "%llu Hz", hz);
}

int gi_memory_is_screen(const char *driver, unsigned long long total, unsigned long long avail,
                        unsigned long long addressable)
{
    return driver && !strncasecmp(driver, "amdgpu", 6) && !avail && total == addressable;
}

/*** Emulated and paravirtual devices ***************************************/

/* By PCI vendor ID only (and the device ID where a vendor also makes real
   hardware). Names are never used for this. */
static const struct
{
    unsigned vendor, device;    /* device 0xffff: any */
    const char *what;
} virtual_ids[] =
{
    { 0x1234, 0x1111, "QEMU standard VGA (Bochs display interface)" },
    { 0x1af4, 0xffff, "virtio device (Red Hat, Inc.)" },
    { 0x1b36, 0xffff, "QEMU device (Red Hat, Inc.)" },
    { 0x15ad, 0x0405, "VMware SVGA II" },
    { 0x15ad, 0x0406, "VMware SVGA" },
    { 0x80ee, 0xbeef, "VirtualBox graphics adapter" },
    { 0x1414, 0x5353, "Hyper-V synthetic video" },
};

const char *gi_virtual_device(unsigned vendor, unsigned device)
{
    size_t i;
    for (i = 0; i < sizeof(virtual_ids) / sizeof(virtual_ids[0]); i++)
        if (virtual_ids[i].vendor == vendor && (virtual_ids[i].device == 0xffff || virtual_ids[i].device == device))
            return virtual_ids[i].what;
    return NULL;
}

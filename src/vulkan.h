/*
 * GPUInfo: Vulkan on this system, from what can be read without starting it:
 * driver files, the firmware of the card, the driver's log, and the saved
 * output of a test or a program.
 */
#ifndef GPUINFO_VULKAN_H
#define GPUINFO_VULKAN_H

#include <stddef.h>
#include "json.h"

struct gi_sha256
{
    unsigned int h[8];
    unsigned char block[64];
    size_t used;
    unsigned long long total;
};
void gi_sha256_init(struct gi_sha256 *s);
void gi_sha256_add(struct gi_sha256 *s, const void *data, size_t len);
void gi_sha256_hex(struct gi_sha256 *s, char out[65]);

/* The firmware nvgfx.hidd reads for a GM204: names below
   DEVS:Firmware/nvidia/gm204/, checksums of linux-firmware 20261224 */
#define GI_GM204_FILES 15
#define GI_GM204_DIR "DEVS:Firmware/nvidia/gm204"
#define GI_GM204_RELEASE "linux-firmware 20261224"
struct gi_fwfile
{
    const char *name, *sha256;
};
extern const struct gi_fwfile gi_gm204_files[GI_GM204_FILES];

/* Reads text line by line: the log of nvgfx.hidd, or what VulkanProbe, vkwsi
   or a program printed. Only lines it knows are kept, in the object out. */
struct gi_vktext
{
    gj *out, *probe, *device;
    char line[512];
    size_t used;
    unsigned long lines, known;
};
void gi_vktext_begin(struct gi_vktext *t, gj *out);
void gi_vktext_add(struct gi_vktext *t, const char *text, size_t len);
void gi_vktext_end(struct gi_vktext *t);

/* From report["vulkan"] as collected and the rest of the report: "cards",
   "screen_gpu", "application_gpu" and "stages" (replaced), and warnings.
   Does nothing to a report without "vulkan". */
void gi_vulkan_analyse(gj *report, gj *warnings);

#endif

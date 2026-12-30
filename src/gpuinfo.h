/*
 * GPUInfo: what the parts share.
 */
#ifndef GPUINFO_H
#define GPUINFO_H

#include "json.h"

#define GI_NAME            "GPUInfo"
#define GI_VERSION         "0.5.0"
#define GI_VERSION_MAJOR   0
#define GI_VERSION_MINOR   5
#define GI_DATE            "30.12.2026"
#define GI_SCHEMA          "gpuinfo-report"
#define GI_SCHEMA_VERSION  1

#if defined(GI_ABI_V11)
# define GI_ABI     "v11"
# define GI_TARGET  "x86_64-abiv11"
#elif defined(GI_ABI_V1)
# define GI_ABI     "v1"
# define GI_TARGET  "x86_64-abiv1"
#else
# define GI_ABI     "host"
# define GI_TARGET  "host"
#endif

/* What the person reporting the problem tells us; all optional */
struct gi_incident
{
    char application[128];
    char app_version[64];
    char symptom[512];
    char steps[1024];
    char presentation[16];      /* "window", "fullscreen" or "" */
};

struct gi_options
{
    struct gi_incident incident;
    const char *entry;          /* "shell" or "workbench" */
    const char *vulkan_log;     /* a file with a Vulkan test's or a program's output, or NULL */
    int with_relations_dump;    /* list every relation of the objects seen */
};

/* Progress: called before each step with its name, from the collecting task */
typedef void (*gi_progress_fn)(void *ud, const char *step);

/* collect.c (AROS only): one passive snapshot. Never NULL unless memory
   ran out; a failed step is recorded in the report, not returned. */
gj *gi_collect(const struct gi_options *opts, gi_progress_fn progress, void *ud);
/* Only the "sensors" object, read again (AROS only) */
gj *gi_collect_sensors(void);

/* analysis.c: adds "summary" and "warnings" to a collected report (replacing
   any present). Reads only the report, so it runs on a loaded one too. */
void gi_analyse(gj *report);

/* Presentation modes of the render test and of programs started from
   GPUInfo. They set Mesa's scan-out switches for one process only. */
enum { GI_MODE_SYSTEM, GI_MODE_SCANOUT3, GI_MODE_SCANOUT2, GI_MODE_OFF, GI_MODE_COUNT };
const char *gi_mode_key(int mode);      /* "system", "scanout3", "scanout2", "off" */
const char *gi_mode_label(int mode);    /* "Current settings", ... */
int gi_mode_from_key(const char *key);  /* also accepts SYSTEM, 3, 2, OFF; -1 if unknown */

/* analysis.c: whether comparing the modes can tell more than the run in
   the current settings did. 0 and a reason when it cannot. */
int gi_modes_worth_running(const gj *report, char *why, size_t len);

/* Incident notes into an existing report (replacing "incident") */
void gi_set_incident(gj *report, const struct gi_incident *inc);

/* view.c: the report as rows, the same for the text report and the window */
enum
{
    GI_SEC_CARD,
    GI_SEC_SUMMARY,
    GI_SEC_INCIDENT,
    GI_SEC_SYSTEM,
    GI_SEC_ADAPTERS,
    GI_SEC_DRIVERS,
    GI_SEC_SCREENS,
    GI_SEC_SENSORS,
    GI_SEC_VIRGL,
    GI_SEC_PROBE,
    GI_SEC_VULKAN,
    GI_SEC_COMPONENTS,
    GI_SEC_ENVIRONMENT,
    GI_SEC_COLLECTION,
    GI_SEC_COUNT
};

struct gi_row
{
    int level;              /* 0 heading, 1 field, 2 nested field */
    const char *label;
    const char *value;
    const char *note;       /* source, unit remark, reason; may be "" */
    int severity;           /* 0 normal, 1 info, 2 warning, 3 error */
};

typedef void (*gi_row_fn)(void *ud, const struct gi_row *row);

const char *gi_section_title(int section);
/* The "Graphics card" section for one adapter only (-1: all) */
void gi_view_card(const gj *report, int index, gi_row_fn fn, void *ud);
int gi_section_present(const gj *report, int section);
void gi_view_section(const gj *report, int section, gi_row_fn fn, void *ud);

/* textreport.c */
char *gi_text_report(const gj *report, size_t *len);
/* Only the sections in mask (bit 1 << GI_SEC_...); 0: all */
char *gi_text_sections(const gj *report, unsigned long mask, size_t *len);

/* compare.c: differences between two reports, as a report-shaped tree
   {"schema":"gpuinfo-comparison", "changes":[...], "notes":[...]} */
gj *gi_compare(const gj *good, const gj *bad);
char *gi_compare_text(const gj *comparison, size_t *len);

/* Units of telemetry entries (telemetry.hidd codes) */
const char *gi_unit_name(long long code);       /* "millicelsius", ... */
const char *gi_unit_symbol(long long code);     /* "C", "V", ... */
int gi_unit_is_milli(long long code);
/* Value in display units, e.g. "43.5 C"; buf of at least 48 bytes */
void gi_format_unit_value(char *buf, size_t len, long long value, long long unitcode);

/* hwinfo.c: decoding and arithmetic shared by the collector and the checks */
#define GI_SYNC_HSYNCPLUS   0x0001  /* vHidd_Sync_* flags, the same on both ABIs */
#define GI_SYNC_VSYNCPLUS   0x0002
#define GI_SYNC_INTERLACED  0x0004
#define GI_SYNC_DBLSCAN     0x0008
const char *gi_pcie_generation(int speed);      /* "Gen3" for code 3, NULL if unknown */
const char *gi_pcie_gts(int speed);             /* "8.0" (GT/s) */
int gi_pcie_width_valid(int width);
/* The driver's memory figures are no video memory: amdgpu.hidd up to 1.5
   gives the size of its largest screen as both totals and 0 as free */
#define GI_NO_VIDEO_MEMORY "this driver gives the size of its screen buffer, not of the video memory"
int gi_memory_is_screen(const char *driver, unsigned long long total, unsigned long long avail,
                        unsigned long long addressable);
void gi_pcie_link_fields(unsigned long reg, int *speed, int *width);  /* Link Capabilities or Status */
const char *gi_pcie_port_type(int type);
void gi_pcie_link_text(char *buf, size_t len, int speed, int width);  /* "Gen3 x16" */
long long gi_refresh_mhz(unsigned long long pixclock_hz, unsigned long htotal, unsigned long vtotal,
                         unsigned long flags);
void gi_format_mhz(char *buf, size_t len, long long mhz);             /* "59.94 Hz" */
void gi_sync_flags_text(char *buf, size_t len, unsigned long flags);  /* "progressive, +hsync, -vsync" */
int gi_name_refresh_hz(const char *mode_name);                        /* 60 for "NV:1920x1080@60", else 0 */
long long gi_measure_tolerance_mhz(long long rate_mhz, long long interval_ms, int edge_aligned);
void gi_format_hz(char *buf, size_t len, unsigned long long hz);      /* "148.500 MHz" */
const char *gi_virtual_device(unsigned vendor, unsigned device);      /* NULL: not a known emulated device */

/* pciconf.c: configuration space decoding through a read callback */
struct gi_cfg
{
    unsigned long (*read32)(void *ud, unsigned offset);   /* dword aligned offset */
    void *ud;
    int extended;           /* 1: offsets 0x100..0xfff may be read */
};
int gi_pcie_read_link(const struct gi_cfg *c, unsigned cap, gj *out);  /* 0: cap is 0 */
void gi_pci_read_msi(const struct gi_cfg *c, unsigned msi_cap, unsigned msix_cap, gj *device);
void gi_pci_read_intx(const struct gi_cfg *c, gj *device);
void gi_pci_read_rebar(const struct gi_cfg *c, gj *device);
/* "virtual", "likely physical" or "unknown"; basis says why */
const char *gi_device_kind(unsigned vendor, unsigned device, unsigned subvendor, unsigned subdevice,
                           const char **basis);

/* specdb.c: reference specifications from a local text file */
gj *gi_specdb_lookup(const char *dbtext, unsigned vendor, unsigned device, unsigned subvendor, unsigned subdevice);

/* consistency.c: checks between values that depend on each other; adds
   warnings with a stable code, the source values and a short explanation */
void gi_check_consistency(const gj *report, gj *warnings);
int gi_check_entry_units(const gj *sensor, const gj *entry, gj *warnings);  /* 1: replaces the generic check */
void gi_warning(gj *list, const char *code, const char *sev, const char *subject, gj *values, const char *fmt, ...)
    __attribute__((format(printf, 6, 7)));

/* overview.c: the main facts of one adapter, the same in the window, the
   Shell summary and the text report */
struct gi_fact
{
    const char *label;
    char value[160];
    char source[48];        /* "driver", "PCI config", "measured", "derived", "reference: ...", "" */
    int available;          /* 0: value says why it is missing */
};
#define GI_MAX_FACTS 24
int gi_adapter_count(const gj *report);
int gi_adapter_facts(const gj *report, int index, struct gi_fact *facts, int max);
void gi_adapter_title(const gj *report, int index, char *buf, size_t len);

/* fileio.c (AROS only) */
int gi_save_file(const char *path, const char *data, size_t len, char *err, size_t errlen);
/* The same in pieces. After a begin that returned 1 the end must follow;
   with ok 0 it leaves everything as it was. */
struct gi_out
{
    void *fh;                   /* BPTR; this header is used without AROS as well */
    char path[400], tmp[440];
};
int gi_out_begin(struct gi_out *o, const char *path, char *err, size_t errlen);
int gi_out_write(struct gi_out *o, const char *data, size_t len, char *err, size_t errlen);
int gi_out_end(struct gi_out *o, int ok, char *err, size_t errlen);
int gi_exists(const char *path, char *err, size_t errlen);     /* 1, 0, or -1 and why it cannot be told */
/* A monitoring session writes into this file until the end: nobody replaces it */
/* Takes the name for a recording before the file exists. NULL and the reason
   when it cannot; taken: another recording has it */
void *gi_recording_begin(const char *path, int *taken, char *err, size_t errlen);
void gi_recording_end(void *recording);
char *gi_load_file(const char *path, size_t max, size_t *len, char *err, size_t errlen);
gj *gi_load_report(const char *path, char *err, size_t errlen);
#define GI_SENSORS_SCHEMA "gpuinfo-sensors"
gj *gi_load_sensors(const char *path, char *err, size_t errlen);   /* the whole set written by GPUInfo SENSORS */

/* sensorset.c: replace a report's sensors with a newer reading (set:
   {"sensors", "drivers": [{id, name, pci, exposes}], "virgl_provider"}),
   keeping drivers[].exposes, exposed_by and virgl.provider consistent;
   sensors.generation counts the readings. 1: applied */
int gi_apply_sensor_set(gj *report, const gj *set);

/* Byte count as "1536 KiB" style text */
void gi_format_bytes(char *buf, size_t len, long long bytes);

#endif

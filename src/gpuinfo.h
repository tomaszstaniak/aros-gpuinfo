/*
 * GPUInfo: what the parts share.
 */
#ifndef GPUINFO_H
#define GPUINFO_H

#include "json.h"

#define GI_NAME            "GPUInfo"
#define GI_VERSION         "0.2.0"
#define GI_VERSION_MAJOR   0
#define GI_VERSION_MINOR   2
#define GI_DATE            "14.12.2026"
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
    int with_relations_dump;    /* list every relation of the objects seen */
};

/* Progress: called before each step with its name, from the collecting task */
typedef void (*gi_progress_fn)(void *ud, const char *step);

/* collect.c (AROS only): one passive snapshot. Never NULL unless memory
   ran out; a failed step is recorded in the report, not returned. */
gj *gi_collect(const struct gi_options *opts, gi_progress_fn progress, void *ud);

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
    GI_SEC_SUMMARY,
    GI_SEC_INCIDENT,
    GI_SEC_SYSTEM,
    GI_SEC_ADAPTERS,
    GI_SEC_DRIVERS,
    GI_SEC_SCREENS,
    GI_SEC_SENSORS,
    GI_SEC_VIRGL,
    GI_SEC_PROBE,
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
int gi_section_present(const gj *report, int section);
void gi_view_section(const gj *report, int section, gi_row_fn fn, void *ud);

/* textreport.c */
char *gi_text_report(const gj *report, size_t *len);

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

/* fileio.c (AROS only) */
int gi_save_file(const char *path, const char *data, size_t len, char *err, size_t errlen);
char *gi_load_file(const char *path, size_t max, size_t *len, char *err, size_t errlen);
gj *gi_load_report(const char *path, char *err, size_t errlen);

/* Byte count as "1536 KiB" style text */
void gi_format_bytes(char *buf, size_t len, long long bytes);

#endif

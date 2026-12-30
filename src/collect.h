/*
 * GPUInfo: state shared by the collection steps (AROS only).
 */
#ifndef GPUINFO_COLLECT_H
#define GPUINFO_COLLECT_H

#include "json.h"
#include "gpuinfo.h"

#define GI_MAX_OBJS 64

/* An object met during the walk, so that relations can be resolved to the
   entry already written for it (never by name or by order). */
struct gi_objref
{
    void *object;
    char  id[40];       /* "pci:0000:01:00.0", "driver:2", "sensor:5" */
    gj   *node;
};

struct gi_coll
{
    gj *report;
    gj *log;
    const struct gi_options *opts;
    ULONG hidd_version;
    UWORD hidd_revision;
    int relations;                  /* hiddclass.hidd 1.3 or later */
    int light;                      /* sensors only: no mode lists */
    int apart;                      /* sensor values are read in another process, not here */
    char step_note[200];
    const char *step_status;

    struct gi_objref pci[GI_MAX_OBJS];
    int npci;
    struct gi_objref drivers[GI_MAX_OBJS];
    int ndrivers;
    struct gi_objref sensors[GI_MAX_OBJS];
    int nsensors;
};

long gi_now_ms(void);
void gi_log_step(struct gi_coll *c, const char *step, const char *status, long ms, const char *note);
gj *gi_meas_int(long long value, const char *unit, const char *source);
gj *gi_meas_none(const char *status, const char *reason, const char *source);
void gi_copy_str(char *dst, size_t len, const char *src);
gj *gi_safe_str(const char *src, size_t max);
int gi_read_small_file(const char *path, char *buf, size_t len);

const struct gi_objref *gi_find_ref(const struct gi_objref *refs, int n, const void *object);

void gi_collect_pci(struct gi_coll *c);
void gi_pci_details(OOP_Object *dev, gj *e);
void gi_collect_mode_list(OOP_Object *enumerator, gj *owner, const char *source);
int gi_collect_mode_sync(OOP_Object *enumerator, ULONG modeid, gj *timing, const char *source);
ULONG gi_resident_version(const char *name, UWORD *revision);
void gi_pci_upstream(OOP_Object *bridge, gj *pcie);
void gi_collect_hw(struct gi_coll *c);
/* The objects of the hardware tree (-1: no tree); see mon_sources.c */
int gi_hw_objects(OOP_Object **objs, int max);
int gi_is_a(OOP_Object *o, const char *classID);
const char *gi_class_name(OOP_Object *o);
int gi_related(int relations, OOP_Object *o, ULONG type, OOP_Object **found, int max);
const char *gi_entry_kind(const char *id);      /* "reading" or "threshold" */
int gi_gfx_bases(void);
void gi_collect_screens(struct gi_coll *c);
void gi_collect_components(struct gi_coll *c);
int gi_file_version(const char *path, char *out, size_t outlen, long max);
gj *gi_datestamp_str(const struct DateStamp *ds);
void gi_collect_vulkan(struct gi_coll *c);

#endif

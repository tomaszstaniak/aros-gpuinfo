/*
 * GPUInfo: running the render test (GPUInfoProbe) in its own process.
 */
#ifndef GPUINFO_PROBE_RUN_H
#define GPUINFO_PROBE_RUN_H

#include <stddef.h>
#include "json.h"

struct gi_probe
{
    char jpath[64], rpath[64];
    long start_ms, timeout_ms;
    int  ended;
    char last[200];
    int  mode;          /* GI_MODE_* */
    gj  *lines;
};

/* Starts PROGDIR:GPUInfoProbe in the background in one presentation mode
   (GI_MODE_*). 0 and a reason in err when it could not be started. */
int gi_probe_start(struct gi_probe *p, long timeout_s, int mode, char *err, size_t errlen);

/* Reads the journal: 1 when the probe wrote END or the time is up */
int gi_probe_poll(struct gi_probe *p);

/* Puts the result into report["probe"] for the current settings, or into
   report["probe_modes"] for another mode (replacing an older run of that
   mode), and removes the probe's files when it ended. A crash, a hang or a
   cancelled wait is a result too ("incomplete", with the journal so far). */
void gi_probe_finish(struct gi_probe *p, gj *report, int cancelled);

/* The three above in one call, for the Shell. progress gets the last
   journal line about five times a second; nonzero stops waiting. */
typedef int (*gi_probe_progress_fn)(void *ud, const char *last_line);
int gi_probe_run(gj *report, long timeout_s, int mode, gi_probe_progress_fn progress, void *ud, char *err,
                 size_t errlen);

#endif

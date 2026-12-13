/*
 * GPUInfo: starting a program with a presentation mode (GI_MODE_*).
 */
#ifndef GPUINFO_LAUNCH_H
#define GPUINFO_LAUNCH_H

#include <stddef.h>

/* Starts program (a path) with args in its own drawer, in the background.
   1 and a message for the status line, or 0 and the reason. */
int gi_launch(const char *program, const char *args, int mode, char *msg, size_t len);

/* Sets the mode's local variables in the calling process; 0 on failure */
int gi_set_mode_vars(int mode);

/* "MESA3DGL_NOSCANOUT=1" and so on, for messages */
const char *gi_mode_vars_text(int mode);

#endif

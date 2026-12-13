/*
 * GPUInfo: the Zune window.
 */
#ifndef GPUINFO_GUI_H
#define GPUINFO_GUI_H

/* entry: "workbench" or "shell"; open: a report to show instead of
   collecting one, or NULL. Returns a Shell return code. */
int gi_gui_run(const char *entry, const char *open);

#endif

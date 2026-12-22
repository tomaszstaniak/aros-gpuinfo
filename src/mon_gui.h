/* GPUInfo: the monitoring window; gui.c owns the application and its loop */
#ifndef GPUINFO_MON_GUI_H
#define GPUINFO_MON_GUI_H
#include "platform.h"
#include "json.h"
#include <libraries/mui.h>

#define MON_ID_BASE 1000        /* return IDs from here on belong to the monitoring window */
enum { ID_MON_OPEN = MON_ID_BASE };

int  mon_gui_add(Object *app);          /* makes the window; 0: not possible */
void mon_gui_id(IPTR id);
ULONG mon_gui_signals(void);
void mon_gui_update(void);              /* after one of its signals */
void mon_gui_exit(void);                /* ends a session in order; before the application goes */
void mon_gui_free_class(void);          /* after the application has gone */

/* from gui.c */
int gi_gui_ask_file(Object *win, const char *title, int save, const char *initial, char *out, size_t len);
const gj *gi_gui_report(void);          /* the report of this computer, or NULL */
void gi_gui_status(const char *text);
int gi_gui_program(char *buf, size_t len);
#endif

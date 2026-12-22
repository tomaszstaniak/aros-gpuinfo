/* Buttons, cycle gadgets and strings whose help bubble leaves them free */
#ifndef GPUINFO_HELPOBJ_H
#define GPUINFO_HELPOBJ_H

#include "platform.h"
#include <libraries/mui.h>

int help_open(void);            /* before the first object is made; 0 when a class is missing */
void help_close(void);          /* after the application is disposed of */

Object *help_button(const char *label, const char *help);      /* "_" marks the key that presses it */
Object *help_cycle(const char **names, int active, int key, const char *help);
Object *help_string(long max, const char *contents, const char *help);

#endif

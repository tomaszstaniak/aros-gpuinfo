/*
 * GPUInfo: starting a program with a presentation mode.
 *
 * The mode is set as local variables of GPUInfo's own process for the
 * moment the program is started: CreateNewProc() copies local variables
 * to the new process (NP_CopyVars defaults to TRUE), and Mesa's GetVar()
 * finds a local variable before ENV:. Then GPUInfo puts its own variables
 * back. ENV: and ENVARC: are never written, other programs keep their
 * settings, and the setting ends with the program.
 */
#include "platform.h"
#include "gpuinfo.h"
#include "launch.h"

#include <stdio.h>
#include <string.h>

static const char *const vars[2] = { "MESA3DGL_NOSCANOUT", "MESA3DGL_SCANOUT_BUFFERS" };

struct saved
{
    int had[2];
    char val[2][32];
};

static void save_vars(struct saved *s)
{
    int i;
    for (i = 0; i < 2; i++)
        s->had[i] = GetVar((CONST_STRPTR)vars[i], (STRPTR)s->val[i], sizeof(s->val[i]), GVF_LOCAL_ONLY | LV_VAR) >= 0;
}

static void restore_vars(const struct saved *s)
{
    int i;
    for (i = 0; i < 2; i++)
    {
        if (s->had[i])
            SetVar((CONST_STRPTR)vars[i], (CONST_STRPTR)s->val[i], -1, GVF_LOCAL_ONLY | LV_VAR);
        else
            DeleteVar((CONST_STRPTR)vars[i], GVF_LOCAL_ONLY | LV_VAR);
    }
}

int gi_set_mode_vars(int mode)
{
    switch (mode)
    {
    case GI_MODE_OFF:
        return SetVar((CONST_STRPTR)vars[0], (CONST_STRPTR)"1", -1, GVF_LOCAL_ONLY | LV_VAR) != 0;
    case GI_MODE_SCANOUT3:
    case GI_MODE_SCANOUT2:
        /* an empty local value hides a global MESA3DGL_NOSCANOUT */
        return SetVar((CONST_STRPTR)vars[0], (CONST_STRPTR)"", 0, GVF_LOCAL_ONLY | LV_VAR) &&
               SetVar((CONST_STRPTR)vars[1], (CONST_STRPTR)(mode == GI_MODE_SCANOUT3 ? "3" : "2"), -1,
                      GVF_LOCAL_ONLY | LV_VAR);
    default:
        return 1;
    }
}

const char *gi_mode_vars_text(int mode)
{
    switch (mode)
    {
    case GI_MODE_OFF:      return "MESA3DGL_NOSCANOUT=1";
    case GI_MODE_SCANOUT3: return "MESA3DGL_NOSCANOUT empty, MESA3DGL_SCANOUT_BUFFERS=3";
    case GI_MODE_SCANOUT2: return "MESA3DGL_NOSCANOUT empty, MESA3DGL_SCANOUT_BUFFERS=2";
    default:               return "no change";
    }
}

int gi_launch(const char *program, const char *args, int mode, char *msg, size_t len)
{
    char cmd[1200];
    struct saved sv;
    BPTR lock, dir, old, in, out;
    LONG rc;

    if (!program || !*program)
    {
        snprintf(msg, len, "No program given");
        return 0;
    }
    if (!(lock = Lock((CONST_STRPTR)program, SHARED_LOCK)))
    {
        snprintf(msg, len, "Not found: %s", program);
        return 0;
    }
    dir = ParentDir(lock);
    UnLock(lock);
    snprintf(cmd, sizeof(cmd), "\"%s\"%s%s", program, (args && *args) ? " " : "", (args && *args) ? args : "");

    save_vars(&sv);
    if (!gi_set_mode_vars(mode))
    {
        restore_vars(&sv);
        if (dir)
            UnLock(dir);
        snprintf(msg, len, "The setting could not be made (out of memory)");
        return 0;
    }
    /* the program starts in its own drawer, as from Workbench */
    old = dir ? CurrentDir(dir) : 0;
    in = Open((CONST_STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((CONST_STRPTR)"CON:20/40/640/200/GPUInfo: output of the started program/AUTO/CLOSE/WAIT", MODE_NEWFILE);
    if (!out)
        out = Open((CONST_STRPTR)"NIL:", MODE_NEWFILE);
    rc = SystemTags((CONST_STRPTR)cmd,
                    SYS_Input, (IPTR)in,
                    SYS_Output, (IPTR)out,
                    SYS_Asynch, TRUE,
                    NP_StackSize, 1048576,
                    TAG_DONE);
    if (dir)
    {
        CurrentDir(old);
        UnLock(dir);
    }
    restore_vars(&sv);
    if (rc == -1)
    {
        if (in)
            Close(in);
        if (out)
            Close(out);
        snprintf(msg, len, "Could not start %s", program);
        return 0;
    }
    if (mode == GI_MODE_SYSTEM)
        snprintf(msg, len, "Started %s with the current settings", FilePart((CONST_STRPTR)program));
    else
        snprintf(msg, len, "Started %s: %s. Only this program has the setting (%s).",
                 FilePart((CONST_STRPTR)program), gi_mode_label(mode), gi_mode_vars_text(mode));
    return 1;
}

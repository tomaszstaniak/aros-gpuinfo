/*
 * GPUInfo: gadgets with bubble help.
 *
 * Zune opens a help bubble with its corner at the pointer. The bubble is a
 * window and takes the click meant for the gadget under it: point at a
 * button, wait for the help, press, and nothing happens. These subclasses
 * only move the bubble below (or above) their gadget.
 */
#include "helpobj.h"
#include <intuition/screens.h>
#include <proto/muimaster.h>
#include <proto/alib.h>
#include <string.h>

static struct MUI_CustomClass *text_class, *cycle_class, *string_class;

BOOPSI_DISPATCHER(IPTR, help_dispatcher, cl, obj, msg)
{
    if (msg->MethodID == MUIM_CreateBubble)
    {
        struct MUIP_CreateBubble m = *(struct MUIP_CreateBubble *)msg;
        LONG line = _font(obj) ? _font(obj)->tf_YSize : 13;
        m.y = _bottom(obj) + 4;
        if (_window(obj)->TopEdge + m.y + line * 2 + 12 > _screen(obj)->Height)
            m.y = _top(obj) - line * 2 - 12;    /* no room below */
        return DoSuperMethodA(cl, obj, (Msg)&m);
    }
    return DoSuperMethodA(cl, obj, msg);
}
BOOPSI_DISPATCHER_END

int help_open(void)
{
    text_class = MUI_CreateCustomClass(NULL, (CONST_STRPTR)MUIC_Text, NULL, 0, (APTR)help_dispatcher);
    cycle_class = MUI_CreateCustomClass(NULL, (CONST_STRPTR)MUIC_Cycle, NULL, 0, (APTR)help_dispatcher);
    string_class = MUI_CreateCustomClass(NULL, (CONST_STRPTR)MUIC_String, NULL, 0, (APTR)help_dispatcher);
    return text_class && cycle_class && string_class;
}

void help_close(void)
{
    if (text_class)
        MUI_DeleteCustomClass(text_class);
    if (cycle_class)
        MUI_DeleteCustomClass(cycle_class);
    if (string_class)
        MUI_DeleteCustomClass(string_class);
    text_class = cycle_class = string_class = NULL;
}

Object *help_button(const char *label, const char *help)
{
    const char *u = strchr(label, '_');
    int key = u && u[1] ? (unsigned char)(u[1] | 32) : 0;
    return NewObject(text_class->mcc_Class, NULL, ButtonFrame, MUIA_Font, MUIV_Font_Button,
        MUIA_Text_HiCharIdx, '_', MUIA_Text_Contents, (IPTR)label, MUIA_Text_PreParse, (IPTR)"\33c",
        MUIA_InputMode, MUIV_InputMode_RelVerify, MUIA_Background, MUII_ButtonBack,
        key ? MUIA_ControlChar : TAG_IGNORE, key, MUIA_CycleChain, 1, MUIA_ShortHelp, (IPTR)help, TAG_DONE);
}

Object *help_cycle(const char **names, int active, int key, const char *help)
{
    return NewObject(cycle_class->mcc_Class, NULL, MUIA_Font, MUIV_Font_Button, MUIA_Cycle_Entries, (IPTR)names,
        MUIA_Cycle_Active, active, key ? MUIA_ControlChar : TAG_IGNORE, key, MUIA_CycleChain, 1,
        MUIA_ShortHelp, (IPTR)help, TAG_DONE);
}

Object *help_string(long max, const char *contents, const char *help)
{
    return NewObject(string_class->mcc_Class, NULL, StringFrame, MUIA_String_MaxLen, max,
        MUIA_String_Contents, (IPTR)contents, MUIA_CycleChain, 1, MUIA_ShortHelp, (IPTR)help, TAG_DONE);
}

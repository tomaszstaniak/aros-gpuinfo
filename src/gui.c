/*
 * GPUInfo: the Zune window.
 *
 * The window shows one snapshot at a time. A new collection runs as a
 * separate GPUInfo process (the same code the Shell runs) writing a JSON
 * file; the window waits for it without blocking and swaps the snapshot
 * only when the new one has arrived, so a slow or crashing sensor provider
 * never freezes or closes the window, and a failed collection keeps the
 * last good snapshot. The render test also runs in its own process, after
 * the passive snapshot has been saved.
 *
 * The OpenGL diagnostics window runs the render test in the presentation
 * modes (scan-out switches set for the test process only), shows the
 * results side by side with a diagnosis, and starts a chosen program with
 * one of the modes.
 */
#include "platform.h"
#include "gpuinfo.h"
#include "gui.h"
#include "probe_run.h"
#include "collect.h"
#include "launch.h"

#include <libraries/mui.h>
#include <libraries/asl.h>
#include <libraries/iffparse.h>
#include <libraries/gadtools.h>
#include <devices/timer.h>
#include <devices/clipboard.h>
#include <proto/muimaster.h>
#include <proto/asl.h>
#include <proto/iffparse.h>
#include <proto/alib.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include "mon_aros.h"
#include "mon_gui.h"

#ifdef GI_ABI_V11
#define MODES_SUPPORTED 0   /* Mesa 20 of these systems has no scan-out switches */
#else
#define MODES_SUPPORTED 1
#endif

struct Library *MUIMasterBase;
struct Library *AslBase;
struct Library *IFFParseBase;

extern const char version_tag[];

#ifndef MAKE_ID
#define MAKE_ID(a, b, c, d) ((ULONG)(a) << 24 | (ULONG)(b) << 16 | (ULONG)(c) << 8 | (ULONG)(d))
#endif

enum
{
    ID_COLLECT = 1, ID_NOTES, ID_PROBE, ID_COPY, ID_COPYALL, ID_SAVE, ID_OPEN, ID_COMPARE, ID_SECTION,
    ID_NOTES_OK, ID_NOTES_CANCEL, ID_ABOUT, ID_CMP_COPY, ID_CMP_SAVE, ID_CMP_CLOSE, ID_QUIT, ID_ROW,
    ID_DIAG, ID_DIAG_TEST, ID_DIAG_ALL, ID_DIAG_STOP, ID_DIAG_START, ID_DIAG_CLOSE, ID_SENS_NOW, ID_SENS_AUTO,
    ID_COPYROW
};

#define MAX_ENTRIES (GI_SEC_COUNT + 16)

/*** State *******************************************************************/

static struct
{
    Object *app, *win, *status, *sections, *rows, *rowsView, *detail, *btnCollect, *btnNotes, *btnProbe, *btnCopy, *btnSave;
    Object *nwin, *nApp, *nVer, *nSym, *nSteps, *nPres;
    Object *cwin, *crows, *cstatus;
    Object *dwin, *dInfo, *dMode, *dTest, *dAll, *dStop, *dMatrix, *dDiag, *dProg, *dArgs, *dStart, *dStatus;
    gj *snap;               /* the snapshot shown; never NULL after start */
    char snap_origin[360];  /* "Collected 17:20:43" or "Opened RAM:x.json" */
    int secmap[MAX_ENTRIES], cardmap[MAX_ENTRIES], nsec, cursec, curcard;
    int sens_auto, sens_ticks;
    /* sensor reading in another process: one at a time */
    int sens_pending, sens_overdue, sens_quiet;
    unsigned long snap_gen, sens_gen, probe_gen;  /* which snapshot a job belongs to */
    long sens_start;
    unsigned long sens_serial;
    char sjson[64], sdone[64];
    Object *menuAuto;
    int snap_local;         /* 1: collected on this computer; 0: opened from a file, kept as it was */
    struct gi_incident incident;
    const char *entry;
    /* collection in another process */
    int collecting;
    long collect_start;
    char cjson[64], cdone[64];
    /* render test */
    int probing;
    struct gi_probe probe;
    int queue[GI_MODE_COUNT], qn, qi, qall;   /* modes still to test */
    /* comparison */
    gj *cmp;
    /* polling timer */
    struct MsgPort *tport;
    struct timerequest *treq;
    int tpending;
} G;

/*** Rows in a List *********************************************************/

struct lrow
{
    int level, severity;
    char *label, *value, *note;
};

static char *clean_dup(const char *s)
{
    char *d = strdup(s ? s : ""), *p;
    if (!d)
        return NULL;
    for (p = d; *p; p++)
        if ((unsigned char)*p < 0x20 || *p == 0x7f)
            *p = ' ';
    return d;
}

AROS_UFH3S(APTR, rowConstruct,
    AROS_UFHA(struct Hook *, h, A0),
    AROS_UFHA(APTR, pool, A2),
    AROS_UFHA(struct gi_row *, src, A1))
{
    AROS_USERFUNC_INIT
    struct lrow *r = calloc(1, sizeof(*r));
    (void)h; (void)pool;
    if (!r)
        return NULL;
    r->level = src->level;
    r->severity = src->severity;
    r->label = clean_dup(src->label);
    r->value = clean_dup(src->value);
    r->note = clean_dup(src->note);
    return r;
    AROS_USERFUNC_EXIT
}

AROS_UFH3S(void, rowDestruct,
    AROS_UFHA(struct Hook *, h, A0),
    AROS_UFHA(APTR, pool, A2),
    AROS_UFHA(struct lrow *, r, A1))
{
    AROS_USERFUNC_INIT
    (void)h; (void)pool;
    if (r)
    {
        free(r->label);
        free(r->value);
        free(r->note);
        free(r);
    }
    AROS_USERFUNC_EXIT
}

AROS_UFH3S(LONG, rowDisplay,
    AROS_UFHA(struct Hook *, h, A0),
    AROS_UFHA(char **, col, A2),
    AROS_UFHA(struct lrow *, r, A1))
{
    AROS_USERFUNC_INIT
    static char lbl[300], val[700];
    (void)h;
    if (!r)
    {
        col[0] = (char *)"\33bField";
        col[1] = (char *)"\33bValue";
        col[2] = (char *)"\33bSource or remark";
        return 0;
    }
    if (r->level == 0)
        snprintf(lbl, sizeof(lbl), "\33b%s%s", r->severity >= 2 ? "! " : "", r->label ? r->label : "");
    else
        snprintf(lbl, sizeof(lbl), "%s%s%s", r->level > 1 ? "    " : "  ", r->severity >= 2 ? "! " : "",
                 r->label ? r->label : "");
    if (r->severity >= 2)
        snprintf(val, sizeof(val), "\33b%s", r->value ? r->value : "");
    else if (r->severity == 1)
        snprintf(val, sizeof(val), "\33i%s", r->value ? r->value : "");
    else
        snprintf(val, sizeof(val), "%s", r->value ? r->value : "");
    col[0] = lbl;
    col[1] = val;
    col[2] = r->note ? r->note : (char *)"";
    return 0;
    AROS_USERFUNC_EXIT
}

static struct Hook constructHook, destructHook, displayHook;

/* Rows of the mode table: a test and its result in each mode */
#define MCOLS (1 + GI_MODE_COUNT)
struct mrow
{
    char *c[MCOLS];
};

AROS_UFH3S(APTR, mrowConstruct,
    AROS_UFHA(struct Hook *, h, A0),
    AROS_UFHA(APTR, pool, A2),
    AROS_UFHA(struct mrow *, src, A1))
{
    AROS_USERFUNC_INIT
    struct mrow *r = calloc(1, sizeof(*r));
    int i;
    (void)h; (void)pool;
    if (!r)
        return NULL;
    for (i = 0; i < MCOLS; i++)
        r->c[i] = clean_dup(src->c[i]);
    return r;
    AROS_USERFUNC_EXIT
}

AROS_UFH3S(void, mrowDestruct,
    AROS_UFHA(struct Hook *, h, A0),
    AROS_UFHA(APTR, pool, A2),
    AROS_UFHA(struct mrow *, r, A1))
{
    AROS_USERFUNC_INIT
    int i;
    (void)h; (void)pool;
    if (r)
    {
        for (i = 0; i < MCOLS; i++)
            free(r->c[i]);
        free(r);
    }
    AROS_USERFUNC_EXIT
}

AROS_UFH3S(LONG, mrowDisplay,
    AROS_UFHA(struct Hook *, h, A0),
    AROS_UFHA(char **, col, A2),
    AROS_UFHA(struct mrow *, r, A1))
{
    AROS_USERFUNC_INIT
    static char cell[MCOLS][120];
    int i;
    (void)h;
    if (!r)
    {
        col[0] = (char *)"\33bTest";
        for (i = 0; i < GI_MODE_COUNT; i++)
        {
            snprintf(cell[i + 1], sizeof(cell[i + 1]), "\33b%s", gi_mode_label(i));
            col[i + 1] = cell[i + 1];
        }
        return 0;
    }
    for (i = 0; i < MCOLS; i++)
    {
        const char *v = r->c[i] ? r->c[i] : "";
        snprintf(cell[i], sizeof(cell[i]), "%s%s", (i && !strncmp(v, "fail", 4)) ? "\33b" : "", v);
        col[i] = cell[i];
    }
    return 0;
    AROS_USERFUNC_EXIT
}

static struct Hook mconstructHook, mdestructHook, mdisplayHook;

static void add_row(void *ud, const struct gi_row *row)
{
    DoMethod((Object *)ud, MUIM_List_InsertSingle, (IPTR)row, MUIV_List_Insert_Bottom);
}

/*** Showing the snapshot ***************************************************/

static void set_status(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void set_status(const char *fmt, ...)
{
    static char buf[400];
    char *p;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    for (p = buf; *p; p++)
        if ((unsigned char)*p < 0x20)
            *p = ' ';
    set(G.status, MUIA_Text_Contents, (IPTR)buf);
}

static void show_section(void)
{
    set(G.rows, MUIA_List_Quiet, TRUE);
    DoMethod(G.rows, MUIM_List_Clear);
    if (G.snap && G.cursec == GI_SEC_CARD)
        gi_view_card(G.snap, G.curcard, add_row, G.rows);
    else if (G.snap && G.cursec >= 0)
        gi_view_section(G.snap, G.cursec, add_row, G.rows);
    set(G.rows, MUIA_List_Quiet, FALSE);
    if (G.detail)
        set(G.detail, MUIA_Text_Contents, (IPTR)"Select a row to see it in full.");
}

static void fill_sections(void)
{
    static char titles[MAX_ENTRIES][96];
    int s, keep = G.cursec, keepcard = G.curcard, activate = 0;
    set(G.sections, MUIA_List_Quiet, TRUE);
    DoMethod(G.sections, MUIM_List_Clear);
    G.nsec = 0;
    for (s = 0; s < GI_SEC_COUNT && G.nsec < MAX_ENTRIES; s++)
    {
        const gj *w = gj_get(G.snap, "warnings");
        int ncards = 1, k;
        if (!gi_section_present(G.snap, s))
            continue;
        if (s == GI_SEC_CARD)
            ncards = gi_adapter_count(G.snap) > 1 ? gi_adapter_count(G.snap) : 1;
        for (k = 0; k < ncards && G.nsec < MAX_ENTRIES; k++)
        {
            char *t = titles[G.nsec];
            if (s == GI_SEC_CARD && ncards > 1)
            {
                char name[90];
                gi_adapter_title(G.snap, k, name, sizeof(name));
                snprintf(t, sizeof(titles[0]), "%s", name);
            }
            else if (s == GI_SEC_SUMMARY && w && w->count)
                snprintf(t, sizeof(titles[0]), "%s (%lu)", gi_section_title(s), (unsigned long)w->count);
            else if (s == GI_SEC_ADAPTERS && gj_path(G.snap, "pci.display_controllers"))
                snprintf(t, sizeof(titles[0]), "%s (%lu)", gi_section_title(s),
                         (unsigned long)gj_path(G.snap, "pci.display_controllers")->count);
            else if (s == GI_SEC_SENSORS && gj_path(G.snap, "sensors.objects"))
            {
                const gj *o;
                unsigned long n = 0;
                for (o = gj_path(G.snap, "sensors.objects")->first; o; o = o->next)
                    if (!gj_get_s(o, "name") || strcmp(gj_get_s(o, "name"), "virgl.hidd"))
                        n++;
                snprintf(t, sizeof(titles[0]), "%s (%lu)", gi_section_title(s), n);
            }
            else
                snprintf(t, sizeof(titles[0]), "%s", gi_section_title(s));
            if (s == keep && (s != GI_SEC_CARD || ncards == 1 || k == keepcard))
                activate = G.nsec;
            G.secmap[G.nsec] = s;
            G.cardmap[G.nsec] = (s == GI_SEC_CARD && ncards > 1) ? k : -1;
            DoMethod(G.sections, MUIM_List_InsertSingle, (IPTR)t, MUIV_List_Insert_Bottom);
            G.nsec++;
        }
    }
    set(G.sections, MUIA_List_Quiet, FALSE);
    G.cursec = G.nsec ? G.secmap[activate] : -1;
    G.curcard = G.nsec ? G.cardmap[activate] : -1;
    nnset(G.sections, MUIA_List_Active, activate);
    show_section();
}

static void show_snapshot(void)
{
    const gj *w = gj_get(G.snap, "warnings"), *x;
    unsigned long warnings = 0, notes;
    for (x = w ? w->first : NULL; x; x = x->next)
    {
        const char *sev = gj_get_s(x, "severity");
        if (sev && strcmp(sev, "info"))
            warnings++;
    }
    notes = (w ? (unsigned long)w->count : 0ul) - warnings;
    fill_sections();
    set_status("%s. %lu warning%s, %lu note%s.%s", G.snap_origin, warnings, warnings == 1 ? "" : "s", notes,
               notes == 1 ? "" : "s", gj_get(G.snap, "probe") ? "" : " Passive: no OpenGL was used.");
}

static void busy_buttons(void);

/* local: collected here. A report opened from a file is another
   computer's or another moment's: its sensors are not read again and no
   render test is added to it. */
static void replace_snapshot(gj *r, const char *origin, int local)
{
    gj_free(G.snap);
    G.snap = r;
    G.snap_local = local;
    G.snap_gen++;   /* jobs started for the previous snapshot no longer write into this one */
    snprintf(G.snap_origin, sizeof(G.snap_origin), "%s", origin);
    busy_buttons();
    show_snapshot();
}

/*** Timer for polling ******************************************************/

static void arm_timer(void)
{
    if (!G.treq || G.tpending)
        return;
    G.treq->tr_node.io_Command = TR_ADDREQUEST;
    G.treq->tr_time.tv_secs = 0;
    G.treq->tr_time.tv_micro = 250000;
    SendIO((struct IORequest *)G.treq);
    G.tpending = 1;
}

/*** Collection in another process ******************************************/

static void busy_buttons(void)
{
    set(G.btnCollect, MUIA_Disabled, G.collecting || G.probing);
    set(G.btnProbe, MUIA_Disabled, G.collecting || (!G.snap_local && !G.probing));
    if (G.dTest)
    {
        set(G.dTest, MUIA_Disabled, G.collecting || G.probing || !G.snap_local);
        set(G.dAll, MUIA_Disabled, G.collecting || G.probing || !MODES_SUPPORTED || !G.snap_local);
        set(G.dStop, MUIA_Disabled, !G.probing);
    }
}

int gi_gui_program(char *buf, size_t len)
{
    char name[108];
    if (!NameFromLock(GetProgramDir(), (STRPTR)buf, (LONG)len))
        return 0;
    if (Cli() && GetProgramName((STRPTR)name, sizeof(name)))
        AddPart((STRPTR)buf, FilePart((CONST_STRPTR)name), (LONG)len);
    else
        AddPart((STRPTR)buf, FilePart((CONST_STRPTR)FindTask(NULL)->tc_Node.ln_Name), (LONG)len);
    return 1;
}

static void collect_inprocess(void)
{
    struct gi_options opts;
    gj *r;
    memset(&opts, 0, sizeof(opts));
    opts.entry = G.entry;
    opts.incident = G.incident;
    set(G.app, MUIA_Application_Sleep, TRUE);
    r = gi_collect(&opts, NULL, NULL);
    set(G.app, MUIA_Application_Sleep, FALSE);
    if (r)
    {
        char origin[80];
        snprintf(origin, sizeof(origin), "Collected %s (in the window's process)",
                 gj_sval(gj_path(r, "capture.time")) ? gj_sval(gj_path(r, "capture.time")) : "");
        replace_snapshot(r, origin, 1);
    }
}

static void start_collect(void)
{
    char prog[300], cmd[600];
    BPTR in, out;
    if (G.collecting || G.probing)
        return;
    if (!gi_gui_program(prog, sizeof(prog)))
    {
        collect_inprocess();
        return;
    }
    snprintf(G.cjson, sizeof(G.cjson), "T:GPUInfo-snap-%08lx.json", (unsigned long)(IPTR)FindTask(NULL));
    snprintf(G.cdone, sizeof(G.cdone), "T:GPUInfo-snap-%08lx.done", (unsigned long)(IPTR)FindTask(NULL));
    DeleteFile((CONST_STRPTR)G.cjson);
    DeleteFile((CONST_STRPTR)G.cdone);
    snprintf(cmd, sizeof(cmd), "\"%s\" JSON QUIET ENTRY=%s REPORT=\"%s\" DONEFILE=\"%s\"", prog, G.entry, G.cjson,
             G.cdone);
    in = Open((CONST_STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((CONST_STRPTR)"NIL:", MODE_NEWFILE);
    if (SystemTags((CONST_STRPTR)cmd, SYS_Input, (IPTR)in, SYS_Output, (IPTR)out, SYS_Asynch, TRUE,
                   NP_StackSize, 262144, TAG_DONE) == -1)
    {
        if (in)
            Close(in);
        if (out)
            Close(out);
        collect_inprocess();
        return;
    }
    G.collecting = 1;
    G.collect_start = gi_now_ms();
    busy_buttons();
    set_status("Collecting... (the snapshot shown stays until the new one is complete)");
    arm_timer();
}

static void poll_collect(void)
{
    char rc[32], err[300];
    BPTR l;
    gj *r;
    if (!G.collecting)
        return;
    if (!(l = Lock((CONST_STRPTR)G.cdone, SHARED_LOCK)))
    {
        if (gi_now_ms() - G.collect_start > 60000)
        {
            G.collecting = 0;
            busy_buttons();
            set_status("The collection did not finish within 60 s; the snapshot shown is kept. "
                       "A driver may be hanging.");
        }
        return;
    }
    UnLock(l);
    G.collecting = 0;
    busy_buttons();
    gi_read_small_file(G.cdone, rc, sizeof(rc));
    DeleteFile((CONST_STRPTR)G.cdone);
    r = gi_load_report(G.cjson, err, sizeof(err));
    DeleteFile((CONST_STRPTR)G.cjson);
    if (!r)
    {
        set_status("The collection failed (%s, %s); the snapshot shown is kept.", rc, err);
        return;
    }
    gi_set_incident(r, &G.incident);
    gi_analyse(r);
    {
        char origin[80];
        snprintf(origin, sizeof(origin), "Collected %s",
                 gj_sval(gj_path(r, "capture.time")) ? gj_sval(gj_path(r, "capture.time")) : "");
        replace_snapshot(r, origin, 1);
    }
}

/*** Files *******************************************************************/

static struct Window *intui_window(Object *win)
{
    struct Window *w = NULL;
    get(win, MUIA_Window_Window, &w);
    return w;
}

int gi_gui_ask_file(Object *win, const char *title, int save, const char *initial, char *out, size_t len)
{
    struct FileRequester *fr;
    int ok = 0;
    if (!AslBase)
        return 0;
    fr = AllocAslRequestTags(ASL_FileRequest, ASLFR_TitleText, (IPTR)title, ASLFR_DoSaveMode, save,
                             ASLFR_InitialFile, (IPTR)initial, ASLFR_InitialDrawer, (IPTR)"RAM:", TAG_DONE);
    if (!fr)
        return 0;
    set(G.app, MUIA_Application_Sleep, TRUE);
    if (AslRequestTags(fr, ASLFR_Window, (IPTR)intui_window(win), TAG_DONE) && fr->fr_File && fr->fr_File[0])
    {
        snprintf(out, len, "%s", fr->fr_Drawer ? (const char *)fr->fr_Drawer : "");
        AddPart((STRPTR)out, fr->fr_File, (LONG)len);
        ok = 1;
    }
    set(G.app, MUIA_Application_Sleep, FALSE);
    FreeAslRequest(fr);
    return ok;
}

static int ends_with(const char *s, const char *suffix)
{
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && !strcasecmp(s + a - b, suffix);
}

/* name.json: JSON only; name.txt: text only; anything else: both */
static void save_report(const gj *r, const char *path, char *msg, size_t msglen)
{
    char err[240], p2[300];
    size_t len;
    char *text;
    int json = ends_with(path, ".json"), txt = ends_with(path, ".txt"), ok = 1;
    msg[0] = 0;
    if (!txt)
    {
        snprintf(p2, sizeof(p2), json ? "%s" : "%s.json", path);
        text = gj_to_string(r, 2, &len);
        if (!text || !gi_save_file(p2, text, len, err, sizeof(err)))
        {
            snprintf(msg, msglen, "Not saved: %s", text ? err : "out of memory");
            ok = 0;
        }
        free(text);
    }
    if (ok && !json)
    {
        snprintf(p2, sizeof(p2), txt ? "%s" : "%s.txt", path);
        text = gi_text_report(r, &len);
        if (!text || !gi_save_file(p2, text, len, err, sizeof(err)))
        {
            snprintf(msg, msglen, "Not saved: %s", text ? err : "out of memory");
            ok = 0;
        }
        free(text);
    }
    if (ok)
    {
        if (json || txt)
            snprintf(msg, msglen, "Saved %s", path);
        else
            snprintf(msg, msglen, "Saved %s.json and %s.txt", path, path);
    }
}

static void do_save(void)
{
    char path[300], msg[700];
    if (!gi_gui_ask_file(G.win, "Save GPUInfo report (name.json, name.txt, or a name for both)", 1, "gpuinfo-report",
                  path, sizeof(path)))
        return;
    save_report(G.snap, path, msg, sizeof(msg));
    set_status("%s", msg);
}

static void do_open(void)
{
    char path[300], err[300];
    gj *r;
    /* a collection or render test running belongs to the snapshot shown */
    if (G.collecting || G.probing)
    {
        set_status("Wait until the %s has finished (or stop it), then open the report.",
                   G.collecting ? "collection" : "render test");
        return;
    }
    if (!gi_gui_ask_file(G.win, "Open a GPUInfo report (.json)", 0, "", path, sizeof(path)))
        return;
    if (!(r = gi_load_report(path, err, sizeof(err))))
    {
        set_status("Not opened: %s. The snapshot shown is unchanged.", err);
        return;
    }
    gi_analyse(r);
    {
        char origin[360];
        snprintf(origin, sizeof(origin), "Opened %s (captured %s)", path,
                 gj_sval(gj_path(r, "capture.time")) ? gj_sval(gj_path(r, "capture.time")) : "?");
        replace_snapshot(r, origin, 0);
    }
}

/*** Clipboard ***************************************************************/

static int to_clipboard(const char *text, size_t len)
{
    struct IFFHandle *iff;
    int ok = 0;
    if (!IFFParseBase || !(iff = AllocIFF()))
        return 0;
    if ((iff->iff_Stream = (IPTR)OpenClipboard(0)))
    {
        InitIFFasClip(iff);
        if (!OpenIFF(iff, IFFF_WRITE))
        {
            if (!PushChunk(iff, MAKE_ID('F', 'T', 'X', 'T'), ID_FORM, IFFSIZE_UNKNOWN) &&
                !PushChunk(iff, 0, MAKE_ID('C', 'H', 'R', 'S'), IFFSIZE_UNKNOWN))
            {
                ok = WriteChunkBytes(iff, (APTR)text, (LONG)len) == (LONG)len;
                PopChunk(iff);
                PopChunk(iff);
            }
            CloseIFF(iff);
        }
        CloseClipboard((struct ClipboardHandle *)iff->iff_Stream);
    }
    FreeIFF(iff);
    return ok;
}

struct tbuf
{
    char *p;
    size_t len, cap;
};

static void tb_row(void *ud, const struct gi_row *r)
{
    struct tbuf *t = ud;
    char line[1400];
    size_t n;
    if (r->level == 0)
        snprintf(line, sizeof(line), "%s%s%s\n", r->label, *r->value ? ": " : "", r->value);
    else
        snprintf(line, sizeof(line), "  %-26s %s%s%s%s\n", r->label, r->value, *r->note ? "  (" : "", r->note,
                 *r->note ? ")" : "");
    n = strlen(line);
    if (t->len + n + 1 > t->cap)
    {
        size_t cap = t->cap ? t->cap * 2 : 4096;
        char *np;
        while (cap < t->len + n + 1)
            cap *= 2;
        if (!(np = realloc(t->p, cap)))
            return;
        t->p = np;
        t->cap = cap;
    }
    memcpy(t->p + t->len, line, n + 1);
    t->len += n;
}

static void do_copy(int all)
{
    char *text;
    size_t len = 0;
    struct tbuf t = { NULL, 0, 0 };
    if (all)
        text = gi_text_report(G.snap, &len);
    else
    {
        if (G.cursec < 0)
            return;
        if (G.cursec == GI_SEC_CARD)
            gi_view_card(G.snap, G.curcard, tb_row, &t);
        else
            gi_view_section(G.snap, G.cursec, tb_row, &t);
        text = t.p;
        len = t.len;
    }
    if (text && to_clipboard(text, len))
        set_status("Copied %s to the clipboard (%lu bytes).", all ? "the whole report" : gi_section_title(G.cursec),
                   (unsigned long)len);
    else
        set_status("Nothing was copied: the clipboard could not be written.");
    free(text);
}

/* The selected row, as "label: value" */
static void copy_row(void)
{
    struct lrow *r = NULL;
    char buf[1100];
    DoMethod(G.rows, MUIM_List_GetEntry, MUIV_List_GetEntry_Active, (IPTR)&r);
    if (!r)
    {
        set_status("Select a row first, then copy it.");
        return;
    }
    snprintf(buf, sizeof(buf), "%s%s%s", r->label ? r->label : "", (r->label && *r->label) ? ": " : "",
             r->value ? r->value : "");
    if (to_clipboard(buf, strlen(buf)))
        set_status("Copied: %s", buf);
    else
        set_status("Nothing was copied: the clipboard could not be written.");
}

/*** Sensor updates *********************************************************/

/* Put a newer sensor reading into the snapshot shown, as one consistent
   set (sensors, which driver exposes them, the VirGL provider); the rest
   of the snapshot stays */
static void apply_sensors(gj *set, int quiet)
{
    const char *at;
    long long took = -1;
    if (!gi_apply_sensor_set(G.snap, set))
    {
        if (!quiet)
            set_status("The sensor reading could not be used.");
        return;
    }
    gi_analyse(G.snap);
    if (G.cursec == GI_SEC_CARD || G.cursec == GI_SEC_SENSORS || G.cursec == GI_SEC_VIRGL)
    {
        IPTR act = 0;
        get(G.rows, MUIA_List_Active, &act);
        show_section();
        if ((LONG)act >= 0)
            nnset(G.rows, MUIA_List_Active, act);
    }
    if (quiet)
        return;
    at = gj_sval(gj_path(G.snap, "sensors.read_at"));
    gj_get_i(gj_get(G.snap, "sensors"), "read_duration_ms", &took);
    if (at && strlen(at) > 11)
        at += 11;   /* the time of day */
    if (took >= 0)
        set_status("%s. Sensors read again at %s (the drivers took %lld ms).", G.snap_origin, at ? at : "?", took);
    else
        set_status("%s. Sensors read again at %s.", G.snap_origin, at ? at : "?");
}

/* Read the sensors again in a process of its own: the window keeps
   working while the drivers answer, however long they take. Only one
   reading runs at a time: a reading that does not finish is reported
   after 20 s, and no other is started until it has ended, so a sensor
   driver that never answers costs one waiting process, not one every
   2 seconds. */
static void update_sensors(int quiet)
{
    char prog[300], cmd[700];
    BPTR in, out;
    if (G.collecting || !G.snap || !gj_get(G.snap, "pci"))
        return;
    if (!G.snap_local)
    {
        if (!quiet)
            set_status("The report shown was opened from a file, so its sensors stay as saved. "
                       "Collect a new snapshot to read this computer's sensors.");
        return;
    }
    if (G.sens_pending)
    {
        if (!quiet)
            set_status("The sensors are still being read (for %ld s now); a new reading starts when it ends.",
                       (gi_now_ms() - G.sens_start) / 1000);
        return;
    }
    if (!gi_gui_program(prog, sizeof(prog)))
    {
        gj *set = gi_collect_sensors();   /* no program file to start: read here */
        if (set)
            apply_sensors(set, quiet);
        else if (!quiet)
            set_status("The sensors could not be read.");
        gj_free(set);
        return;
    }
    G.sens_serial++;
    snprintf(G.sjson, sizeof(G.sjson), "T:GPUInfo-sens-%08lx-%lu.json", (unsigned long)(IPTR)FindTask(NULL),
             G.sens_serial);
    snprintf(G.sdone, sizeof(G.sdone), "T:GPUInfo-sens-%08lx-%lu.done", (unsigned long)(IPTR)FindTask(NULL),
             G.sens_serial);
    DeleteFile((CONST_STRPTR)G.sjson);
    DeleteFile((CONST_STRPTR)G.sdone);
    snprintf(cmd, sizeof(cmd), "\"%s\" SENSORS QUIET REPORT=\"%s\" DONEFILE=\"%s\"", prog, G.sjson, G.sdone);
    in = Open((CONST_STRPTR)"NIL:", MODE_OLDFILE);
    out = Open((CONST_STRPTR)"NIL:", MODE_NEWFILE);
    if (SystemTags((CONST_STRPTR)cmd, SYS_Input, (IPTR)in, SYS_Output, (IPTR)out, SYS_Asynch, TRUE,
                   NP_StackSize, 262144, TAG_DONE) == -1)
    {
        if (in)
            Close(in);
        if (out)
            Close(out);
        if (!quiet)
            set_status("The sensor reading could not be started.");
        return;
    }
    G.sens_pending = 1;
    G.sens_overdue = 0;
    G.sens_quiet = quiet;
    G.sens_gen = G.snap_gen;
    G.sens_start = gi_now_ms();
    arm_timer();
}

static void poll_sensors(void)
{
    char err[300];
    const char *at;
    BPTR l;
    gj *set;
    if (!G.sens_pending)
        return;
    if (!(l = Lock((CONST_STRPTR)G.sdone, SHARED_LOCK)))
    {
        /* say so once; keep waiting for this process to end */
        if (!G.sens_overdue && gi_now_ms() - G.sens_start > 20000)
        {
            G.sens_overdue = 1;
            at = gj_sval(gj_path(G.snap, "sensors.read_at"));
            set_status("Reading the sensors did not finish within 20 s; the values shown were read %s. A sensor "
                       "driver may be hanging; no new reading starts until this one ends.",
                       at ? at : "with the snapshot");
        }
        return;
    }
    UnLock(l);
    G.sens_pending = 0;
    DeleteFile((CONST_STRPTR)G.sdone);
    set = gi_load_sensors(G.sjson, err, sizeof(err));
    DeleteFile((CONST_STRPTR)G.sjson);
    if (set && G.snap_local && G.sens_gen == G.snap_gen)
        apply_sensors(set, G.sens_quiet && !G.sens_overdue);
    else if (set && !G.sens_quiet)
        set_status("A sensor reading ended after the report shown was replaced; it was not used.");
    else if (!set && !G.sens_quiet)
        set_status("The sensors could not be read: %s.", err);
    gj_free(set);
}

/*** Incident notes **********************************************************/

static const char *presentations[] = { "Not given", "In a window", "Full screen", NULL };

static void notes_open(void)
{
    set(G.nApp, MUIA_String_Contents, (IPTR)G.incident.application);
    set(G.nVer, MUIA_String_Contents, (IPTR)G.incident.app_version);
    set(G.nSym, MUIA_String_Contents, (IPTR)G.incident.symptom);
    set(G.nSteps, MUIA_String_Contents, (IPTR)G.incident.steps);
    set(G.nPres, MUIA_Cycle_Active, !strcmp(G.incident.presentation, "window") ? 1 :
        !strcmp(G.incident.presentation, "fullscreen") ? 2 : 0);
    set(G.nwin, MUIA_Window_Open, TRUE);
    set(G.nwin, MUIA_Window_ActiveObject, (IPTR)G.nApp);
}

static void notes_apply(void)
{
    STRPTR s = NULL;
    IPTR act = 0;
#define TAKE(obj, field) s = NULL; get(obj, MUIA_String_Contents, &s); \
    snprintf(G.incident.field, sizeof(G.incident.field), "%s", s ? (const char *)s : "")
    TAKE(G.nApp, application);
    TAKE(G.nVer, app_version);
    TAKE(G.nSym, symptom);
    TAKE(G.nSteps, steps);
#undef TAKE
    get(G.nPres, MUIA_Cycle_Active, &act);
    snprintf(G.incident.presentation, sizeof(G.incident.presentation), "%s",
             act == 1 ? "window" : act == 2 ? "fullscreen" : "");
    set(G.nwin, MUIA_Window_Open, FALSE);
    if (G.snap)
    {
        gi_set_incident(G.snap, &G.incident);
        gi_analyse(G.snap);
        show_snapshot();
    }
}

/*** Render test *************************************************************/

static void diag_refresh(void);

/* The passive report goes to disk before anything opens OpenGL */
static int save_passive(char *saved, size_t len)
{
    char err[240], *text;
    size_t tlen;
    if (!(text = gj_to_string(G.snap, 2, &tlen)))
        return 0;
    snprintf(saved, len, "PROGDIR:GPUInfo-passive.json");
    if (!gi_save_file(saved, text, tlen, err, sizeof(err)))
    {
        snprintf(saved, len, "T:GPUInfo-passive.json");
        if (!gi_save_file(saved, text, tlen, err, sizeof(err)))
        {
            free(text);
            set_status("The passive report could not be saved (%s). The render test was not started.", err);
            return 0;
        }
    }
    free(text);
    return 1;
}

static void diag_status(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void diag_status(const char *fmt, ...)
{
    static char buf[400];
    va_list ap;
    if (!G.dStatus)
        return;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    set(G.dStatus, MUIA_Text_Contents, (IPTR)buf);
}

static int start_mode(int mode)
{
    char err[240];
    if (!gi_probe_start(&G.probe, 120, mode, err, sizeof(err)))
    {
        set_status("The render test could not be started: %s", err);
        diag_status("The render test could not be started: %s", err);
        return 0;
    }
    G.probing = 1;
    G.probe_gen = G.snap_gen;
    busy_buttons();
    set_status("Render test running (%s)...", gi_mode_label(mode));
    diag_status("Testing: %s...", gi_mode_label(mode));
    arm_timer();
    return 1;
}

/* Runs the queued modes one after another */
static void start_queue(const int *modes, int n, int all)
{
    char saved[300];
    int i;
    if (G.collecting || G.probing || n < 1 || !G.snap_local)
        return;
    if (!save_passive(saved, sizeof(saved)))
        return;
    for (i = 0; i < n && i < GI_MODE_COUNT; i++)
        G.queue[i] = modes[i];
    G.qn = i;
    G.qi = 0;
    G.qall = all;
    if (start_mode(G.queue[G.qi]))
    {
        if (all)
        {
            gj_remove(G.snap, "probe_modes");
            gj_remove(G.snap, "probe_modes_note");
        }
        G.qi++;
    }
    else
        G.qn = 0;
}

static void start_probe(void)
{
    static const int sys[1] = { GI_MODE_SYSTEM };
    LONG ok;
    if (G.collecting || G.probing)
        return;
    if (!G.snap_local)
    {
        set_status("The render test runs on this computer and is not added to an opened report. "
                   "Collect a new snapshot first.");
        return;
    }
    ok = MUI_Request(G.app, G.win, 0, (CONST_STRPTR)"GPUInfo render test", (CONST_STRPTR)"_Run|_Cancel",
                     (CONST_STRPTR)"The render test opens a small window on this screen and creates its own\n"
                     "OpenGL context. It checks colours, blending, clipping, textures, resizing\n"
                     "and what the window shows.\n\n"
                     "The passive report is saved first in GPUInfo's drawer\n"
                     "(GPUInfo-passive.json, or in T: if the drawer cannot be written).\n"
                     "If the graphics driver stops the system, that file remains.\n\n"
                     "The test writes its own result to ENV:VirGL-Status. Its results\n"
                     "describe the test's context, not the program you are reporting.", NULL);
    if (ok != 1)
        return;
    start_queue(sys, 1, 0);
}

static void finish_probe(int cancelled)
{
    const char *st, *ff;
    int done_mode = G.probe.mode;
    G.probing = 0;
    if (G.probe_gen != G.snap_gen)
    {
        /* the report shown is another one now: the result is not its */
        gj *scratch = gj_obj();
        gi_probe_finish(&G.probe, scratch, cancelled);
        gj_free(scratch);
        G.qn = 0;
        busy_buttons();
        set_status("The render test ended after the report shown was replaced; its result was not added.");
        return;
    }
    gi_probe_finish(&G.probe, G.snap, cancelled);
    if (cancelled)
        G.qn = 0;
    else if (G.qall && done_mode == GI_MODE_SYSTEM)
    {
        char why[300];
        gj_remove(G.snap, "probe_modes_note");
        if (gi_modes_worth_running(G.snap, why, sizeof(why)))
        {
            G.queue[1] = GI_MODE_SCANOUT3;
            G.queue[2] = GI_MODE_SCANOUT2;
            G.queue[3] = GI_MODE_OFF;
            G.qn = 4;
        }
        else
        {
            gj_put(G.snap, "probe_modes_note", gj_strf("Other modes not run: %s.", why));
            G.qn = 0;
        }
    }
    if (G.qi < G.qn && start_mode(G.queue[G.qi]))
    {
        G.qi++;
        gi_analyse(G.snap);
        diag_refresh();
        return;
    }
    G.qn = 0;
    busy_buttons();
    gi_analyse(G.snap);
    G.cursec = GI_SEC_PROBE;
    show_snapshot();
    diag_refresh();
    st = gj_sval(gj_path(G.snap, "probe.status"));
    ff = gj_sval(gj_path(G.snap, "probe.first_failure"));
    if (cancelled)
        set_status("Stopped waiting for the render test.");
    else if (done_mode == GI_MODE_SYSTEM)
        set_status("Render test: %s%s%s", st ? st : "?", ff ? ": " : "", ff ? ff : "");
    else
        set_status("Render test done (%s).", gi_mode_label(done_mode));
    diag_status("%s", cancelled ? "Stopped." : "Done. Results below.");
}

static void poll_probe(void)
{
    if (!G.probing)
        return;
    if (gi_probe_poll(&G.probe))
        finish_probe(0);
    else
    {
        set_status("Render test running (%s): %s", gi_mode_label(G.probe.mode), G.probe.last);
        diag_status("Testing %s: %s", gi_mode_label(G.probe.mode), G.probe.last);
    }
}

/*** OpenGL diagnostics window **********************************************/

static const char *mode_cycle[GI_MODE_COUNT + 1];

static const gj *run_of_mode(int mode)
{
    const gj *x;
    if (mode == GI_MODE_SYSTEM)
        return gj_get(G.snap, "probe");
    for (x = gj_get(G.snap, "probe_modes") ? gj_get(G.snap, "probe_modes")->first : NULL; x; x = x->next)
        if (gi_mode_from_key(gj_get_s(x, "mode")) == mode)
            return x;
    return NULL;
}

static const gj *test_of(const gj *run, const char *name)
{
    const gj *t;
    for (t = gj_get(run, "tests") ? gj_get(run, "tests")->first : NULL; t; t = t->next)
        if (gj_get_s(t, "name") && !strcmp(gj_get_s(t, "name"), name))
            return t;
    return NULL;
}

static void cell_for(const gj *run, const char *name, char *out, size_t len)
{
    const gj *t = test_of(run, name), *v;
    const char *res;
    if (!run)
    {
        snprintf(out, len, "-");
        return;
    }
    if (!t)
    {
        snprintf(out, len, "not run");
        return;
    }
    res = gj_get_s(t, "result");
    v = gj_get(t, "frame_ms_avg");
    if (!strcmp(name, "frame-time") && v && v->type == GJ_REAL && v->s)
        snprintf(out, len, "%s ms", v->s);
    else
        snprintf(out, len, "%s", res ? res : "?");
}

static void scanout_cell(const gj *run, char *out, size_t len)
{
    const gj *so = gj_get(run, "scanout");
    const char *q = gj_get_s(so, "query");
    long long b = 0;
    if (!run)
        snprintf(out, len, "-");
    else if (!q || strcmp(q, "ok"))
        snprintf(out, len, "unknown");
    else if (!gj_is_true(gj_get(so, "active")))
        snprintf(out, len, "not used");
    else
    {
        gj_get_i(so, "buffers", &b);
        snprintf(out, len, "%lld buffers, %s", b, gj_is_true(gj_get(so, "on_plane")) ? "plane" : "composited");
    }
}

static void add_mrow(const char *label, char cells[GI_MODE_COUNT][80])
{
    struct mrow m;
    int i;
    m.c[0] = (char *)label;
    for (i = 0; i < GI_MODE_COUNT; i++)
        m.c[i + 1] = cells[i];
    DoMethod(G.dMatrix, MUIM_List_InsertSingle, (IPTR)&m, MUIV_List_Insert_Bottom);
}

/* Breaks paragraphs at word boundaries: Floattext in a Listview loses the
   last letters of a line under the scroller */
static void wrap_text(const char *in, char *out, size_t len, int width)
{
    size_t o = 0;
    int col = 0;
    while (*in && o + 2 < len)
    {
        const char *w = in;
        int n;
        if (*in == '\n')
        {
            out[o++] = '\n';
            col = 0;
            in++;
            continue;
        }
        if (*in == ' ')
        {
            in++;
            continue;
        }
        while (*w && *w != ' ' && *w != '\n')
            w++;
        n = (int)(w - in);
        if (col && col + 1 + n > width)
        {
            out[o++] = '\n';
            col = 0;
        }
        else if (col)
        {
            out[o++] = ' ';
            col++;
        }
        while (in < w && o + 2 < len)
        {
            out[o++] = *in++;
            col++;
        }
    }
    out[o] = 0;
}

static void diag_refresh(void)
{
    static char info[600], dtext[3000];
    char cells[GI_MODE_COUNT][80];
    const gj *runs[GI_MODE_COUNT], *p, *d, *x, *t;
    int m, any = 0;
    if (!G.dwin)
        return;
    for (m = 0; m < GI_MODE_COUNT; m++)
        if ((runs[m] = run_of_mode(m)))
            any = 1;
    p = runs[GI_MODE_SYSTEM];
    if (p && gj_get_s(p, "renderer"))
        snprintf(info, sizeof(info), "Renderer: %s, OpenGL %s.%s", gj_get_s(p, "renderer"),
                 gj_get_s(p, "version") ? gj_get_s(p, "version") : "?",
                 MODES_SUPPORTED ? "" : " This system has no scan-out switches.");
    else
        snprintf(info, sizeof(info), "No render test yet.%s",
                 MODES_SUPPORTED ? "" : " This system has no scan-out switches.");
    set(G.dInfo, MUIA_Text_Contents, (IPTR)info);

    set(G.dMatrix, MUIA_List_Quiet, TRUE);
    DoMethod(G.dMatrix, MUIM_List_Clear);
    if (any)
    {
        const gj *order = NULL;
        for (m = 0; m < GI_MODE_COUNT; m++)
        {
            const char *st = gj_get_s(runs[m], "status");
            snprintf(cells[m], sizeof(cells[m]), "%s", runs[m] ? (st ? st : "?") : "-");
            if (!order && runs[m] && gj_get(runs[m], "tests"))
                order = runs[m];
        }
        add_mrow("Result", cells);
        for (m = 0; m < GI_MODE_COUNT; m++)
            scanout_cell(runs[m], cells[m], sizeof(cells[m]));
        add_mrow("Scan-out", cells);
        for (t = order ? gj_get(order, "tests")->first : NULL; t; t = t->next)
        {
            const char *name = gj_get_s(t, "name");
            if (!name)
                continue;
            for (m = 0; m < GI_MODE_COUNT; m++)
                cell_for(runs[m], name, cells[m], sizeof(cells[m]));
            add_mrow(name, cells);
        }
    }
    set(G.dMatrix, MUIA_List_Quiet, FALSE);

    dtext[0] = 0;
    d = gj_get(G.snap, "render_diagnosis");
    for (x = d ? d->first : NULL; x; x = x->next)
    {
        size_t l = strlen(dtext);
        snprintf(dtext + l, sizeof(dtext) - l, "%s%s", l ? "\n\n" : "", gj_get_s(x, "text") ? gj_get_s(x, "text") : "");
    }
    if (gj_get_s(G.snap, "probe_modes_note"))
    {
        size_t l = strlen(dtext);
        snprintf(dtext + l, sizeof(dtext) - l, "%s%s", l ? "\n\n" : "", gj_get_s(G.snap, "probe_modes_note"));
    }
    if (!dtext[0])
        snprintf(dtext, sizeof(dtext), "%s", any ? (MODES_SUPPORTED ?
                 "Nothing to add. Test all modes compares the current settings with scan-out on and off." :
                 "This system's OpenGL has no scan-out switches, so only the current settings can be tested.") :
                 "Test all modes runs the test in the current settings first, then with scan-out on and off "
                 "when that can show a difference. Each run is a separate process.\n\n"
                 "The modes apply only to the test or the program started here. ENV: and ENVARC: are not "
                 "changed.");
    {
        static char wrapped[3200];
        wrap_text(dtext, wrapped, sizeof(wrapped), 76);
        set(G.dDiag, MUIA_Floattext_Text, (IPTR)wrapped);
    }
}

static void diag_open(void)
{
    busy_buttons();
    set(G.dwin, MUIA_Window_Open, TRUE);
    /* after opening: the text is wrapped to the width it really has */
    diag_refresh();
}

static void diag_test(int all)
{
    IPTR act = 0;
    if (all)
    {
        static const int sys[1] = { GI_MODE_SYSTEM };
        start_queue(sys, 1, 1);
        return;
    }
    get(G.dMode, MUIA_Cycle_Active, &act);
    {
        int one[1];
        one[0] = (int)act;
        start_queue(one, 1, 0);
    }
}

static void diag_start(void)
{
    STRPTR prog = NULL, args = NULL;
    IPTR act = 0;
    char msg[400];
    get(G.dProg, MUIA_String_Contents, &prog);
    get(G.dArgs, MUIA_String_Contents, &args);
    get(G.dMode, MUIA_Cycle_Active, &act);
    gi_launch((const char *)prog, (const char *)args, (int)act, msg, sizeof(msg));
    diag_status("%s", msg);
}

/*** Comparison **************************************************************/

static void compare_show(void)
{
    const gj *ch = gj_get(G.cmp, "changes"), *n = gj_get(G.cmp, "notes"), *x;
    struct gi_row r;
    char lbl[200], val[600];
    static char st[300];
    set(G.crows, MUIA_List_Quiet, TRUE);
    DoMethod(G.crows, MUIM_List_Clear);
    for (x = ch ? ch->first : NULL; x; x = x->next)
    {
        snprintf(lbl, sizeof(lbl), "%s: %s", gj_get_s(x, "group") ? gj_get_s(x, "group") : "?",
                 gj_get_s(x, "subject") ? gj_get_s(x, "subject") : "?");
        snprintf(val, sizeof(val), "%s: %s -> %s", gj_get_s(x, "field") ? gj_get_s(x, "field") : "?",
                 gj_get_s(x, "good") ? gj_get_s(x, "good") : "?", gj_get_s(x, "bad") ? gj_get_s(x, "bad") : "?");
        r.level = 1;
        r.severity = 0;
        r.label = lbl;
        r.value = val;
        r.note = gj_get_s(x, "note") ? gj_get_s(x, "note") : "";
        DoMethod(G.crows, MUIM_List_InsertSingle, (IPTR)&r, MUIV_List_Insert_Bottom);
    }
    for (x = n ? n->first : NULL; x; x = x->next)
    {
        r.level = 0;
        r.severity = 1;
        r.label = "Note";
        r.value = gj_sval(x) ? gj_sval(x) : "";
        r.note = "";
        DoMethod(G.crows, MUIM_List_InsertSingle, (IPTR)&r, MUIV_List_Insert_Bottom);
    }
    set(G.crows, MUIA_List_Quiet, FALSE);
    snprintf(st, sizeof(st), "Good: report of %s.  Bad: the snapshot shown (%s).  %lu difference%s.",
             gj_sval(gj_path(G.cmp, "good.time")) ? gj_sval(gj_path(G.cmp, "good.time")) : "?",
             gj_sval(gj_path(G.cmp, "bad.time")) ? gj_sval(gj_path(G.cmp, "bad.time")) : "?",
             ch ? (unsigned long)ch->count : 0ul, (ch && ch->count == 1) ? "" : "s");
    set(G.cstatus, MUIA_Text_Contents, (IPTR)st);
    set(G.cwin, MUIA_Window_Open, TRUE);
}

static void do_compare(void)
{
    char path[300], err[300];
    gj *good;
    if (!gi_gui_ask_file(G.win, "Compare with a good report (.json)", 0, "", path, sizeof(path)))
        return;
    if (!(good = gi_load_report(path, err, sizeof(err))))
    {
        set_status("Not compared: %s", err);
        return;
    }
    gi_analyse(good);
    gj_free(G.cmp);
    G.cmp = gi_compare(good, G.snap);
    gj_free(good);
    if (G.cmp)
        compare_show();
}

static void compare_copy(void)
{
    size_t len;
    char *text = G.cmp ? gi_compare_text(G.cmp, &len) : NULL;
    if (text && to_clipboard(text, len))
        set(G.cstatus, MUIA_Text_Contents, (IPTR)"Copied the comparison to the clipboard.");
    free(text);
}

static void compare_save(void)
{
    char path[300], err[240];
    size_t len;
    char *text;
    if (!G.cmp || !gi_gui_ask_file(G.cwin, "Save the comparison (.txt or .json)", 1, "gpuinfo-comparison.txt", path,
                            sizeof(path)))
        return;
    text = ends_with(path, ".json") ? gj_to_string(G.cmp, 2, &len) : gi_compare_text(G.cmp, &len);
    if (text && gi_save_file(path, text, len, err, sizeof(err)))
        set(G.cstatus, MUIA_Text_Contents, (IPTR)"Comparison saved.");
    else
        set(G.cstatus, MUIA_Text_Contents, (IPTR)"The comparison could not be saved.");
    free(text);
}

/*** For the monitoring window ************************************************/

const gj *gi_gui_report(void)
{
    return G.snap && G.snap_local ? G.snap : NULL;
}

void gi_gui_status(const char *text)
{
    set_status("%s", text);
}

/*** Building the window *****************************************************/

static Object *button(const char *label, const char *help)
{
    Object *b = MUI_MakeObject(MUIO_Button, (IPTR)label);
    const char *u = strchr(label, '_');
    if (b)
    {
        set(b, MUIA_CycleChain, 1);
        set(b, MUIA_ShortHelp, (IPTR)help);
        /* the underlined letter presses the button */
        if (u && u[1])
            set(b, MUIA_ControlChar, (IPTR)(unsigned char)((u[1] >= 'A' && u[1] <= 'Z') ? u[1] + 32 : u[1]));
    }
    return b;
}

static Object *rowlist(Object **list)
{
    return ListviewObject,
        MUIA_Listview_List, (IPTR)(*list = ListObject,
            InputListFrame,
            MUIA_CycleChain, 1,
            MUIA_List_Format, (IPTR)"MIW=15 MAW=35 BAR,MIW=25 MAW=60 BAR,MIW=5 MAW=40",
            MUIA_List_Title, TRUE,
            MUIA_List_ConstructHook, (IPTR)&constructHook,
            MUIA_List_DestructHook, (IPTR)&destructHook,
            MUIA_List_DisplayHook, (IPTR)&displayHook,
        End),
    End;
}

static struct NewMenu menu[] =
{
    { NM_TITLE, (STRPTR)"Project", NULL, 0, 0, NULL },
    { NM_ITEM, (STRPTR)"Open report...", (STRPTR)"O", 0, 0, (APTR)ID_OPEN },
    { NM_ITEM, (STRPTR)"Save report...", (STRPTR)"S", 0, 0, (APTR)ID_SAVE },
    { NM_ITEM, (STRPTR)"Compare with a good report...", (STRPTR)"D", 0, 0, (APTR)ID_COMPARE },
    { NM_ITEM, NM_BARLABEL, NULL, 0, 0, NULL },
    { NM_ITEM, (STRPTR)"About GPUInfo...", (STRPTR)"?", 0, 0, (APTR)ID_ABOUT },
    { NM_ITEM, (STRPTR)"Quit", (STRPTR)"Q", 0, 0, (APTR)ID_QUIT },
    { NM_TITLE, (STRPTR)"Report", NULL, 0, 0, NULL },
    { NM_ITEM, (STRPTR)"Collect again", (STRPTR)"R", 0, 0, (APTR)ID_COLLECT },
    { NM_ITEM, (STRPTR)"Read sensors again", (STRPTR)"U", 0, 0, (APTR)ID_SENS_NOW },
    { NM_ITEM, (STRPTR)"Read sensors every 2 seconds", (STRPTR)"E", CHECKIT | MENUTOGGLE, 0, (APTR)ID_SENS_AUTO },
    { NM_ITEM, (STRPTR)"Incident notes...", (STRPTR)"N", 0, 0, (APTR)ID_NOTES },
    { NM_ITEM, (STRPTR)"Render test...", (STRPTR)"T", 0, 0, (APTR)ID_PROBE },
    { NM_ITEM, (STRPTR)"OpenGL diagnostics...", (STRPTR)"G", 0, 0, (APTR)ID_DIAG },
    { NM_ITEM, (STRPTR)"Monitoring...", (STRPTR)"M", 0, 0, (APTR)ID_MON_OPEN },
    { NM_ITEM, NM_BARLABEL, NULL, 0, 0, NULL },
    { NM_ITEM, (STRPTR)"Copy row", (STRPTR)"Y", 0, 0, (APTR)ID_COPYROW },
    { NM_ITEM, (STRPTR)"Copy section", (STRPTR)"C", 0, 0, (APTR)ID_COPY },
    { NM_ITEM, (STRPTR)"Copy whole report", NULL, 0, 0, (APTR)ID_COPYALL },
    { NM_END, NULL, NULL, 0, 0, NULL }
};

static int build(void)
{
    Object *bOk, *bCancel, *cCopy, *cSave, *cClose, *strip, *dClose, *btnDiag, *btnMon;

    constructHook.h_Entry = (HOOKFUNC)(APTR)rowConstruct;
    destructHook.h_Entry = (HOOKFUNC)(APTR)rowDestruct;
    displayHook.h_Entry = (HOOKFUNC)(APTR)rowDisplay;
    mconstructHook.h_Entry = (HOOKFUNC)(APTR)mrowConstruct;
    mdestructHook.h_Entry = (HOOKFUNC)(APTR)mrowDestruct;
    mdisplayHook.h_Entry = (HOOKFUNC)(APTR)mrowDisplay;
    {
        int i;
        for (i = 0; i < GI_MODE_COUNT; i++)
            mode_cycle[i] = gi_mode_label(i);
        mode_cycle[i] = NULL;
    }
    strip = MUI_MakeObject(MUIO_MenustripNM, (IPTR)menu, 0);

    G.app = ApplicationObject,
        MUIA_Application_Title, (IPTR)"GPUInfo",
        MUIA_Application_Version, (IPTR)version_tag,
        MUIA_Application_Copyright, (IPTR)"2026 Tomasz Staniak, MIT licence",
        MUIA_Application_Author, (IPTR)"Tomasz Staniak",
        MUIA_Application_Description, (IPTR)"Graphics card information and reports",
        MUIA_Application_Base, (IPTR)"GPUINFO",
        MUIA_Application_Menustrip, (IPTR)strip,

        SubWindow, (IPTR)(G.win = WindowObject,
            MUIA_Window_Title, (IPTR)"GPUInfo",
            MUIA_Window_ID, MAKE_ID('G', 'P', 'U', 'I'),
            MUIA_Window_Width, MUIV_Window_Width_Visible(85),
            MUIA_Window_Height, MUIV_Window_Height_Visible(75),
            WindowContents, VGroup,
                Child, (IPTR)(G.status = TextObject,
                    TextFrame,
                    MUIA_Background, MUII_TextBack,
                    MUIA_Text_Contents, (IPTR)"Collecting...",
                End),
                Child, HGroup,
                    Child, ListviewObject,
                        MUIA_HorizWeight, 22,
                        MUIA_Listview_List, (IPTR)(G.sections = ListObject,
                            InputListFrame,
                            MUIA_CycleChain, 1,
                            MUIA_List_AdjustWidth, TRUE,
                            MUIA_List_ConstructHook, MUIV_List_ConstructHook_String,
                            MUIA_List_DestructHook, MUIV_List_DestructHook_String,
                        End),
                    End,
                    Child, BalanceObject, End,
                    Child, VGroup,
                        MUIA_HorizWeight, 78,
                        Child, (IPTR)(G.rowsView = rowlist(&G.rows)),
                        Child, (IPTR)(G.detail = TextObject,
                            TextFrame,
                            MUIA_Background, MUII_TextBack,
                            MUIA_Text_SetMin, FALSE,
                            MUIA_Text_Contents, (IPTR)"Select a row to see it in full.",
                        End),
                    End,
                End,
                Child, HGroup,
                    Child, (IPTR)(G.btnCollect = button("_Collect again", "Take a new passive snapshot (no OpenGL)")),
                    Child, (IPTR)(G.btnNotes = button("_Notes...", "Program, symptom and steps for the report")),
                    Child, (IPTR)(G.btnProbe = button("_Render test...", "Run the optional OpenGL test after saving the passive report")),
                    Child, (IPTR)(btnDiag = button("Open_GL...", "Compare presentation modes and start a program with one")),
                    Child, (IPTR)(btnMon = button("_Monitor...", "Readings, processor load and delays over time")),
                    Child, (IPTR)(G.btnCopy = button("Co_py", "Copy the section shown to the clipboard")),
                    Child, (IPTR)(G.btnSave = button("_Save...", "Save as text and JSON")),
                End,
            End,
        End),

        SubWindow, (IPTR)(G.nwin = WindowObject,
            MUIA_Window_Title, (IPTR)"GPUInfo: incident notes",
            MUIA_Window_ID, MAKE_ID('G', 'P', 'U', 'N'),
            WindowContents, VGroup,
                Child, ColGroup(2),
                    Child, Label2("Program"),
                    Child, (IPTR)(G.nApp = StringObject, StringFrame, MUIA_FixWidthTxt, (IPTR)"MMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMMM",
                        MUIA_String_MaxLen, sizeof(G.incident.application),
                        MUIA_CycleChain, 1, End),
                    Child, Label2("Program version"),
                    Child, (IPTR)(G.nVer = StringObject, StringFrame, MUIA_String_MaxLen, sizeof(G.incident.app_version),
                        MUIA_CycleChain, 1, End),
                    Child, Label2("What is wrong"),
                    Child, (IPTR)(G.nSym = StringObject, StringFrame, MUIA_String_MaxLen, sizeof(G.incident.symptom),
                        MUIA_CycleChain, 1, End),
                    Child, Label2("Steps to reproduce"),
                    Child, (IPTR)(G.nSteps = StringObject, StringFrame, MUIA_String_MaxLen, sizeof(G.incident.steps),
                        MUIA_CycleChain, 1, End),
                    Child, Label1("Shown"),
                    Child, (IPTR)(G.nPres = CycleObject, MUIA_Cycle_Entries, (IPTR)presentations, MUIA_CycleChain, 1, End),
                End,
                Child, HGroup,
                    Child, (IPTR)(bOk = button("_Use", "Put these notes into the report")),
                    Child, HSpace(0),
                    Child, (IPTR)(bCancel = button("_Cancel", "Keep the notes as they were")),
                End,
            End,
        End),

        SubWindow, (IPTR)(G.dwin = WindowObject,
            MUIA_Window_Title, (IPTR)"GPUInfo: OpenGL diagnostics",
            MUIA_Window_ID, MAKE_ID('G', 'P', 'U', 'D'),
            MUIA_Window_Width, MUIV_Window_Width_Visible(70),
            MUIA_Window_Height, MUIV_Window_Height_Visible(70),
            WindowContents, VGroup,
                Child, (IPTR)(G.dInfo = TextObject, TextFrame, MUIA_Background, MUII_TextBack,
                    MUIA_Text_SetMin, FALSE, End),
                Child, HGroup,
                    Child, Label1("_Mode"),
                    Child, (IPTR)(G.dMode = CycleObject, MUIA_Cycle_Entries, (IPTR)mode_cycle, MUIA_CycleChain, 1,
                        MUIA_ControlChar, 'm',
                        MUIA_Disabled, !MODES_SUPPORTED,
                        MUIA_ShortHelp, (IPTR)"Scan-out setting for the test or the program started here", End),
                    Child, (IPTR)(G.dTest = button("_Test mode", "Run the render test in the mode chosen")),
                    Child, (IPTR)(G.dAll = button("Test _all modes", "Current settings first, then scan-out 3, 2 and off if that can differ")),
                    Child, (IPTR)(G.dStop = button("_Stop", "Stop waiting for the test")),
                End,
                Child, ListviewObject,
                    MUIA_VertWeight, 60,
                    MUIA_Listview_List, (IPTR)(G.dMatrix = ListObject,
                        InputListFrame,
                        MUIA_CycleChain, 1,
                        MUIA_List_Format, (IPTR)"MIW=10 BAR,MIW=10 BAR,MIW=10 BAR,MIW=10 BAR,MIW=10",
                        MUIA_List_Title, TRUE,
                        MUIA_List_ConstructHook, (IPTR)&mconstructHook,
                        MUIA_List_DestructHook, (IPTR)&mdestructHook,
                        MUIA_List_DisplayHook, (IPTR)&mdisplayHook,
                    End),
                End,
                Child, ListviewObject,
                    MUIA_VertWeight, 30,
                    MUIA_Listview_Input, FALSE,
                    MUIA_Listview_List, (IPTR)(G.dDiag = FloattextObject, ReadListFrame, End),
                End,
                Child, ColGroup(2),
                    Child, Label2("Program"),
                    Child, PopaslObject,
                        MUIA_Popstring_String, (IPTR)(G.dProg = StringObject, StringFrame, MUIA_String_MaxLen, 256,
                            MUIA_CycleChain, 1,
                            MUIA_ShortHelp, (IPTR)"Full path of the program, for example SYS:Games/Quake/Quake", End),
                        MUIA_Popstring_Button, (IPTR)PopButton(MUII_PopFile),
                        ASLFR_TitleText, (IPTR)"Program to start",
                    End,
                    Child, Label2("Arguments"),
                    Child, HGroup,
                        Child, (IPTR)(G.dArgs = StringObject, StringFrame, MUIA_String_MaxLen, 256, MUIA_CycleChain, 1,
                            End),
                        Child, (IPTR)(G.dStart = button("Start _program", "Start the program with the mode chosen")),
                    End,
                End,
                Child, (IPTR)(G.dStatus = TextObject, TextFrame, MUIA_Background, MUII_TextBack,
                    MUIA_Text_SetMin, FALSE, End),
                Child, HGroup,
                    Child, HSpace(0),
                    Child, (IPTR)(dClose = button("C_lose", "Close this window")),
                End,
            End,
        End),

        SubWindow, (IPTR)(G.cwin = WindowObject,
            MUIA_Window_Title, (IPTR)"GPUInfo: comparison",
            MUIA_Window_ID, MAKE_ID('G', 'P', 'U', 'C'),
            MUIA_Window_Width, MUIV_Window_Width_Visible(55),
            MUIA_Window_Height, MUIV_Window_Height_Visible(45),
            WindowContents, VGroup,
                Child, (IPTR)(G.cstatus = TextObject, TextFrame, MUIA_Background, MUII_TextBack, End),
                Child, (IPTR)rowlist(&G.crows),
                Child, HGroup,
                    Child, (IPTR)(cCopy = button("Co_py", "Copy the comparison to the clipboard")),
                    Child, (IPTR)(cSave = button("_Save...", "Save the comparison as text or JSON")),
                    Child, HSpace(0),
                    Child, (IPTR)(cClose = button("C_lose", "Close this window")),
                End,
            End,
        End),
    End;

    if (!G.app)
        return 0;

    DoMethod(G.win, MUIM_Notify, MUIA_Window_CloseRequest, TRUE, (IPTR)G.app, 2, MUIM_Application_ReturnID,
             MUIV_Application_ReturnID_Quit);
    DoMethod(G.btnCollect, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_COLLECT);
    DoMethod(G.btnNotes, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_NOTES);
    DoMethod(G.btnProbe, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_PROBE);
    DoMethod(G.btnCopy, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_COPY);
    DoMethod(btnDiag, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_DIAG);
    DoMethod(btnMon, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_MON_OPEN);
    mon_gui_add(G.app);
    DoMethod(G.dwin, MUIM_Notify, MUIA_Window_CloseRequest, TRUE, (IPTR)G.app, 2, MUIM_Application_ReturnID,
             ID_DIAG_CLOSE);
    DoMethod(dClose, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_DIAG_CLOSE);
    DoMethod(G.dTest, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_DIAG_TEST);
    DoMethod(G.dAll, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_DIAG_ALL);
    DoMethod(G.dStop, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_DIAG_STOP);
    DoMethod(G.dStart, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_DIAG_START);
    DoMethod(G.dProg, MUIM_Notify, MUIA_String_Acknowledge, MUIV_EveryTime, (IPTR)G.app, 2,
             MUIM_Application_ReturnID, ID_DIAG_START);
    DoMethod(G.dArgs, MUIM_Notify, MUIA_String_Acknowledge, MUIV_EveryTime, (IPTR)G.app, 2,
             MUIM_Application_ReturnID, ID_DIAG_START);
    DoMethod(G.btnSave, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_SAVE);
    DoMethod(G.sections, MUIM_Notify, MUIA_List_Active, MUIV_EveryTime, (IPTR)G.app, 2, MUIM_Application_ReturnID,
             ID_SECTION);
    DoMethod(G.rows, MUIM_Notify, MUIA_List_Active, MUIV_EveryTime, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_ROW);
    DoMethod(G.rowsView, MUIM_Notify, MUIA_Listview_DoubleClick, TRUE, (IPTR)G.app, 2, MUIM_Application_ReturnID,
             ID_COPYROW);
    G.menuAuto = (Object *)DoMethod(strip, MUIM_FindUData, ID_SENS_AUTO);
    DoMethod(G.nwin, MUIM_Notify, MUIA_Window_CloseRequest, TRUE, (IPTR)G.app, 2, MUIM_Application_ReturnID,
             ID_NOTES_CANCEL);
    DoMethod(bOk, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_NOTES_OK);
    DoMethod(bCancel, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_NOTES_CANCEL);
    DoMethod(G.cwin, MUIM_Notify, MUIA_Window_CloseRequest, TRUE, (IPTR)G.app, 2, MUIM_Application_ReturnID,
             ID_CMP_CLOSE);
    DoMethod(cCopy, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_CMP_COPY);
    DoMethod(cSave, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_CMP_SAVE);
    DoMethod(cClose, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)G.app, 2, MUIM_Application_ReturnID, ID_CMP_CLOSE);
    /* No default object: a list that is the default object takes every key,
       and Zune tries the buttons' underlined letters only after it. The
       sections list gets the arrow keys once Tab or a click activates it. */
    return 1;
}

int gi_gui_run(const char *entry, const char *open)
{
    ULONG sigs = 0, tsig = 0;
    int running = 1, rc = RETURN_OK;
    IPTR id;

    memset(&G, 0, sizeof(G));
    G.entry = entry;
    G.cursec = GI_SEC_CARD;
    if (!(MUIMasterBase = OpenLibrary((CONST_STRPTR)MUIMASTER_NAME, 19)))
    {
        printf("GPUInfo: muimaster.library 19 is needed for the window; use GPUInfo from a Shell for text reports.\n");
        return RETURN_FAIL;
    }
    AslBase = OpenLibrary((CONST_STRPTR)"asl.library", 37);
    IFFParseBase = OpenLibrary((CONST_STRPTR)"iffparse.library", 37);
    if ((G.tport = CreateMsgPort()))
    {
        if ((G.treq = (struct timerequest *)CreateIORequest(G.tport, sizeof(struct timerequest))))
        {
            if (OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_VBLANK, (struct IORequest *)G.treq, 0))
            {
                DeleteIORequest((struct IORequest *)G.treq);
                G.treq = NULL;
            }
        }
        tsig = 1UL << G.tport->mp_SigBit;
    }

    if (!build())
    {
        rc = RETURN_FAIL;
        goto out;
    }
    G.snap = gj_obj();
    snprintf(G.snap_origin, sizeof(G.snap_origin), "No snapshot yet");
    gi_analyse(G.snap);
    set(G.win, MUIA_Window_Open, TRUE);

    if (open)
    {
        char err[300];
        gj *r = gi_load_report(open, err, sizeof(err));
        if (r)
        {
            char origin[340];
            gi_analyse(r);
            snprintf(origin, sizeof(origin), "Opened %s", open);
            replace_snapshot(r, origin, 0);
        }
        else
        {
            set_status("Not opened: %s", err);
            start_collect();
        }
    }
    else
        start_collect();

    while (running)
    {
        id = DoMethod(G.app, MUIM_Application_NewInput, (IPTR)&sigs);
        if (id >= MON_ID_BASE && id < MON_ID_BASE + 100)
            mon_gui_id(id);
        switch (id)
        {
        case MUIV_Application_ReturnID_Quit:
        case ID_QUIT:
            running = 0;
            break;
        case ID_COLLECT: start_collect(); break;
        case ID_NOTES: notes_open(); break;
        case ID_NOTES_OK: notes_apply(); break;
        case ID_NOTES_CANCEL: set(G.nwin, MUIA_Window_Open, FALSE); break;
        case ID_PROBE:
            if (G.probing)
                finish_probe(1);
            else
                start_probe();
            break;
        case ID_COPY: do_copy(0); break;
        case ID_DIAG: diag_open(); break;
        case ID_DIAG_CLOSE: set(G.dwin, MUIA_Window_Open, FALSE); break;
        case ID_DIAG_TEST: diag_test(0); break;
        case ID_DIAG_ALL: diag_test(1); break;
        case ID_DIAG_STOP:
            if (G.probing)
                finish_probe(1);
            break;
        case ID_DIAG_START: diag_start(); break;
        case ID_COPYALL: do_copy(1); break;
        case ID_COPYROW: copy_row(); break;
        case ID_SENS_NOW: update_sensors(0); break;
        case ID_SENS_AUTO:
        {
            IPTR on = 0;
            if (G.menuAuto)
                get(G.menuAuto, MUIA_Menuitem_Checked, &on);
            G.sens_auto = on != 0;
            G.sens_ticks = 0;
            if (G.sens_auto)
                arm_timer();
            set_status("%s. Sensors %s.", G.snap_origin, !G.snap_local ? "are not read for an opened report" :
                       G.sens_auto ? "are read every 2 seconds" : "are no longer updated");
            break;
        }
        case ID_SAVE: do_save(); break;
        case ID_OPEN: do_open(); break;
        case ID_COMPARE: do_compare(); break;
        case ID_CMP_COPY: compare_copy(); break;
        case ID_CMP_SAVE: compare_save(); break;
        case ID_CMP_CLOSE: set(G.cwin, MUIA_Window_Open, FALSE); break;
        case ID_ABOUT:
            MUI_Request(G.app, G.win, 0, (CONST_STRPTR)"About GPUInfo", (CONST_STRPTR)"_OK",
                        (CONST_STRPTR)"GPUInfo " GI_VERSION " (" GI_TARGET ")\n\n"
                        "Graphics card information and diagnostic reports for AROS:\n"
                        "adapters, PCI Express, drivers, display modes, sensors,\n"
                        "OpenGL and VirGL.\n\n"
                        "MIT licence. Report format " GI_SCHEMA " version 1.", NULL);
            break;
        case ID_ROW:
        {
            struct lrow *r = NULL;
            static char d[1200];
            DoMethod(G.rows, MUIM_List_GetEntry, MUIV_List_GetEntry_Active, (IPTR)&r);
            if (r)
            {
                snprintf(d, sizeof(d), "%s%s%s%s%s%s", r->label ? r->label : "", (r->label && *r->label) ? ": " : "",
                         r->value ? r->value : "", (r->note && *r->note) ? "  [" : "", r->note ? r->note : "",
                         (r->note && *r->note) ? "]" : "");
                set(G.detail, MUIA_Text_Contents, (IPTR)d);
            }
            break;
        }
        case ID_SECTION:
        {
            IPTR act = 0;
            get(G.sections, MUIA_List_Active, &act);
            if ((LONG)act >= 0 && (int)act < G.nsec &&
                (G.secmap[act] != G.cursec || G.cardmap[act] != G.curcard))
            {
                G.cursec = G.secmap[act];
                G.curcard = G.cardmap[act];
                show_section();
            }
            break;
        }
        }
        if (running && sigs)
        {
            sigs = Wait(sigs | tsig | mon_gui_signals() | SIGBREAKF_CTRL_C);
            if (sigs & SIGBREAKF_CTRL_C)
                running = 0;
            if (sigs & mon_gui_signals())
                mon_gui_update();
        }
        if (running && tsig && G.tpending && CheckIO((struct IORequest *)G.treq))
        {
            WaitIO((struct IORequest *)G.treq);
            G.tpending = 0;
            poll_collect();
            poll_probe();
            poll_sensors();
            if (G.sens_auto && ++G.sens_ticks >= 8)
            {
                G.sens_ticks = 0;
                /* the monitoring reads them itself while it runs */
                if (mon.state == MON_ST_IDLE)
                    update_sensors(1);
            }
            if (G.collecting || G.probing || G.sens_auto || G.sens_pending)
                arm_timer();
        }
    }

    mon_gui_exit();
    set(G.win, MUIA_Window_Open, FALSE);
out:
    if (G.probing && G.snap)
        finish_probe(1);
    if (G.sens_pending)
    {
        /* the reading process ends by itself; its files go with T: */
        DeleteFile((CONST_STRPTR)G.sjson);
        DeleteFile((CONST_STRPTR)G.sdone);
    }
    if (G.tpending)
    {
        AbortIO((struct IORequest *)G.treq);
        WaitIO((struct IORequest *)G.treq);
    }
    if (G.treq)
    {
        CloseDevice((struct IORequest *)G.treq);
        DeleteIORequest((struct IORequest *)G.treq);
    }
    if (G.tport)
        DeleteMsgPort(G.tport);
    if (G.app)
        MUI_DisposeObject(G.app);
    mon_gui_free_class();
    gj_free(G.snap);
    gj_free(G.cmp);
    if (IFFParseBase)
        CloseLibrary(IFFParseBase);
    if (AslBase)
        CloseLibrary(AslBase);
    CloseLibrary(MUIMasterBase);
    return rc;
}

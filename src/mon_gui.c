/*
 * GPUInfo: the monitoring window.
 *
 * One object draws all readings: a line of numbers and a graph for each, on
 * one time axis with one cursor. It is drawn into a bitmap and copied to the
 * window in one step, once per reading, and not at all while the window is
 * closed or the program iconified. The measuring, reading and writing go on
 * in their own processes and never wait for this one.
 */
#include "mon_gui.h"
#include "helpobj.h"
#include "mon_aros.h"
#include "gpuinfo.h"

#include <devices/rawkeycodes.h>
#include <graphics/gfxmacros.h>
#include <graphics/rpattr.h>
#include <intuition/intuition.h>
#include <proto/graphics.h>
#include <proto/intuition.h>
#include <proto/muimaster.h>
#include <proto/utility.h>
#include <proto/alib.h>
#include <clib/alib_protos.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum
{
    IDM_START = MON_ID_BASE + 1, IDM_PAUSE, IDM_STOP, IDM_RESET, IDM_MARK, IDM_CARD, IDM_INTERVAL, IDM_RANGE, IDM_SHOW, IDM_VSCROLL,
    IDM_HSCROLL, IDM_FOLLOW, IDM_LISTKIND, IDM_LIST, IDM_SAVECSV, IDM_SAVESET, IDM_CLOSE, IDM_PICKCSV
};

#define MAXW 4096

/* Colours of the drawing; one series per graph, so one blue is enough */
enum { P_SURFACE, P_INK, P_INK2, P_GRID, P_AXIS, P_LINE, P_MARK, P_SELECT, PENS };
static const ULONG rgb[PENS] = { 0xffffff, 0x191919, 0x666666, 0xe7e7e7, 0xc2c2c2, 0x257de0, 0xf47230, 0xcce3fd };

static struct
{
    struct MUI_CustomClass *cls;
    Object *app, *win, *view, *vbar, *hbar, *card, *interval, *range, *show, *record, *path, *start, *pause, *stop, *reset,
        *mark, *csv, *set, *follow, *kind, *list, *delays, *status, *detail;
    struct Task *task;
    BYTE sig;
    /* the drawing */
    int shown;                  /* between Show and Hide */
    struct BitMap *bm;
    int bw, bh;
    LONG pen[PENS];
    struct MUI_EventHandlerNode eh;
    int drag;
    /* what is shown */
    int order[MON_MAX_SERIES], norder, top, vis;
    char selected[128];         /* key */
    int following, cursor_on;
    double end_ms, cursor_ms, range_ms;
    int show_kind, list_kind;
    double list_t[MON_MAX_EVENTS];
    int nlist;
    unsigned long list_state;
    int last_state, unsaved;
    char cards[MON_MAX_CARDS + 1][64];
    const char *cardv[MON_MAX_CARDS + 2];
    int ncards;
    char last_status[640];
    mon_ticks said;             /* a message of a command stays for some seconds */
} W;

static const char *interval_names[] = { "250 ms", "500 ms", "1 second", "2 seconds", "5 seconds", NULL };
static const char *range_names[] = { "30 seconds", "1 minute", "5 minutes", "15 minutes", "60 minutes", NULL };
static const long range_ms[] = { 30000, 60000, 300000, 900000, 3600000 };
static const char *show_names[] = { "Card and system", "VirGL counters", "Everything", NULL };
static const char *kind_names[] = { "Largest delays", "Events", NULL };

/*** Which readings, in which order *****************************************/

static int rank(const struct mon_series *s)
{
    static const unsigned char order[] =
    {
        MON_R_DELAY_MAX, MON_R_DELAY_AVG, MON_R_TIMER_MAX, MON_R_CPU, MON_R_MEMFREE, MON_R_DISPATCH, MON_R_TEMP, MON_R_POWER,
        MON_R_VOLT, MON_R_FAN_RPM, MON_R_FAN_DUTY, MON_R_GPULOAD, MON_R_GPUCLOCK, MON_R_MEMCLOCK, MON_R_VRAM_PCT,
        MON_R_VRAM_USED, MON_R_VRAM_FREE, MON_R_PCIE_GEN, MON_R_PCIE_WIDTH, MON_R_VBLANK, MON_R_NONE, MON_R_RATE,
        MON_R_COUNTER
    };
    int i;
    for (i = 0; i < (int)sizeof(order) && order[i] != s->role; i++)
        ;
    /* what cannot be read here comes last */
    return i + (s->status == MON_UNAVAILABLE ? 100 : 0);
}

static int wanted(const struct mon_series *s)
{
    int virgl = s->role == MON_R_COUNTER || s->role == MON_R_RATE;
    IPTR c = 0;
    if ((W.show_kind == 0 && virgl) || (W.show_kind == 1 && !virgl))
        return 0;
    get(W.card, MUIA_Cycle_Active, &c);
    if ((int)c > 0 && (int)c <= W.ncards && *s->card && *s->card != '?')
        return !strncmp(s->card, W.cards[c], strlen(s->card));
    return 1;
}

/* mon.sem is held */
static void make_order(void)
{
    int i, j;
    W.norder = 0;
    for (i = 0; i < mon.d.nseries; i++)
    {
        const struct mon_series *s = &mon.d.s[i];
        if (!wanted(s))
            continue;
        for (j = W.norder; j > 0; j--)
        {
            const struct mon_series *p = &mon.d.s[W.order[j - 1]];
            int ua = s->status == MON_UNAVAILABLE, ub = p->status == MON_UNAVAILABLE;
            int c = ua != ub ? ua - ub : strcmp(s->card, p->card);
            if (c > 0 || (c == 0 && rank(s) >= rank(p)))
                break;
            W.order[j] = W.order[j - 1];
        }
        W.order[j] = i;
        W.norder++;
    }
}

/*** Drawing ****************************************************************/

struct cols
{
    int fh, row, name, val, now, min, avg, max, gutter, gx, gw, head, axis;
};

static void columns_of(Object *obj, int w, int h, struct cols *c)
{
    struct RastPort rp;
    int d;
    InitRastPort(&rp);
    SetFont(&rp, _font(obj));
    d = TextLength(&rp, (CONST_STRPTR)"0000000000", 10);
    c->fh = _font(obj)->tf_YSize;
    c->row = c->fh * 2 + 6;
    c->val = d;
    c->name = w * 24 / 100;
    if (c->name < d * 2)
        c->name = d * 2;
    if (c->name > d * 4)
        c->name = d * 4;
    c->now = 4 + c->name;
    c->min = c->now + c->val;
    c->avg = c->min + c->val;
    c->max = c->avg + c->val;
    c->gutter = c->max + c->val;
    c->gx = c->gutter + c->val;
    c->gw = w - c->gx - 4;
    if (c->gw > MAXW)
        c->gw = MAXW;
    c->head = c->fh + 4;
    c->axis = c->fh + 4;
    (void)h;
}

static void text(struct RastPort *rp, int x, int y, int w, int right, int pen, const char *s)
{
    struct TextExtent te;
    int n = (int)strlen(s);
    if (w <= 0 || !n)
        return;
    n = (int)TextFit(rp, (CONST_STRPTR)s, n, &te, NULL, 1, w, 32767);
    if (n <= 0)
        return;
    SetAPen(rp, W.pen[pen]);
    Move(rp, right ? x + w - TextLength(rp, (CONST_STRPTR)s, n) : x, y + rp->TxBaseline);
    Text(rp, (CONST_STRPTR)s, n);
}

static void hline(struct RastPort *rp, int x0, int x1, int y, int pen)
{
    SetAPen(rp, W.pen[pen]);
    RectFill(rp, x0, y, x1, y);
}

static void vline(struct RastPort *rp, int x, int y0, int y1, int pen)
{
    SetAPen(rp, W.pen[pen]);
    RectFill(rp, x, y0, x, y1);
}

static int x_of(double t, double t0, const struct cols *c)
{
    return c->gx + (int)((t - t0) / W.range_ms * c->gw);
}

static void draw_row(struct RastPort *rp, const struct cols *c, int index, int y, double t0)
{
    static float lo[MAXW], hi[MAXW];
    static unsigned char have[MAXW];
    static struct mon_series s;
    char b[200], when[40];
    double from = 0, to = 1, mn = 0, mx = 0;
    float at = NAN;
    int n = 0, x, any = 0, gy = y + 2, gh = c->row - 6;

    ObtainSemaphoreShared(&mon.sem);
    s = mon.d.s[index];
    if (s.status != MON_UNAVAILABLE && c->gw > 10)
        n = mon_columns(&mon.d, index, t0, t0 + W.range_ms, c->gw, lo, hi, have);
    if (W.cursor_on)
    {
        long r = mon_row_at(&mon.d, W.cursor_ms);
        if (r >= 0)
            at = mon_row_value(&mon.d, index, r);
    }
    ReleaseSemaphore(&mon.sem);

    if (!strcmp(s.key, W.selected))
    {
        SetAPen(rp, W.pen[P_SELECT]);
        RectFill(rp, 0, y, c->now - 4, y + c->row - 2);
    }
    snprintf(b, sizeof(b), "%s%s%s", *s.card == '?' ? "unassigned" : s.card, *s.card ? " " : "", s.label);
    text(rp, 4, y + 1, c->name - 8, 0, P_INK, b);
    if (s.status == MON_OK)
        snprintf(b, sizeof(b), "%s", s.source);
    else if (s.status == MON_UNAVAILABLE)
        snprintf(b, sizeof(b), "not available");
    else
        snprintf(b, sizeof(b), "%s%s%s", mon_status_name(s.status), *s.reason ? ": " : "", s.reason);
    text(rp, 4, y + 1 + c->fh, c->name - 8, 0, P_INK2, b);
    hline(rp, 0, c->gx + c->gw, y + c->row - 1, P_GRID);
    if (s.status == MON_UNAVAILABLE || (s.last_ok_ms < 0 && *s.reason))
    {
        text(rp, c->now, y + 1, c->gx + c->gw - c->now, 0, P_INK2, s.reason);
        return;
    }

    if (W.cursor_on)
    {
        if (isnan(at))
            snprintf(b, sizeof(b), "none");
        else
            mon_format(b, sizeof(b), s.unit, at);
        text(rp, c->now, y + 1, c->val - 6, 1, P_INK, b);
    }
    else if (s.status == MON_OK || s.status == MON_STALE)
    {
        mon_format(b, sizeof(b), s.unit, s.cur);
        text(rp, c->now, y + 1, c->val - 6, 1, s.status == MON_OK ? P_INK : P_INK2, b);
    }
    if (s.last_ok_ms >= 0 && s.count)
    {
        mon_clock_text(&mon.wall, s.last_ok_ms, when, sizeof(when));
        when[19] = 0;
        text(rp, c->now, y + 1 + c->fh, c->val - 6, 1, P_INK2, when + 11);
    }
    if (s.count)
    {
        mon_format(b, sizeof(b), s.unit, s.min);
        text(rp, c->min, y + 1, c->val - 6, 1, P_INK, b);
        mon_format(b, sizeof(b), s.unit, s.sum / s.count);
        text(rp, c->avg, y + 1, c->val - 6, 1, P_INK, b);
        mon_format(b, sizeof(b), s.unit, s.max);
        text(rp, c->max, y + 1, c->val - 6, 1, P_INK, b);
    }
    if (c->gw <= 10)
        return;

    for (x = 0; x < c->gw; x++)
        if (have[x])
        {
            if (!any || lo[x] < mn)
                mn = lo[x];
            if (!any || hi[x] > mx)
                mx = hi[x];
            any = 1;
        }
    if (!n || !any)
        return;
    mon_scale(s.unit, mn, mx, &from, &to);
    if (to <= from)
        to = from + 1;
    mon_format(b, sizeof(b), s.unit, to);
    text(rp, c->gutter, y + 1, c->val - 6, 1, P_INK2, b);
    mon_format(b, sizeof(b), s.unit, from);
    text(rp, c->gutter, y + 1 + c->fh, c->val - 6, 1, P_INK2, b);
    SetAPen(rp, W.pen[P_LINE]);
    {
        int py = -1;
        for (x = 0; x < c->gw; x++)
        {
            int a, z;
            if (!have[x])
            {
                py = -1;
                continue;
            }
            a = gy + gh - 1 - (int)((hi[x] - from) / (to - from) * (gh - 2));
            z = gy + gh - 1 - (int)((lo[x] - from) / (to - from) * (gh - 2));
            /* join the line to the column before */
            if (py >= 0 && py < a)
                a = py;
            if (py >= 0 && py > z)
                z = py;
            py = gy + gh - 1 - (int)((lo[x] - from) / (to - from) * (gh - 2));
            RectFill(rp, c->gx + x, a - 1 < gy ? gy : a - 1, c->gx + x, z);
        }
    }
}

static void draw_axis(struct RastPort *rp, const struct cols *c, int y, double t0)
{
    static const long steps[] = { 5, 10, 15, 30, 60, 120, 300, 600, 900, 1800, 0 };
    double tod = mon.wall.ms + t0, t;
    int i = 0;
    hline(rp, c->gx, c->gx + c->gw, y, P_AXIS);
    while (steps[i + 1] && steps[i] * 1000.0 / W.range_ms * c->gw < c->val * 1.2)
        i++;
    for (t = ceil(tod / (steps[i] * 1000.0)) * steps[i] * 1000.0; t < tod + W.range_ms; t += steps[i] * 1000.0)
    {
        char when[40];
        int x = x_of(t - mon.wall.ms, t0, c), w;
        if (t - mon.wall.ms < 0)
            continue;
        mon_clock_text(&mon.wall, t - mon.wall.ms, when, sizeof(when));
        when[19] = 0;
        w = TextLength(rp, (CONST_STRPTR)(when + 11), 8);
        vline(rp, x, y, y + 2, P_AXIS);
        if (x + w / 2 < c->gx + c->gw)
            text(rp, x - w / 2, y + 3, w + 2, 0, P_INK2, when + 11);
    }
}

static void render(Object *obj, struct RastPort *rp, int w, int h)
{
    struct cols c;
    double t0;
    char b[64], when[40];
    int labels_to;
    int i, y, bottom;
    unsigned long n;

    columns_of(obj, w, h, &c);
    SetAPen(rp, W.pen[P_SURFACE]);
    RectFill(rp, 0, 0, w - 1, h - 1);
    if (!mon.d.s)
    {
        text(rp, 8, 8, w - 16, 0, P_INK2,
             "Press Start to begin. Nothing is measured before that, and only values your system reports are shown.");
        return;
    }
    ObtainSemaphoreShared(&mon.sem);
    make_order();
    if (W.following)
        W.end_ms = mon.d.now_ms;
    ReleaseSemaphore(&mon.sem);
    t0 = W.end_ms - W.range_ms;
    bottom = h - c.axis;
    W.vis = (bottom - c.head) / c.row;
    if (W.vis < 1)
        W.vis = 1;
    if (W.top > W.norder - W.vis)
        W.top = W.norder - W.vis;
    if (W.top < 0)
        W.top = 0;

    if (W.cursor_on)
    {
        mon_clock_text(&mon.wall, W.cursor_ms, when, sizeof(when));
        when[19] = 0;
        snprintf(b, sizeof(b), "%s", when + 11);
    }
    else
        snprintf(b, sizeof(b), "Now");
    text(rp, 4, 2, c.name - 8, 0, P_INK2, "Reading and its source");
    text(rp, c.now, 2, c.val - 6, 1, W.cursor_on ? P_INK : P_INK2, b);
    text(rp, c.min, 2, c.val - 6, 1, P_INK2, "Minimum");
    text(rp, c.avg, 2, c.val - 6, 1, P_INK2, "Average");
    text(rp, c.max, 2, c.val - 6, 1, P_INK2, "Maximum");
    hline(rp, 0, w - 1, c.head - 1, P_AXIS);

    for (i = 0, y = c.head; i + W.top < W.norder && y + c.row <= bottom; i++, y += c.row)
        draw_row(rp, &c, W.order[i + W.top], y, t0);
    if (c.gw <= 10)
        return;
    draw_axis(rp, &c, bottom, t0);

    /* marks, with their number, and the cursor */
    labels_to = 0;
    ObtainSemaphoreShared(&mon.sem);
    for (n = 0; n < mon_event_count(&mon.d); n++)
    {
        const struct mon_event *e = mon_event_at(&mon.d, n);
        int x, l, lx;
        const char *colon;
        if (e->type != MON_EV_MARK || e->t_ms < t0 || e->t_ms > W.end_ms)
            continue;
        x = x_of(e->t_ms, t0, &c);
        vline(rp, x, c.head, bottom - 1, P_MARK);
        colon = strchr(e->text, ':');
        snprintf(b, sizeof(b), "%.*s", colon ? (int)(colon - e->text) : 20, e->text);
        l = TextLength(rp, (CONST_STRPTR)b, strlen(b));
        /* marks close together: the first keeps its label, the line stays */
        lx = x + l + 3 < w ? x + 2 : x - l - 2;
        if (lx < labels_to)
            continue;
        text(rp, lx, 2, l + 2, 0, P_INK, b);
        labels_to = lx + l + 6;
    }
    ReleaseSemaphore(&mon.sem);
    if (W.cursor_on && W.cursor_ms >= t0 && W.cursor_ms <= W.end_ms)
        vline(rp, x_of(W.cursor_ms, t0, &c), c.head, bottom - 1, P_INK);
}

static void free_bitmap(void)
{
    if (W.bm)
    {
        WaitBlit();
        FreeBitMap(W.bm);
    }
    W.bm = NULL;
}

static void draw(Object *obj)
{
    struct RastPort rp;
    int w = _mwidth(obj), h = _mheight(obj);
    if (w < 1 || h < 1)
        return;
    if (!W.bm || W.bw != w || W.bh != h)
    {
        free_bitmap();
        W.bm = AllocBitMap(w, h, GetBitMapAttr(_screen(obj)->RastPort.BitMap, BMA_DEPTH), BMF_MINPLANES,
                           _screen(obj)->RastPort.BitMap);
        W.bw = w;
        W.bh = h;
    }
    if (!W.bm)
        return;
    InitRastPort(&rp);
    rp.BitMap = W.bm;
    SetFont(&rp, _font(obj));
    SetDrMd(&rp, JAM1);
    render(obj, &rp, w, h);
    BltBitMapRastPort(W.bm, 0, 0, _rp(obj), _mleft(obj), _mtop(obj), w, h, 0xC0);
}

/*** The class **************************************************************/

static void redraw(void)
{
    if (W.shown)
        MUI_Redraw(W.view, MADF_DRAWUPDATE);
}

static void set_bars(void)
{
    double all = mon.d.now_ms > W.range_ms ? mon.d.now_ms : W.range_ms;
    nnset(W.vbar, MUIA_Prop_Entries, W.norder);
    nnset(W.vbar, MUIA_Prop_Visible, W.vis);
    nnset(W.vbar, MUIA_Prop_First, W.top);
    nnset(W.hbar, MUIA_Prop_Entries, (LONG)(all / 100));
    nnset(W.hbar, MUIA_Prop_Visible, (LONG)(W.range_ms / 100));
    nnset(W.hbar, MUIA_Prop_First, W.end_ms > W.range_ms ? (LONG)((W.end_ms - W.range_ms) / 100) : 0);
}

static void set_following(int on)
{
    if (W.following == on)
        return;
    W.following = on;
    if (on)
        W.cursor_on = 0;
    nnset(W.follow, MUIA_Selected, on);
}

static void detail(void)
{
    static char d[700];
    struct mon_series *s;
    char last[40], lim[48];
    int i;
    d[0] = 0;
    if (mon.d.s)
    {
        ObtainSemaphoreShared(&mon.sem);
        i = mon_find(&mon.d, W.selected);
        if (i >= 0)
        {
            s = &mon.d.s[i];
            mon_clock_text(&mon.wall, s->last_ok_ms, last, sizeof(last));
            lim[0] = 0;
            if (s->limit >= 0)
                mon_format(lim, sizeof(lim), s->unit, s->limit);
            snprintf(d, sizeof(d), "%s%s%s. %s%s. %lu readings%s%s%s%s%s%s", *s->card == '?' ? "Card not declared by the driver:" :
                     s->card, *s->card ? " " : "", s->label, *s->source ? "Source: " : "", *s->source ? s->source : "No source",
                     s->count, s->count ? ", last one " : "", s->count ? last : "", *lim ? ". Limit given by the driver: " : "",
                     lim, s->status != MON_OK && *s->reason ? ". " : "", s->status != MON_OK ? s->reason : "");
        }
        ReleaseSemaphore(&mon.sem);
    }
    set(W.detail, MUIA_Text_Contents, (IPTR)(d[0] ? d : "Click a reading to see its source. Click in a graph to read all values at that moment."));
}

/* A click or drag at x,y inside the drawing */
static void point(Object *obj, int x, int y, int first)
{
    struct cols c;
    if (!mon.d.s)
        return;
    columns_of(obj, _mwidth(obj), _mheight(obj), &c);
    if (first)
        W.drag = x >= c.gx && c.gw > 10 && x < c.gx + c.gw;
    if (W.drag)
    {
        if (x < c.gx)
            x = c.gx;
        if (x > c.gx + c.gw - 1)
            x = c.gx + c.gw - 1;
        set_following(0);
        W.cursor_on = 1;
        W.cursor_ms = W.end_ms - W.range_ms + (double)(x - c.gx) / c.gw * W.range_ms;
        if (W.cursor_ms < 0)
            W.cursor_ms = 0;
    }
    else if (first && y >= c.head)
    {
        int i = (y - c.head) / c.row;
        if (i < W.vis && i + W.top < W.norder)
        {
            ObtainSemaphoreShared(&mon.sem);
            snprintf(W.selected, sizeof(W.selected), "%s", mon.d.s[W.order[i + W.top]].key);
            ReleaseSemaphore(&mon.sem);
            detail();
        }
    }
    redraw();
}

static void scroll_rows(int by)
{
    int old = W.top;
    W.top += by;
    if (W.top > W.norder - W.vis)
        W.top = W.norder - W.vis;
    if (W.top < 0)
        W.top = 0;
    if (W.top != old)
    {
        redraw();
        set_bars();
    }
}

static void move_cursor(double ms)
{
    if (!mon.d.s)
        return;
    if (!W.cursor_on)
        W.cursor_ms = W.end_ms;
    set_following(0);
    W.cursor_on = 1;
    W.cursor_ms += ms;
    if (W.cursor_ms < 0)
        W.cursor_ms = 0;
    if (W.cursor_ms > mon.d.now_ms)
        W.cursor_ms = mon.d.now_ms;
    if (W.cursor_ms > W.end_ms)
        W.end_ms = W.cursor_ms;
    if (W.cursor_ms < W.end_ms - W.range_ms)
        W.end_ms = W.cursor_ms + W.range_ms;
    redraw();
    set_bars();
}

static void show_time(double t)
{
    if (!mon.d.s)
        return;
    set_following(0);
    W.cursor_on = 1;
    W.cursor_ms = t;
    if (t < W.end_ms - W.range_ms || t > W.end_ms)
    {
        W.end_ms = t + W.range_ms / 2;
        if (W.end_ms > mon.d.now_ms)
            W.end_ms = mon.d.now_ms;
    }
    redraw();
    set_bars();
}

static void handler(Object *obj, int on, ULONG events)
{
    if (W.eh.ehn_Object)
        DoMethod(_win(obj), MUIM_Window_RemEventHandler, (IPTR)&W.eh);
    W.eh.ehn_Object = NULL;
    if (!on)
        return;
    memset(&W.eh, 0, sizeof(W.eh));
    W.eh.ehn_Events = events;
    W.eh.ehn_Object = obj;
    W.eh.ehn_Class = W.cls->mcc_Class;
    DoMethod(_win(obj), MUIM_Window_AddEventHandler, (IPTR)&W.eh);
}

static IPTR handle_event(Object *obj, struct MUIP_HandleEvent *m)
{
    struct IntuiMessage *im = m->imsg;
    IPTR active = 0;
    int inside;
    if (!im)
        return 0;
    inside = im->MouseX >= _mleft(obj) && im->MouseX <= _mright(obj) && im->MouseY >= _mtop(obj) &&
             im->MouseY <= _mbottom(obj);
    if (im->Class == IDCMP_MOUSEBUTTONS)
    {
        if (im->Code == SELECTDOWN && inside)
        {
            set(_win(obj), MUIA_Window_ActiveObject, (IPTR)obj);
            point(obj, im->MouseX - _mleft(obj), im->MouseY - _mtop(obj), 1);
            if (W.drag)
                handler(obj, 1, IDCMP_MOUSEBUTTONS | IDCMP_RAWKEY | IDCMP_MOUSEMOVE);
            return MUI_EventHandlerRC_Eat;
        }
        if (im->Code == SELECTUP && W.drag)
        {
            W.drag = 0;
            handler(obj, 1, IDCMP_MOUSEBUTTONS | IDCMP_RAWKEY);
            return MUI_EventHandlerRC_Eat;
        }
    }
    else if (im->Class == IDCMP_MOUSEMOVE && W.drag)
    {
        point(obj, im->MouseX - _mleft(obj), im->MouseY - _mtop(obj), 0);
        return MUI_EventHandlerRC_Eat;
    }
    else if (im->Class == IDCMP_RAWKEY)
    {
        int big = (im->Qualifier & (IEQUALIFIER_LSHIFT | IEQUALIFIER_RSHIFT)) != 0;
        double step = mon.cfg.interval_ms > W.range_ms / 300 ? mon.cfg.interval_ms : W.range_ms / 300;
        if (inside && (im->Code == RAWKEY_NM_WHEEL_UP || im->Code == RAWKEY_NM_WHEEL_DOWN))
        {
            scroll_rows(im->Code == RAWKEY_NM_WHEEL_UP ? -2 : 2);
            return MUI_EventHandlerRC_Eat;
        }
        get(_win(obj), MUIA_Window_ActiveObject, &active);
        if (active != (IPTR)obj)
            return 0;
        switch (im->Code)
        {
        case RAWKEY_LEFT:  move_cursor(big ? -W.range_ms / 10 : -step); return MUI_EventHandlerRC_Eat;
        case RAWKEY_RIGHT: move_cursor(big ? W.range_ms / 10 : step); return MUI_EventHandlerRC_Eat;
        case RAWKEY_UP:    scroll_rows(-1); return MUI_EventHandlerRC_Eat;
        case RAWKEY_DOWN:  scroll_rows(1); return MUI_EventHandlerRC_Eat;
        }
    }
    return 0;
}

BOOPSI_DISPATCHER(IPTR, view_dispatcher, cl, obj, msg)
{
    switch (msg->MethodID)
    {
    case MUIM_AskMinMax:
    {
        struct MUI_MinMax *mm = ((struct MUIP_AskMinMax *)msg)->MinMaxInfo;
        DoSuperMethodA(cl, obj, msg);
        mm->MinWidth += 420;
        mm->MinHeight += 100;
        mm->DefWidth += 760;
        mm->DefHeight += 330;
        mm->MaxWidth = mm->MaxHeight = MUI_MAXMAX;
        return 0;
    }
    case MUIM_Setup:
    {
        int i;
        if (!DoSuperMethodA(cl, obj, msg))
            return FALSE;
        for (i = 0; i < PENS; i++)
            W.pen[i] = ObtainBestPen(_screen(obj)->ViewPort.ColorMap, (rgb[i] >> 16 & 255) * 0x01010101UL,
                                     (rgb[i] >> 8 & 255) * 0x01010101UL, (rgb[i] & 255) * 0x01010101UL, TAG_DONE);
        handler(obj, 1, IDCMP_MOUSEBUTTONS | IDCMP_RAWKEY);
        return TRUE;
    }
    case MUIM_Cleanup:
    {
        int i;
        handler(obj, 0, 0);
        for (i = 0; i < PENS; i++)
            if (W.pen[i] >= 0)
                ReleasePen(_screen(obj)->ViewPort.ColorMap, W.pen[i]);
        break;
    }
    case MUIM_Show:
    {
        IPTR r = DoSuperMethodA(cl, obj, msg);
        W.shown = r != 0;
        return r;
    }
    case MUIM_Hide:
        W.shown = 0;
        W.drag = 0;
        free_bitmap();
        break;
    case MUIM_Draw:
        DoSuperMethodA(cl, obj, msg);
        if (((struct MUIP_Draw *)msg)->flags & (MADF_DRAWOBJECT | MADF_DRAWUPDATE))
            draw(obj);
        return 0;
    case MUIM_HandleEvent:
        return handle_event(obj, (struct MUIP_HandleEvent *)msg);
    }
    return DoSuperMethodA(cl, obj, msg);
}
BOOPSI_DISPATCHER_END

/*** Texts and lists around it **********************************************/

static void delays_text(void)
{
    static char b[300];
    const struct mon_delay_stats *q = &mon.d.delay;
    if (!mon.d.s || !q->dist.count)
    {
        set(W.delays, MUIA_Text_Contents,
            (IPTR)"Wake-up delay: how late a task runs after the moment\nit asked the timer to wake it.");
        return;
    }
    ObtainSemaphoreShared(&mon.sem);
    snprintf(b, sizeof(b), "Wake-up delays (ms): average %.2f, 95%% below %.2f, 99%% below %.2f, largest %.1f, periods missed %lu\nOver 10/20/50/100/250/500 ms: "
             "%lu/%lu/%lu/%lu/%lu/%lu", q->dist.sum / q->dist.count / 1000,
             mon_dist_percentile(&q->dist, 95) / 1000, mon_dist_percentile(&q->dist, 99) / 1000, q->dist.max / 1000, q->missed,
             q->over[0], q->over[1], q->over[2], q->over[3], q->over[4], q->over[5]);
    ReleaseSemaphore(&mon.sem);
    set(W.delays, MUIA_Text_Contents, (IPTR)b);
}

static void status_text(const char *extra)
{
    static char b[640];
    char span[24], every[60];
    static const char *const names[] = { "Stopped", "Starting", "Running", "Paused", "Stopping" };
    int st = mon.state;
    if (!extra && W.said && mon_clk.per_us > 0 && (double)(mon_now() - W.said) / mon_clk.per_us < 6e6)
        return;
    W.said = extra && TimerBase ? mon_now() : 0;
    if (extra)
        snprintf(b, sizeof(b), "%s", extra);
    else if (st == MON_ST_IDLE && !mon.d.s)
        snprintf(b, sizeof(b), "%s", mon.status[0] ? mon.status : "Not started.");
    else
    {
        mon_format_span(span, sizeof(span), mon.d.now_ms);
        every[0] = 0;
        if (mon.every[MON_KIND_SENSORS] > 1)
            snprintf(every, sizeof(every), " Sensors every %ld ms, they answer slowly.",
                     mon.cfg.interval_ms * mon.every[MON_KIND_SENSORS]);
        snprintf(b, sizeof(b), "%s, %s.%s%.140s%s%s%s%s%s%.180s", names[st], span, !mon.cfg.csv[0] ? "" : st == MON_ST_IDLE ? " Recorded to " : " Recording to ",
                 mon.cfg.csv, mon.cfg.csv[0] ? "." : "", every, mon.hotkey[0] && st != MON_ST_IDLE ? " Mark: " : "",
                 mon.hotkey[0] && st != MON_ST_IDLE ? mon.hotkey : "", mon.status[0] ? ". " : "", mon.status);
    }
    if (strcmp(b, W.last_status))
    {
        snprintf(W.last_status, sizeof(W.last_status), "%s", b);
        set(W.status, MUIA_Text_Contents, (IPTR)b);
    }
}

static void fill_list(int force)
{
    unsigned long state;
    int i, n = 0;
    static char line[200];
    char when[40];
    if (!mon.d.s)
        return;
    ObtainSemaphoreShared(&mon.sem);
    state = W.list_kind ? mon.d.ev_total : mon.d.delay.over[0] * 64 + mon.d.delay.ntop;
    if (!force && state == W.list_state)
    {
        ReleaseSemaphore(&mon.sem);
        return;
    }
    W.list_state = state;
    set(W.list, MUIA_List_Quiet, TRUE);
    DoMethod(W.list, MUIM_List_Clear);
    if (!W.list_kind)
        for (i = 0; i < mon.d.delay.ntop; i++)
        {
            const struct mon_event *e = &mon.d.delay.top[i];
            mon_clock_text(&mon.wall, e->t_ms, when, sizeof(when));
            snprintf(line, sizeof(line), "%s   %.0f ms, timer part %.0f ms%s%s", when + 11, e->value,
                     e->part, *e->text ? "; task seen: " : "", e->text);
            DoMethod(W.list, MUIM_List_InsertSingle, (IPTR)line, MUIV_List_Insert_Bottom);
            W.list_t[n++] = e->t_ms;
        }
    else
        for (i = (int)mon_event_count(&mon.d) - 1; i >= 0 && n < 200; i--)
        {
            const struct mon_event *e = mon_event_at(&mon.d, i);
            mon_clock_text(&mon.wall, e->t_ms, when, sizeof(when));
            if (e->type == MON_EV_DELAY)
                snprintf(line, sizeof(line), "%s   delay of %.0f ms", when + 11, e->value);
            else
                snprintf(line, sizeof(line), "%s   %s%s%s", when + 11, mon_event_name(e->type), *e->text ? ": " : "", e->text);
            DoMethod(W.list, MUIM_List_InsertSingle, (IPTR)line, MUIV_List_Insert_Bottom);
            W.list_t[n++] = e->t_ms;
        }
    W.nlist = n;
    ReleaseSemaphore(&mon.sem);
    set(W.list, MUIA_List_Quiet, FALSE);
}

static void buttons(void)
{
    int st = mon.state, run = st == MON_ST_RUNNING, pau = st == MON_ST_PAUSED;
    set(W.start, MUIA_Disabled, st != MON_ST_IDLE && !pau);
    set(W.pause, MUIA_Disabled, !run);
    set(W.stop, MUIA_Disabled, !run && !pau);
    set(W.reset, MUIA_Disabled, !run && !pau);
    set(W.mark, MUIA_Disabled, !run && !pau);
    set(W.csv, MUIA_Disabled, !mon.d.s);
    set(W.set, MUIA_Disabled, !mon.d.s);
    set(W.record, MUIA_Disabled, st != MON_ST_IDLE);
    set(W.path, MUIA_Disabled, st != MON_ST_IDLE);
}

static void fill_cards(void)
{
    int i;
    if (W.ncards == mon.ncards)
        return;
    W.ncards = mon.ncards;
    for (i = 0; i < W.ncards; i++)
        snprintf(W.cards[i + 1], sizeof(W.cards[0]), "%s (%s)", mon.cards[i].addr, mon.cards[i].ids);
    snprintf(W.cards[0], sizeof(W.cards[0]), "All cards");
    for (i = 0; i <= W.ncards; i++)
        W.cardv[i] = W.cards[i];
    W.cardv[i] = NULL;
    set(W.card, MUIA_Cycle_Entries, (IPTR)W.cardv);
}

/*** Commands ***************************************************************/

static int ask(const char *yes, const char *text_)
{
    return MUI_Request(W.app, W.win, 0, (CONST_STRPTR)"GPUInfo monitoring", (CONST_STRPTR)yes, (CONST_STRPTR)"%s", (IPTR)text_);
}

static void start(void)
{
    struct mon_config cfg;
    char err[300];
    IPTR v = 0;
    if (mon.state == MON_ST_PAUSED)
    {
        mon_session_pause(0);
        return;
    }
    if (mon.state != MON_ST_IDLE)
        return;
    if (W.unsaved && mon.d.now_ms > 60000 &&
        !ask("_Start|_Cancel", "The last session has not been saved. Starting a new one discards it."))
        return;
    memset(&cfg, 0, sizeof(cfg));
    get(W.interval, MUIA_Cycle_Active, &v);
    cfg.interval_ms = mon_intervals[v];
    cfg.period_ms = MON_PERIOD_MS;
    get(W.record, MUIA_Selected, &v);
    if (v)
    {
        const char *p;
        v = 0;
        get(W.path, MUIA_String_Contents, &v);
        p = (const char *)v;
        if (!p || !*p)
        {
            status_text("Enter a file name for the recording, or switch it off.");
            return;
        }
        if (!(cfg.claim = mon_claim_name(p, cfg.csv, sizeof(cfg.csv), err, sizeof(err))))
        {
            char b[360];
            snprintf(b, sizeof(b), "Not started: %.340s.", err);
            status_text(b);
            return;
        }
    }
    if (!gi_gui_program(cfg.prog, sizeof(cfg.prog)))
    {
        gi_recording_end(cfg.claim);
        status_text("The program's own file was not found.");
        return;
    }
    W.said = 0;
    if (!mon_session_start(&cfg, W.task, 1UL << W.sig, err, sizeof(err)))
    {
        status_text(err);
        return;
    }
    W.unsaved = !cfg.csv[0];
    W.ncards = 0;
    W.top = 0;
    W.following = 0;
    set_following(1);
    W.list_state = ~0UL;
    DoMethod(W.list, MUIM_List_Clear);
    W.nlist = 0;
    status_text(NULL);
    buttons();
    redraw();
}

static void save_csv(void)
{
    char path[300], err[300], msg[320];
    if (!gi_gui_ask_file(W.win, "Save the history as CSV", 1, "gpuinfo-monitor.csv", path, sizeof(path)))
        return;
    status_text("Saving...");
    if (mon_session_export(path, err, sizeof(err)))
    {
        W.unsaved = 0;
        snprintf(msg, sizeof(msg), "Saved %.250s (the last 60 minutes at most).", path);
    }
    else
        snprintf(msg, sizeof(msg), "Not saved: %.290s.", err);
    status_text(msg);
}

static void save_set(void)
{
    char path[300], drawer[300], err[300], msg[320];
    const gj *r = gi_gui_report();
    if (!gi_gui_ask_file(W.win, "Drawer for report, history and summary", 1, "gpuinfo-session", path, sizeof(path)))
        return;
    status_text("Saving...");
    if (mon_new_drawer(path, drawer, sizeof(drawer), err, sizeof(err)) && mon_save_set(drawer, r, 1, err, sizeof(err)))
    {
        W.unsaved = 0;
        snprintf(msg, sizeof(msg), "Saved %.200s: %shistory and summary.", drawer, r ? "report, " : "");
    }
    else
        snprintf(msg, sizeof(msg), "Not saved: %.290s.", err);
    status_text(msg);
}

static void window_open(void)
{
    set(W.win, MUIA_Window_Open, TRUE);
    buttons();
    delays_text();
    detail();
    fill_list(1);
    status_text(NULL);
    set_bars();
}

void mon_gui_id(IPTR id)
{
    IPTR v = 0;
    if (!W.win)
    {
        gi_gui_status("The monitoring window could not be made.");
        return;
    }
    switch (id)
    {
    case ID_MON_OPEN: window_open(); break;
    case IDM_CLOSE:
        set(W.win, MUIA_Window_Open, FALSE);
        if (mon.state != MON_ST_IDLE)
            gi_gui_status("Monitoring goes on in the background. Open Monitoring to stop it.");
        break;
    case IDM_START: start(); break;
    case IDM_PAUSE: mon_session_pause(1); break;
    case IDM_STOP: mon_session_ask_stop(); break;
    case IDM_RESET: mon_session_reset(); break;
    case IDM_MARK: mon_session_mark(NULL); break;
    case IDM_INTERVAL:
        get(W.interval, MUIA_Cycle_Active, &v);
        mon_session_interval(mon_intervals[v]);
        break;
    case IDM_RANGE:
        get(W.range, MUIA_Cycle_Active, &v);
        W.range_ms = range_ms[v];
        if (W.cursor_on)
        {
            W.end_ms = W.cursor_ms + W.range_ms / 2;
            if (W.end_ms > mon.d.now_ms)
                W.end_ms = mon.d.now_ms;
        }
        redraw();
        set_bars();
        break;
    case IDM_SHOW:
        get(W.show, MUIA_Cycle_Active, &v);
        W.show_kind = (int)v;
        W.top = 0;
        redraw();
        set_bars();
        break;
    case IDM_CARD:
        W.top = 0;
        redraw();
        set_bars();
        break;
    case IDM_VSCROLL:
        get(W.vbar, MUIA_Prop_First, &v);
        if ((int)v != W.top)
        {
            W.top = (int)v;
            redraw();
        }
        break;
    case IDM_HSCROLL:
        if (!mon.d.s)
            break;
        get(W.hbar, MUIA_Prop_First, &v);
        W.end_ms = v * 100.0 + W.range_ms;
        if (W.end_ms >= mon.d.now_ms - 200)
        {
            W.end_ms = mon.d.now_ms;
            if (!W.cursor_on)
                set_following(1);
        }
        else
            set_following(0);
        redraw();
        break;
    case IDM_FOLLOW:
        get(W.follow, MUIA_Selected, &v);
        W.following = v != 0;
        if (v)
            W.cursor_on = 0;
        redraw();
        set_bars();
        break;
    case IDM_LISTKIND:
        get(W.kind, MUIA_Cycle_Active, &v);
        W.list_kind = (int)v;
        fill_list(1);
        break;
    case IDM_LIST:
        get(W.list, MUIA_List_Active, &v);
        if ((LONG)v >= 0 && (LONG)v < W.nlist)
            show_time(W.list_t[v]);
        break;
    case IDM_SAVECSV: save_csv(); break;
    case IDM_SAVESET: save_set(); break;
    case IDM_PICKCSV:
    {
        char path[300];
        const char *p;
        get(W.path, MUIA_String_Contents, &v);
        p = (const char *)v;
        if (gi_gui_ask_file(W.win, "Record to", 1, p && *p ? (const char *)FilePart((CONST_STRPTR)p) : "gpu.csv", path,
                            sizeof(path)))
        {
            set(W.path, MUIA_String_Contents, (IPTR)path);
            nnset(W.record, MUIA_Selected, TRUE);
        }
        break;
    }
    }
}

ULONG mon_gui_signals(void)
{
    return W.win && W.sig >= 0 ? 1UL << W.sig : 0;
}

void mon_gui_update(void)
{
    IPTR open = 0;
    int st = mon.state;
    if (!W.win)
        return;
    get(W.win, MUIA_Window_Open, &open);
    if (st != W.last_state)
    {
        W.last_state = st;
        buttons();
        if (st == MON_ST_IDLE && !open)
            gi_gui_status("Monitoring has ended.");
    }
    if (!open || !W.shown)
        return;
    fill_cards();
    redraw();
    set_bars();
    delays_text();
    fill_list(0);
    status_text(NULL);
}

/*** The window *************************************************************/

static Object *btn(const char *label, const char *help, int id)
{
    Object *b = help_button(label, help);
    if (b)
        DoMethod(b, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)W.app, 2, MUIM_Application_ReturnID, id);
    return b;
}

static Object *cyc(const char **names, int active, const char *help, int id)
{
    Object *c = help_cycle(names, active, 0, help);
    if (c)
        DoMethod(c, MUIM_Notify, MUIA_Cycle_Active, MUIV_EveryTime, (IPTR)W.app, 2, MUIM_Application_ReturnID, id);
    return c;
}

int mon_gui_add(Object *app)
{
    Object *pick;
    W.app = app;
    W.task = FindTask(NULL);
    W.sig = AllocSignal(-1);
    W.range_ms = 60000;
    W.following = 1;
    W.cardv[0] = "All cards";
    W.cardv[1] = NULL;
    if (W.sig < 0 || !(W.cls = MUI_CreateCustomClass(NULL, (CONST_STRPTR)MUIC_Area, NULL, 4, (APTR)view_dispatcher)))
        return 0;
    pick = PopButton(MUII_PopFile);
    W.win = WindowObject,
        MUIA_Window_Title, (IPTR)"GPUInfo: monitoring",
        MUIA_Window_ID, ((ULONG)'G' << 24 | (ULONG)'P' << 16 | (ULONG)'U' << 8 | 'M'),
        MUIA_Window_Width, MUIV_Window_Width_Visible(90),
        MUIA_Window_Height, MUIV_Window_Height_Visible(85),
        WindowContents, VGroup,
            Child, HGroup,
                Child, Label1("Card"), Child, (IPTR)(W.card = cyc(W.cardv, 0, "Which card's readings are shown", IDM_CARD)),
                Child, Label1("Read every"),
                Child, (IPTR)(W.interval = cyc(interval_names, 2, "Slow sensors are read less often", IDM_INTERVAL)),
                Child, Label1("Graphs show"),
                Child, (IPTR)(W.range = cyc(range_names, 1, "Length of the time axis", IDM_RANGE)),
                Child, (IPTR)(W.show = cyc(show_names, 0, "Which readings are shown", IDM_SHOW)),
            End,
            Child, HGroup,
                Child, (IPTR)(W.start = btn("_Start", "Begin measuring, or go on after a pause", IDM_START)),
                Child, (IPTR)(W.pause = btn("_Pause", "Stop measuring for a while; the graphs show a gap", IDM_PAUSE)),
                Child, (IPTR)(W.stop = btn("S_top", "End the session; its history stays until the next start", IDM_STOP)),
                Child, (IPTR)(W.reset = btn("_Reset statistics", "Minimum, maximum, average and delays start again", IDM_RESET)),
                Child, (IPTR)(W.mark = btn("_Mark event", "Note this moment in the graphs and the file", IDM_MARK)),
            End,
            Child, HGroup,
                Child, (IPTR)(W.record = MUI_MakeObject(MUIO_Checkmark, (IPTR)"")),
                Child, Label2("Record to"),
                Child, (IPTR)(W.path = help_string(300, "RAM:gpu.csv",
                    "CSV file written while the session runs")),
                Child, (IPTR)pick,
                Child, (IPTR)(W.csv = btn("Save _CSV...", "Save the history in memory as one file", IDM_SAVECSV)),
                Child, (IPTR)(W.set = btn("Save s_et...", "Save report, history and summary in a new drawer", IDM_SAVESET)),
            End,
            Child, (IPTR)(W.status = TextObject, TextFrame, MUIA_Background, MUII_TextBack, MUIA_Text_SetMin, FALSE, End),
            Child, HGroup,
                MUIA_Group_Spacing, 0,
                Child, VGroup,
                    MUIA_Group_Spacing, 0,
                    Child, (IPTR)(W.view = NewObject(W.cls->mcc_Class, NULL, MUIA_Frame, MUIV_Frame_ReadList,
                        MUIA_FillArea, FALSE, MUIA_CycleChain, 1, TAG_DONE)),
                    Child, (IPTR)(W.hbar = ScrollbarObject, MUIA_Group_Horiz, TRUE, End),
                End,
                Child, (IPTR)(W.vbar = ScrollbarObject, End),
            End,
            Child, (IPTR)(W.detail = TextObject, TextFrame, MUIA_Background, MUII_TextBack, MUIA_Text_SetMin, FALSE, End),
            Child, (IPTR)(W.delays = TextObject, TextFrame, MUIA_Text_Contents, (IPTR)" \n ", MUIA_Background, MUII_TextBack, MUIA_Text_SetMin, FALSE, End),
            Child, HGroup,
                Child, (IPTR)(W.kind = cyc(kind_names, 0, "What the list below shows", IDM_LISTKIND)),
                Child, HSpace(0),
                Child, (IPTR)(W.follow = MUI_MakeObject(MUIO_Checkmark, (IPTR)"")),
                Child, Label1("Graphs follow the time"),
            End,
            Child, ListviewObject,
                MUIA_VertWeight, 22,
                MUIA_Listview_List, (IPTR)(W.list = ListObject, InputListFrame, MUIA_CycleChain, 1,
                    MUIA_List_ConstructHook, MUIV_List_ConstructHook_String,
                    MUIA_List_DestructHook, MUIV_List_DestructHook_String, End),
            End,
        End,
    End;
    if (!W.win)
        return 0;
    set(W.follow, MUIA_Selected, TRUE);
    DoMethod(app, OM_ADDMEMBER, (IPTR)W.win);
    DoMethod(W.win, MUIM_Notify, MUIA_Window_CloseRequest, TRUE, (IPTR)app, 2, MUIM_Application_ReturnID, IDM_CLOSE);
    DoMethod(pick, MUIM_Notify, MUIA_Pressed, FALSE, (IPTR)app, 2, MUIM_Application_ReturnID, IDM_PICKCSV);
    DoMethod(W.vbar, MUIM_Notify, MUIA_Prop_First, MUIV_EveryTime, (IPTR)app, 2, MUIM_Application_ReturnID, IDM_VSCROLL);
    DoMethod(W.hbar, MUIM_Notify, MUIA_Prop_First, MUIV_EveryTime, (IPTR)app, 2, MUIM_Application_ReturnID, IDM_HSCROLL);
    DoMethod(W.follow, MUIM_Notify, MUIA_Selected, MUIV_EveryTime, (IPTR)app, 2, MUIM_Application_ReturnID, IDM_FOLLOW);
    DoMethod(W.list, MUIM_Notify, MUIA_List_Active, MUIV_EveryTime, (IPTR)app, 2, MUIM_Application_ReturnID, IDM_LIST);
    return 1;
}

void mon_gui_exit(void)
{
    if (W.win)
        set(W.win, MUIA_Window_Open, FALSE);
    mon_session_free();
}

void mon_gui_free_class(void)
{
    if (W.cls)
        MUI_DeleteCustomClass(W.cls);
    if (W.sig >= 0 && W.task)
        FreeSignal(W.sig);
    memset(&W, 0, sizeof(W));
    W.sig = -1;
}

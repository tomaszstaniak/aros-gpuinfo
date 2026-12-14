/*
 * GPUInfoProbe: GPUInfo's render test, a program of its own.
 *
 * It opens a small window on the default public screen, creates its own
 * OpenGL context and checks what the renderer produces: solid colours,
 * channel order, alpha blending, clipped edges, an odd-width readback
 * (row pitch), texture uploads in RGBA and BGRA order, whether the window
 * shows what OpenGL read back (presentation), a resize, repeated resizes
 * with a pattern that shows shifted rows and leftovers of the previous
 * frame, a sequence of frames, and the time per frame.
 *
 * SCANOUT sets the Mesa scan-out switches for this process only (local
 * variables, so ENV: and ENVARC: stay as they are): "system" leaves them,
 * "scanout3" and "scanout2" turn scan-out on with that many buffers, "off"
 * turns it off. Where gallium.library can tell, the result says whether the
 * window was shown through a scan-out framebuffer and a hardware plane. A
 * picture on a hardware plane cannot be read from the window, so window
 * checks give "inconclusive" there instead of a false failure.
 *
 * Every step is written to the journal before it runs, and the result file
 * is rewritten after each test, so a crash still leaves the last step and
 * the tests done so far. The results describe this program's context, not
 * the context of the program the report is about.
 *
 *   GPUInfoProbe RESULT=<file> JOURNAL=<file> [SCANOUT=system|scanout3|scanout2|off]
 *                [INJECT=swap|nocontext]
 *
 * INJECT is for testing GPUInfo itself: "swap" exchanges red and blue in
 * every readback, "nocontext" behaves as if no context could be created.
 */
#include <exec/types.h>
#include <exec/memory.h>
#include <dos/dos.h>
#include <dos/var.h>
#include <intuition/intuition.h>
#include <intuition/screens.h>
#include <graphics/displayinfo.h>
#include <cybergraphx/cybergraphics.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>
#include <proto/graphics.h>
#include <proto/cybergraphics.h>
#include <GL/gla.h>
#include <GL/gl.h>
#ifdef GI_ABI_V1
#include <gallium/gallium.h>
#include <proto/gallium.h>
#endif

#include "../json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

const char version_tag[] = "$VER: GPUInfoProbe 0.2 (14.12.2026)";

struct Library *GLBase;
struct Library *CyberGfxBase;
#ifdef GI_ABI_V1
struct Library *GalliumBase;
#endif

#define WIN_W 96
#define WIN_H 64

static BPTR journal;
static const char *result_path;
static gj *result, *tests;
static int inject_swap, failures;
static char first_failure[200];

static long now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long)(tv.tv_sec * 1000L + tv.tv_usec / 1000L);
}

static long long now_us(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000000LL + tv.tv_usec;
}

/* One line, on disk before the step it names runs */
static void jlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void jlog(const char *fmt, ...)
{
    char line[240];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line) - 1, fmt, ap);
    va_end(ap);
    strcat(line, "\n");
    if (journal)
    {
        Write(journal, line, (LONG)strlen(line));
        Flush(journal);
    }
}

static int out_fn(void *ud, const char *buf, size_t len)
{
    return Write((BPTR)ud, (APTR)buf, (LONG)len) == (LONG)len;
}

/* The result as it stands; rewritten after each test */
static void save_result(void)
{
    BPTR fh;
    if (!result_path || !(fh = Open((CONST_STRPTR)result_path, MODE_NEWFILE)))
        return;
    gj_write(result, 2, out_fn, (void *)fh);
    Close(fh);
}

struct rgba
{
    int r, g, b, a;
};

static struct rgba px(const unsigned char *p)
{
    struct rgba c;
    c.r = inject_swap ? p[2] : p[0];
    c.g = p[1];
    c.b = inject_swap ? p[0] : p[2];
    c.a = p[3];
    return c;
}

/* Window pixels: INJECT=swap changes only what OpenGL reads back */
static struct rgba raw(const unsigned char *p)
{
    struct rgba c;
    c.r = p[0];
    c.g = p[1];
    c.b = p[2];
    c.a = p[3];
    return c;
}

static int near(struct rgba a, struct rgba e, int tol)
{
    return abs(a.r - e.r) <= tol && abs(a.g - e.g) <= tol && abs(a.b - e.b) <= tol;
}

static gj *test_begin(const char *name, const char *stage)
{
    gj *t = gj_push(tests, gj_obj());
    jlog("STEP test %s %s", name, stage);
    gj_set_str(t, "name", name);
    gj_set_str(t, "stage", stage);
    return t;
}

static void test_end(gj *t, int pass, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
static void test_end(gj *t, int pass, const char *fmt, ...)
{
    char detail[240];
    va_list ap;
    detail[0] = 0;
    if (fmt)
    {
        va_start(ap, fmt);
        vsnprintf(detail, sizeof(detail), fmt, ap);
        va_end(ap);
    }
    gj_set_str(t, "result", pass ? "pass" : "fail");
    if (detail[0])
        gj_set_str(t, "detail", detail);
    if (!pass)
    {
        failures++;
        if (!first_failure[0])
            snprintf(first_failure, sizeof(first_failure), "%s (%s): %s", gj_get_s(t, "name"),
                     gj_get_s(t, "stage"), detail);
    }
    jlog("RESULT %s %s %s", gj_get_s(t, "name"), pass ? "pass" : "fail", detail);
    save_result();
}

static void test_skip(gj *t, const char *why)
{
    gj_set_str(t, "result", "skip");
    gj_set_str(t, "detail", why);
    jlog("RESULT %s skip %s", gj_get_s(t, "name"), why);
    save_result();
}

/* A window check that cannot see the picture: not a pass, not a failure */
static void test_inconclusive(gj *t, const char *why)
{
    gj_set_str(t, "result", "inconclusive");
    gj_set_str(t, "detail", why);
    jlog("RESULT %s inconclusive %s", gj_get_s(t, "name"), why);
    save_result();
}

static int read_pixel(int x, int y, struct rgba *c)
{
    unsigned char p[4] = { 0, 0, 0, 0 };
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    *c = px(p);
    return glGetError() == GL_NO_ERROR;
}

static void set_expect(gj *t, struct rgba e, struct rgba a, int x, int y)
{
    gj_set(t, "expected", gj_strf("%d,%d,%d", e.r, e.g, e.b));
    gj_set(t, "actual", gj_strf("%d,%d,%d", a.r, a.g, a.b));
    gj_set(t, "at", gj_strf("%d,%d", x, y));
}

/* Points checked for a full-window colour: centre and the four corners */
static int check_points(gj *t, int w, int h, struct rgba e, int tol)
{
    const int pts[5][2] = { { 0, 0 }, { w - 1, 0 }, { 0, h - 1 }, { w - 1, h - 1 }, { w / 2, h / 2 } };
    int i;
    for (i = 0; i < 5; i++)
    {
        struct rgba a;
        if (!read_pixel(pts[i][0], pts[i][1], &a))
        {
            test_end(t, 0, "glReadPixels failed");
            return 0;
        }
        if (!near(a, e, tol))
        {
            set_expect(t, e, a, pts[i][0], pts[i][1]);
            test_end(t, 0, "at %d,%d read %d,%d,%d, expected %d,%d,%d (tolerance %d)", pts[i][0], pts[i][1],
                     a.r, a.g, a.b, e.r, e.g, e.b, tol);
            return 0;
        }
    }
    test_end(t, 1, NULL);
    return 1;
}

static void clear(float r, float g, float b)
{
    glClearColor(r, g, b, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
}

static void ortho(int w, int h)
{
    glViewport(0, 0, w, h);
    glMatrixMode(GL_PROJECTION);
    glLoadIdentity();
    glOrtho(0, w, 0, h, -1, 1);
    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity();
}

/*** Tests ******************************************************************/

static void test_solids(int w, int h)
{
    static const struct { const char *name; float r, g, b; struct rgba e; } c[] =
    {
        { "clear-red",   1, 0, 0, { 255, 0, 0, 255 } },
        { "clear-green", 0, 1, 0, { 0, 255, 0, 255 } },
        { "clear-blue",  0, 0, 1, { 0, 0, 255, 255 } },
        { "clear-white", 1, 1, 1, { 255, 255, 255, 255 } },
    };
    unsigned i;
    for (i = 0; i < sizeof(c) / sizeof(c[0]); i++)
    {
        gj *t = test_begin(c[i].name, "readback");
        clear(c[i].r, c[i].g, c[i].b);
        check_points(t, w, h, c[i].e, 2);
    }
}

/* Three bands side by side: a swapped red and blue shows as such */
static void test_channels(int w, int h)
{
    gj *t = test_begin("channel-order", "readback");
    const struct rgba e[3] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 } };
    int band = w / 3, i;
    glEnable(GL_SCISSOR_TEST);
    for (i = 0; i < 3; i++)
    {
        glScissor(i * band, 0, band, h);
        clear(i == 0, i == 1, i == 2);
    }
    glDisable(GL_SCISSOR_TEST);
    for (i = 0; i < 3; i++)
    {
        struct rgba a;
        int x = i * band + band / 2;
        read_pixel(x, h / 2, &a);
        if (!near(a, e[i], 2))
        {
            set_expect(t, e[i], a, x, h / 2);
            if (i != 1 && near(a, e[2 - i], 2))
                test_end(t, 0, "red and blue are exchanged (band %d read %d,%d,%d)", i, a.r, a.g, a.b);
            else
                test_end(t, 0, "band %d read %d,%d,%d, expected %d,%d,%d", i, a.r, a.g, a.b, e[i].r, e[i].g, e[i].b);
            return;
        }
    }
    test_end(t, 1, NULL);
}

static void test_blend(int w, int h)
{
    gj *t = test_begin("alpha-blend", "readback");
    struct rgba a, e = { 128, 0, 127, 255 };
    ortho(w, h);
    clear(0, 0, 1);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glColor4f(1, 0, 0, 0.5f);
    glBegin(GL_QUADS);
    glVertex2f(0, 0); glVertex2f((float)w, 0); glVertex2f((float)w, (float)h); glVertex2f(0, (float)h);
    glEnd();
    glDisable(GL_BLEND);
    glColor4f(1, 1, 1, 1);
    read_pixel(w / 2, h / 2, &a);
    if (!near(a, e, 4))
    {
        set_expect(t, e, a, w / 2, h / 2);
        test_end(t, 0, "50%% red over blue read %d,%d,%d, expected about 128,0,127", a.r, a.g, a.b);
    }
    else
        test_end(t, 1, NULL);
}

/* A scissored rectangle: its edge pixels in, their neighbours out */
static void test_scissor(int w, int h)
{
    gj *t = test_begin("clipped-edges", "readback");
    const int x0 = 10, y0 = 7, sw = 21, sh = 13;
    const int in[4][2] = { { x0, y0 }, { x0 + sw - 1, y0 }, { x0, y0 + sh - 1 }, { x0 + sw - 1, y0 + sh - 1 } };
    const int out[4][2] = { { x0 - 1, y0 }, { x0 + sw, y0 }, { x0, y0 - 1 }, { x0, y0 + sh } };
    const struct rgba white = { 255, 255, 255, 255 }, black = { 0, 0, 0, 255 };
    int i;
    (void)w; (void)h;
    clear(0, 0, 0);
    glEnable(GL_SCISSOR_TEST);
    glScissor(x0, y0, sw, sh);
    clear(1, 1, 1);
    glDisable(GL_SCISSOR_TEST);
    for (i = 0; i < 4; i++)
    {
        struct rgba a;
        read_pixel(in[i][0], in[i][1], &a);
        if (!near(a, white, 2))
        {
            set_expect(t, white, a, in[i][0], in[i][1]);
            test_end(t, 0, "edge pixel %d,%d inside the clip is %d,%d,%d", in[i][0], in[i][1], a.r, a.g, a.b);
            return;
        }
        read_pixel(out[i][0], out[i][1], &a);
        if (!near(a, black, 2))
        {
            set_expect(t, black, a, out[i][0], out[i][1]);
            test_end(t, 0, "pixel %d,%d outside the clip was drawn (%d,%d,%d)", out[i][0], out[i][1], a.r, a.g, a.b);
            return;
        }
    }
    test_end(t, 1, NULL);
}

/* 33 one-pixel columns read back in one call with byte packing: a wrong
   row pitch shifts the colours of later rows */
static void test_pitch(int w, int h)
{
    gj *t = test_begin("odd-width-readback", "readback");
    const int cw = 33, ch = 5;
    unsigned char *buf;
    int x, y;
    if (w < cw || h < ch)
    {
        test_skip(t, "window too small");
        return;
    }
    glEnable(GL_SCISSOR_TEST);
    for (x = 0; x < cw; x++)
    {
        glScissor(x, 0, 1, ch);
        clear((float)(x * 7 % 256) / 255.0f, (float)(x * 3 % 256) / 255.0f, (float)(255 - x * 5) / 255.0f);
    }
    glDisable(GL_SCISSOR_TEST);
    if (!(buf = calloc(1, (size_t)cw * ch * 4 + 16)))
    {
        test_skip(t, "out of memory");
        return;
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, cw, ch, GL_RGBA, GL_UNSIGNED_BYTE, buf);
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    for (y = 0; y < ch; y++)
    {
        for (x = 0; x < cw; x++)
        {
            struct rgba a = px(buf + ((size_t)y * cw + x) * 4);
            struct rgba e = { x * 7 % 256, x * 3 % 256, 255 - x * 5, 255 };
            if (!near(a, e, 2))
            {
                set_expect(t, e, a, x, y);
                test_end(t, 0, "first mismatch at column %d row %d: %d,%d,%d, expected %d,%d,%d", x, y,
                         a.r, a.g, a.b, e.r, e.g, e.b);
                free(buf);
                return;
            }
        }
    }
    free(buf);
    test_end(t, 1, NULL);
}

/* A 2x2 texture drawn 1:1 per quadrant, uploaded as RGBA and as BGRA */
static void test_texture(int w, int h, int bgra)
{
    gj *t = test_begin(bgra ? "texture-bgra" : "texture-rgba", "readback");
    static const unsigned char rgba[16] = { 255, 0, 0, 255,  0, 255, 0, 255,  0, 0, 255, 255,  255, 255, 255, 255 };
    unsigned char up[16];
    const struct rgba e[4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 255, 255, 255, 255 } };
    GLuint tex = 0;
    int i, q = (w < h ? w : h) / 2;
    GLenum err;
    for (i = 0; i < 4; i++)
    {
        up[i * 4 + 0] = bgra ? rgba[i * 4 + 2] : rgba[i * 4 + 0];
        up[i * 4 + 1] = rgba[i * 4 + 1];
        up[i * 4 + 2] = bgra ? rgba[i * 4 + 0] : rgba[i * 4 + 2];
        up[i * 4 + 3] = rgba[i * 4 + 3];
    }
    ortho(w, h);
    clear(0, 0, 0);
    glGetError();
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, bgra ? GL_BGRA : GL_RGBA, GL_UNSIGNED_BYTE, up);
    if ((err = glGetError()) != GL_NO_ERROR)
    {
        glDeleteTextures(1, &tex);
        if (bgra)
            test_skip(t, "GL_BGRA uploads not accepted by this context");
        else
            test_end(t, 0, "glTexImage2D error 0x%x", (unsigned)err);
        return;
    }
    glEnable(GL_TEXTURE_2D);
    glColor4f(1, 1, 1, 1);
    glBegin(GL_QUADS);
    glTexCoord2f(0, 0); glVertex2f(0, 0);
    glTexCoord2f(1, 0); glVertex2f((float)(2 * q), 0);
    glTexCoord2f(1, 1); glVertex2f((float)(2 * q), (float)(2 * q));
    glTexCoord2f(0, 1); glVertex2f(0, (float)(2 * q));
    glEnd();
    glDisable(GL_TEXTURE_2D);
    glDeleteTextures(1, &tex);
    /* texel (0,0) is drawn at the bottom left */
    for (i = 0; i < 4; i++)
    {
        int x = (i % 2) * q + q / 2, y = (i / 2) * q + q / 2;
        struct rgba a;
        read_pixel(x, y, &a);
        if (!near(a, e[i], 2))
        {
            set_expect(t, e[i], a, x, y);
            test_end(t, 0, "texel %d drawn as %d,%d,%d, expected %d,%d,%d%s", i, a.r, a.g, a.b, e[i].r, e[i].g, e[i].b,
                     (i != 1 && i != 3 && near(a, e[2 - i], 2)) ? " (red and blue exchanged)" : "");
            return;
        }
    }
    test_end(t, 1, NULL);
}

/*** Scan-out state *********************************************************/

/* What gallium.library says about the test window's presentation */
struct sostate
{
    int known;      /* the library could be asked */
    int active;     /* a scan-out framebuffer belongs to the window */
    int on_plane;   /* a hardware plane shows it: the window cannot be read */
    int buffers;
};

static struct sostate read_scanout(struct Window *win, gj *o)
{
    struct sostate st;
    memset(&st, 0, sizeof(st));
#ifdef GI_ABI_V1
    if (!GalliumBase)
    {
        gj_put(o, "query", gj_str("gallium.library could not be opened"));
        return st;
    }
    gj_put(o, "gallium_library", gj_strf("%u.%u", (unsigned)GalliumBase->lib_Version,
                                         (unsigned)GalliumBase->lib_Revision));
    if (GalliumBase->lib_Version < 26 || (GalliumBase->lib_Version == 26 && GalliumBase->lib_Revision < 1))
    {
        gj_put(o, "query", gj_str("this gallium.library cannot report scan-out (26.1 or later can)"));
        return st;
    }
    st.known = 1;
    gj_put(o, "query", gj_str("ok"));
    {
        APTR fb = FindScanoutFrameBuffer(win);
        st.active = fb != NULL;
        gj_put(o, "active", gj_bool(st.active));
        if (fb)
        {
            st.on_plane = GetScanoutFrameBufferAttr(fb, SFBA_OnPlane) ? 1 : 0;
            st.buffers = (int)GetScanoutFrameBufferAttr(fb, SFBA_Buffers);
            gj_put(o, "buffers", gj_int(st.buffers));
            gj_put(o, "on_plane", gj_bool(st.on_plane));
            gj_put(o, "swaps", gj_int((long long)GetScanoutFrameBufferAttr(fb, SFBA_Swaps)));
            if (GalliumBase->lib_Revision >= 2 || GalliumBase->lib_Version > 26)
                gj_put(o, "no_wait", gj_bool(GetScanoutFrameBufferAttr(fb, SFBA_NoWait) ? 1 : 0));
        }
    }
#else
    (void)win;
    gj_put(o, "query", gj_str("not available on this system"));
#endif
    return st;
}

/*** Presentation mode ******************************************************/

static const char *const sovars[2] = { "MESA3DGL_NOSCANOUT", "MESA3DGL_SCANOUT_BUFFERS" };

/* Local variables of this process: Mesa's GetVar() finds them before ENV: */
static void apply_mode(const char *mode, gj *res)
{
    gj *req = gj_obj(), *sys = gj_obj();
    char val[32];
    int i;
    for (i = 0; i < 2; i++)
        gj_set(sys, sovars[i], GetVar((CONST_STRPTR)sovars[i], (STRPTR)val, sizeof(val), GVF_GLOBAL_ONLY) >= 0 ?
               gj_str(val) : gj_null());
    if (!mode || !strcmp(mode, "system"))
        mode = "system";
    else if (!strcmp(mode, "off"))
    {
        SetVar((CONST_STRPTR)sovars[0], (CONST_STRPTR)"1", -1, GVF_LOCAL_ONLY | LV_VAR);
        gj_set_str(req, sovars[0], "1");
    }
    else if (!strcmp(mode, "scanout3") || !strcmp(mode, "scanout2"))
    {
        /* an empty local value hides a global MESA3DGL_NOSCANOUT */
        SetVar((CONST_STRPTR)sovars[0], (CONST_STRPTR)"", 0, GVF_LOCAL_ONLY | LV_VAR);
        SetVar((CONST_STRPTR)sovars[1], (CONST_STRPTR)(mode[7] == '3' ? "3" : "2"), -1, GVF_LOCAL_ONLY | LV_VAR);
        gj_set_str(req, sovars[0], "");
        gj_set_str(req, sovars[1], mode[7] == '3' ? "3" : "2");
    }
    else
        mode = "system";
    gj_put(res, "mode", gj_str(mode));
    gj_put(res, "env_system", sys);
    gj_put(res, "env_set_for_test", req);
    /* what Mesa will read: GetVar() with no flags, local first */
    {
        gj *eff = gj_obj();
        for (i = 0; i < 2; i++)
            gj_set(eff, sovars[i], GetVar((CONST_STRPTR)sovars[i], (STRPTR)val, sizeof(val), 0) >= 0 ?
                   gj_str(val) : gj_null());
        gj_put(res, "env_seen_by_mesa", eff);
    }
}

/*** Window readback ********************************************************/

/* Why the window cannot be read, or NULL */
static const char *window_unreadable(struct Window *win)
{
    if (!CyberGfxBase || GetBitMapAttr(win->RPort->BitMap, BMA_DEPTH) < 15)
        return "the screen is not a true-colour CyberGraphX screen";
    if (win->WLayer && win->WLayer->ClipRect == NULL)
        return "the window is fully covered";
    return NULL;
}

/* The window's inner area, top row first, RGBA */
static unsigned char *read_window(struct Window *win, int w, int h)
{
    unsigned char *buf = calloc(1, (size_t)w * h * 4);
    if (buf && ReadPixelArray(buf, 0, 0, (UWORD)(w * 4), win->RPort, win->BorderLeft, win->BorderTop, (UWORD)w, (UWORD)h,
                              RECTFMT_RGBA) != (ULONG)w * h)
    {
        free(buf);
        return NULL;
    }
    return buf;
}

/* What the test does when a hardware plane shows the window */
static const char plane_note[] =
    "the window is shown by a hardware plane (scan-out); reading the window cannot see that picture. "
    "Check the screen by eye, or compare with scan-out off";

/*** Test pattern ***********************************************************/

/* Pixel (x, y) of frame k, y counted from the top of the window: red holds
   the row, green the column, blue the frame. A shifted row, a column offset
   and a leftover of the previous frame can be told apart. Windows stay below
   128 rows and 256 columns so every row and column has its own value. */
static int tag_of(int k)
{
    static const unsigned char t[8] = { 40, 200, 90, 240, 20, 140, 60, 180 };
    return t[k & 7];
}

static int draw_pattern(int w, int h, int k)
{
    unsigned char *buf = malloc((size_t)w * h * 4);
    int x, gy;
    if (!buf)
        return 0;
    for (gy = 0; gy < h; gy++)
    {
        int y = h - 1 - gy;
        unsigned char *p = buf + (size_t)gy * w * 4;
        for (x = 0; x < w; x++, p += 4)
        {
            p[0] = (unsigned char)((y * 2) & 255);
            p[1] = (unsigned char)(x & 255);
            p[2] = (unsigned char)tag_of(k);
            p[3] = 255;
        }
    }
    ortho(w, h);
    glDisable(GL_BLEND);
    glDisable(GL_TEXTURE_2D);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glRasterPos2i(0, 0);
    glDrawPixels(w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    free(buf);
    return 1;
}

struct pstat
{
    long total, bad, stale, shifted, other;
    int shift;                  /* most common row shift of shifted pixels */
    int fx, fy;                 /* first wrong pixel */
    struct rgba first;
};

/* Compares an image (window order: top row first) with frame k */
static void check_pattern(const unsigned char *buf, int w, int h, int from_gl, int k, int tol, struct pstat *s)
{
    int hist[128], x, row, best = 0, i;
    memset(s, 0, sizeof(*s));
    memset(hist, 0, sizeof(hist));
    s->fx = s->fy = -1;
    for (row = 0; row < h; row++)
    {
        int y = from_gl ? h - 1 - row : row;
        const unsigned char *p = buf + (size_t)row * w * 4;
        for (x = 0; x < w; x++, p += 4)
        {
            struct rgba a = from_gl ? px(p) : raw(p);
            struct rgba e = { (y * 2) & 255, x & 255, tag_of(k), 255 };
            s->total++;
            if (near(a, e, tol))
                continue;
            s->bad++;
            if (s->fx < 0)
            {
                s->fx = x;
                s->fy = y;
                s->first = a;
            }
            if (k > 0 && abs(a.b - tag_of(k - 1)) <= tol && abs(a.b - tag_of(k)) > tol)
                s->stale++;
            else if (abs(a.b - tag_of(k)) <= tol)
            {
                int d = ((a.r / 2) - y + 64 + 128) % 128 - 64;
                s->shifted++;
                hist[d + 64]++;
            }
            else
                s->other++;
        }
    }
    for (i = 0; i < 128; i++)
        if (hist[i] > hist[best])
            best = i;
    s->shift = best - 64;
}

static void describe_pattern(char *out, size_t n, const struct pstat *s)
{
    long pct = s->total ? (s->bad * 100 + s->total - 1) / s->total : 0;
    if (!s->bad)
        snprintf(out, n, "ok");
    else if (s->stale * 2 > s->bad)
        snprintf(out, n, "%ld%% of the picture is from the previous frame", pct);
    else if (s->shifted * 2 > s->bad && s->shift)
        snprintf(out, n, "rows shifted by %d (%ld%% of the pixels)", s->shift, pct);
    else if (s->shifted * 2 > s->bad)
        snprintf(out, n, "columns shifted (%ld%% of the pixels)", pct);
    else
        snprintf(out, n, "%ld%% of the pixels are wrong, first at %d,%d: %d,%d,%d", pct, s->fx, s->fy, s->first.r,
                 s->first.g, s->first.b);
}

/*** Window tests ***********************************************************/

/* What the window shows after the swap, read from its RastPort */
static void test_presentation(struct Window *win, GLAContext ctx, int w, int h)
{
    gj *t = test_begin("presentation", "presentation");
    struct rgba e = { 255, 0, 255, 255 }, a;
    struct sostate so;
    const char *why;
    unsigned char *buf;
    int ok;

    /* first the buffer itself */
    clear(1, 0, 1);
    read_pixel(w / 2, h / 2, &a);
    ok = near(a, e, 2);
    if (!ok)
    {
        set_expect(t, e, a, w / 2, h / 2);
        gj_put(t, "stage", gj_str("readback"));
        test_end(t, 0, "the GL buffer itself is wrong before presenting (%d,%d,%d)", a.r, a.g, a.b);
        return;
    }
    glASwapBuffers(ctx);
    glFinish();
    Delay(10);
    so = read_scanout(win, gj_put(result, "scanout", gj_obj()));
    if ((why = window_unreadable(win)))
    {
        test_skip(t, why);
        return;
    }
    if (so.on_plane)
    {
        test_inconclusive(t, plane_note);
        return;
    }
    if (!(buf = read_window(win, w, h)))
    {
        test_skip(t, "could not read the entire window");
        return;
    }
    {
        const int pts[3][2] = { { w / 2, h / 2 }, { 1, 1 }, { w - 2, h - 2 } };
        int i;
        for (i = 0; i < 3; i++)
        {
            const unsigned char *p = buf + ((size_t)pts[i][1] * w + pts[i][0]) * 4;
            struct rgba s;
            s.r = p[0]; s.g = p[1]; s.b = p[2]; s.a = p[3];
            if (!near(s, e, 4))
            {
                set_expect(t, e, s, pts[i][0], pts[i][1]);
                gj_set_str(t, "readback", "correct");
                free(buf);
                test_end(t, 0, "OpenGL read back the right colour but the window shows %d,%d,%d at %d,%d: "
                         "the picture is lost or changed on its way to the screen%s", s.r, s.g, s.b, pts[i][0],
                         pts[i][1], so.active ? " (scan-out framebuffer, composited)" : "");
                return;
            }
        }
    }
    free(buf);
    test_end(t, 1, so.active ? "scan-out, composited" : NULL);
}

static int wait_newsize(struct Window *win, int ms)
{
    long end = now_ms() + ms;
    while (now_ms() < end)
    {
        struct IntuiMessage *m;
        int got = 0;
        while ((m = (struct IntuiMessage *)GetMsg(win->UserPort)))
        {
            if (m->Class == IDCMP_NEWSIZE)
                got = 1;
            ReplyMsg((struct Message *)m);
        }
        if (got)
            return 1;
        Delay(1);
    }
    return 0;
}

/* Resizes the window to an inner size and points the context at it */
static int resize_to(struct Window *win, GLAContext ctx, int tw, int th, int *w, int *h)
{
    int cw = win->Width - win->BorderLeft - win->BorderRight;
    int ch = win->Height - win->BorderTop - win->BorderBottom;
    if (tw != cw || th != ch)
    {
        SizeWindow(win, tw - cw, th - ch);
        if (!wait_newsize(win, 3000))
            return 0;
    }
    *w = win->Width - win->BorderLeft - win->BorderRight;
    *h = win->Height - win->BorderTop - win->BorderBottom;
    {
        struct TagItem tags[] =
        {
            { GLA_Window, (IPTR)win },
            { GLA_Left, win->BorderLeft }, { GLA_Top, win->BorderTop },
            { GLA_Width, *w }, { GLA_Height, *h },
            { TAG_DONE, 0 }
        };
        glASetRast(ctx, tags);
    }
    glAMakeCurrent(ctx);
    glViewport(0, 0, *w, *h);
    return 1;
}

static void test_resize(struct Window *win, GLAContext ctx, int *w, int *h)
{
    gj *t = test_begin("resize", "readback");
    int nw, nh;
    struct rgba a, e = { 255, 255, 0, 255 };
    if (!resize_to(win, ctx, *w + 31, *h + 17, &nw, &nh))
    {
        test_skip(t, "the window could not be made larger");
        return;
    }
    clear(1, 1, 0);
    read_pixel(nw - 1, nh - 1, &a);
    gj_set(t, "size", gj_strf("%dx%d", nw, nh));
    if (!near(a, e, 2))
    {
        set_expect(t, e, a, nw - 1, nh - 1);
        test_end(t, 0, "after growing to %dx%d the far corner reads %d,%d,%d: the buffer kept its old size", nw, nh,
                 a.r, a.g, a.b);
    }
    else
        test_end(t, 1, NULL);
    *w = nw;
    *h = nh;
    /* a program shows a frame after a resize; the next tests start there */
    glASwapBuffers(ctx);
    glFinish();
}

/* Two resizes with no frame between them, as when a window is dragged
   faster than the program draws. Checked twice: once with glDrawPixels as
   the first call after the resizes, once with glClear first. */
static void test_resize_twice(struct Window *win, GLAContext ctx, int *w, int *h)
{
    gj *t = test_begin("resize-twice", "readback");
    int pass, nw = *w, nh = *h, bad = 0;
    char d[160], first[240] = "";
    for (pass = 0; pass < 2; pass++)
    {
        struct pstat ps;
        unsigned char *buf;
        int base_w = nw, base_h = nh;
        if (!resize_to(win, ctx, base_w + 20, base_h + 10, &nw, &nh) ||
            !resize_to(win, ctx, base_w + 37, base_h + 21, &nw, &nh))
        {
            test_skip(t, "the window could not be resized");
            *w = nw;
            *h = nh;
            return;
        }
        if (pass == 1)
            clear(0, 0, 0);
        if (!draw_pattern(nw, nh, pass))
            break;
        glFinish();
        if (!(buf = malloc((size_t)nw * nh * 4)))
            break;
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, nw, nh, GL_RGBA, GL_UNSIGNED_BYTE, buf);
        glPixelStorei(GL_PACK_ALIGNMENT, 4);
        check_pattern(buf, nw, nh, 1, pass, 2, &ps);
        free(buf);
        describe_pattern(d, sizeof(d), &ps);
        gj_set_str(t, pass ? "with_clear_first" : "with_drawpixels_first", d);
        if (ps.bad)
        {
            bad |= 1 << pass;
            if (!first[0])
                snprintf(first, sizeof(first), "%s at %dx%d: %s", pass ? "glClear first" : "glDrawPixels first",
                         nw, nh, d);
        }
        glASwapBuffers(ctx);
        glFinish();
        /* back to the size before, with a frame */
        resize_to(win, ctx, base_w, base_h, &nw, &nh);
        clear(0, 0, 0);
        glASwapBuffers(ctx);
        glFinish();
    }
    *w = nw;
    *h = nh;
    if (pass < 2 && !bad)
        test_skip(t, "out of memory");
    else if (bad == 1 && pass == 2)
        test_end(t, 0, "after two resizes with no frame between, the first glDrawPixels went to a buffer of the "
                 "old size (%s). With glClear first the frame was right", first);
    else if (bad)
        test_end(t, 0, "after two resizes with no frame between: %s", first);
    else
        test_end(t, 1, NULL);
}

/* Grow and shrink several times; after each step the GL buffer and the
   window must show the new frame at the new size, without shifted rows or
   parts of the previous frame. */
static void test_resize_cycles(struct Window *win, GLAContext ctx, int *w, int *h)
{
    static const int sizes[][2] = { { 136, 88 }, { 111, 73 }, { 171, 109 }, { 96, 64 }, { 109, 71 }, { 150, 120 },
                                    { 96, 64 } };
    gj *t = test_begin("resize-cycles", "presentation"), *steps = gj_set_arr(t, "steps");
    const char *why = NULL;
    int tol = GetBitMapAttr(win->RPort->BitMap, BMA_DEPTH) <= 16 ? 8 : 3;
    int i, nw = *w, nh = *h, gl_bad = 0, win_bad = 0, inconclusive = 0;
    char first[240] = "", d[160];
    for (i = 0; i < (int)(sizeof(sizes) / sizeof(sizes[0])); i++)
    {
        gj *st = gj_push(steps, gj_obj());
        struct pstat ps;
        struct sostate so;
        unsigned char *buf;
        jlog("STEP resize-cycles %d to %dx%d", i + 1, sizes[i][0], sizes[i][1]);
        if (!resize_to(win, ctx, sizes[i][0], sizes[i][1], &nw, &nh))
        {
            gj_set_str(st, "size", "not resized");
            why = "the window could not be resized";
            break;
        }
        gj_set(st, "size", gj_strf("%dx%d", nw, nh));
        if (!draw_pattern(nw, nh, i))
        {
            why = "out of memory";
            break;
        }
        glFinish();
        if ((buf = malloc((size_t)nw * nh * 4)))
        {
            glPixelStorei(GL_PACK_ALIGNMENT, 1);
            glReadPixels(0, 0, nw, nh, GL_RGBA, GL_UNSIGNED_BYTE, buf);
            glPixelStorei(GL_PACK_ALIGNMENT, 4);
            check_pattern(buf, nw, nh, 1, i, 2, &ps);
            free(buf);
            describe_pattern(d, sizeof(d), &ps);
            gj_set_str(st, "gl", d);
            if (ps.bad)
            {
                if (!gl_bad++)
                    snprintf(first, sizeof(first), "step %d (%dx%d), OpenGL buffer: %s", i + 1, nw, nh, d);
            }
        }
        else
        {
            why = "out of memory";
            break;
        }
        glASwapBuffers(ctx);
        glFinish();
        Delay(3);
        so = read_scanout(win, gj_set_obj(st, "scanout"));
        if ((why = window_unreadable(win)))
        {
            gj_set_str(st, "window", why);
            break;
        }
        else if (so.on_plane)
        {
            gj_set_str(st, "window", "hardware plane, not readable");
            inconclusive++;
        }
        else if ((buf = read_window(win, nw, nh)))
        {
            check_pattern(buf, nw, nh, 0, i, tol, &ps);
            free(buf);
            describe_pattern(d, sizeof(d), &ps);
            gj_set_str(st, "window", d);
            if (ps.bad)
            {
                win_bad++;
                if (!first[0])
                    snprintf(first, sizeof(first), "step %d (%dx%d), window: %s", i + 1, nw, nh, d);
            }
        }
        else
        {
            why = "could not read the entire window";
            break;
        }
    }
    *w = nw;
    *h = nh;
    if (gl_bad)
        gj_put(t, "stage", gj_str("readback"));
    if (gl_bad || win_bad)
        test_end(t, 0, "%s", first);
    else if (why)
        test_skip(t, why);
    else if (inconclusive)
        test_inconclusive(t, plane_note);
    else
        test_end(t, 1, "%d resizes, buffer and window right each time", i);
}

/* Six different frames in a row: after each swap the window must show
   that frame, not the one before it */
static void test_frame_sequence(struct Window *win, GLAContext ctx, int w, int h)
{
    gj *t = test_begin("frame-sequence", "presentation");
    const char *why = window_unreadable(win);
    int tol, k, current = 0, late = 0, other = 0;
    char first[200] = "", d[160];
    struct sostate so;
    if (why)
    {
        test_skip(t, why);
        return;
    }
    tol = GetBitMapAttr(win->RPort->BitMap, BMA_DEPTH) <= 16 ? 8 : 3;
    so = read_scanout(win, gj_set_obj(t, "scanout"));
    if (so.on_plane)
    {
        test_inconclusive(t, plane_note);
        return;
    }
    for (k = 0; k < 6; k++)
    {
        struct pstat ps;
        unsigned char *buf;
        if (!draw_pattern(w, h, k))
            break;
        glASwapBuffers(ctx);
        glFinish();
        Delay(3);
        if (!(buf = read_window(win, w, h)))
            break;
        check_pattern(buf, w, h, 0, k, tol, &ps);
        free(buf);
        if (!ps.bad)
            current++;
        else if (ps.stale * 2 > ps.total)
            late++;
        else
        {
            other++;
            if (!first[0])
            {
                describe_pattern(d, sizeof(d), &ps);
                snprintf(first, sizeof(first), "frame %d: %s", k + 1, d);
            }
        }
    }
    gj_set_int(t, "frames", k);
    gj_set_int(t, "shown_on_time", current);
    gj_set_int(t, "shown_one_frame_late", late);
    gj_set_int(t, "wrong", other);
    if (late && !other)
        test_end(t, 0, "the window showed the previous frame after %d of %d swaps", late, k);
    else if (other)
        test_end(t, 0, "%s", first);
    else if (k < 6)
        test_skip(t, "could not draw or read every frame");
    else
        test_end(t, 1, "%d frames, each shown after its swap", k);
}

static int cmp_ll(const void *a, const void *b)
{
    long long x = *(const long long *)a, y = *(const long long *)b;
    return x < y ? -1 : x > y;
}

/* Clear and swap, each frame finished before the next: time per frame in
   microseconds, so fast frames do not round to 0 */
static void test_frames(GLAContext ctx, int w, int h)
{
    enum { N = 60 };
    gj *t = test_begin("frame-time", "presentation");
    long long us[N], sorted[N], prev, sum = 0;
    int i;
    (void)w; (void)h;
    clear(0.2f, 0.3f, 0.5f);
    glASwapBuffers(ctx);
    glFinish();
    prev = now_us();
    for (i = 0; i < N; i++)
    {
        long long now;
        clear((i & 1) ? 0.2f : 0.4f, 0.3f, 0.5f);
        glASwapBuffers(ctx);
        glFinish();
        now = now_us();
        us[i] = now - prev;
        prev = now;
        sum += us[i];
    }
    memcpy(sorted, us, sizeof(us));
    qsort(sorted, N, sizeof(sorted[0]), cmp_ll);
    gj_set_int(t, "frames", N);
    gj_set(t, "frame_ms_avg", gj_real(sum / 1000.0 / N, 2));
    gj_set(t, "frame_ms_min", gj_real(sorted[0] / 1000.0, 2));
    gj_set(t, "frame_ms_max", gj_real(sorted[N - 1] / 1000.0, 2));
    gj_set(t, "frame_ms_p95", gj_real(sorted[(N * 95) / 100 - 1] / 1000.0, 2));
    gj_set_int(t, "ms_per_frame", (sum / N + 500) / 1000);
    test_end(t, 1, "%.2f ms per frame on average (min %.2f, max %.2f, 95%% under %.2f), clear and swap, %d frames",
             sum / 1000.0 / N, sorted[0] / 1000.0, sorted[N - 1] / 1000.0, sorted[(N * 95) / 100 - 1] / 1000.0, N);
}

/*** Main *******************************************************************/

static int count_words(const char *s)
{
    int n = 0, in = 0;
    for (; s && *s; s++)
    {
        if (*s == ' ')
            in = 0;
        else if (!in)
        {
            in = 1;
            n++;
        }
    }
    return n;
}

int main(void)
{
    static const char template_[] = "RESULT/K/A,JOURNAL/K/A,SCANOUT/K,INJECT/K";
    IPTR args[4] = { 0, 0, 0, 0 };
    struct RDArgs *rd;
    struct Screen *scr = NULL;
    struct Window *win = NULL;
    GLAContext ctx = NULL;
    int w = WIN_W, h = WIN_H, rc = RETURN_OK;
    long t0;
    char var[200];

    if (!(rd = ReadArgs((CONST_STRPTR)template_, (void *)args, NULL)))
    {
        PrintFault(IoErr(), (CONST_STRPTR)"GPUInfoProbe");
        return RETURN_ERROR;
    }
    result_path = (const char *)args[0];
    journal = Open((CONST_STRPTR)args[1], MODE_NEWFILE);
    if (args[3] && !strcmp((const char *)args[3], "swap"))
        inject_swap = 1;

    result = gj_obj();
    gj_put(result, "status", gj_str( "running"));
    gj_set_str(result, "tool", "GPUInfoProbe 0.2");
    gj_set_str(result, "scope", "this test's own OpenGL context in a small window on the default public "
               "screen; not the context of the program the report is about");
    if (inject_swap)
        gj_put(result, "injected", gj_str( "red and blue exchanged in every readback (test of GPUInfo itself)"));
    tests = gj_arr();
    gj_set(result, "tests", tests);
    jlog("START GPUInfoProbe 0.2");
    /* before gl.library: Mesa reads the switches when it makes a context */
    apply_mode((const char *)args[2], result);
    jlog("INFO mode %s", gj_get_s(result, "mode"));
    save_result();

    jlog("STEP open gl.library");
    if (args[3] && !strcmp((const char *)args[3], "nocontext"))
    {
        gj_put(result, "injected", gj_str( "no context (test of GPUInfo itself)"));
        gj_put(result, "status", gj_str( "no_context"));
        gj_put(result, "first_failure", gj_str( "context creation refused (injected)"));
        goto done;
    }
    if (!(GLBase = OpenLibrary((CONST_STRPTR)"gl.library", 20)))
    {
        gj_put(result, "status", gj_str( "no_context"));
        gj_put(result, "first_failure", gj_str( "gl.library 20 or later is not installed"));
        goto done;
    }
    gj_set(result, "gl_library", gj_strf("%u.%u", (unsigned)GLBase->lib_Version, (unsigned)GLBase->lib_Revision));
    CyberGfxBase = OpenLibrary((CONST_STRPTR)"cybergraphics.library", 0);
#ifdef GI_ABI_V1
    GalliumBase = OpenLibrary((CONST_STRPTR)"gallium.library", 0);
#endif

    jlog("STEP lock the default public screen");
    if (!(scr = LockPubScreen(NULL)))
    {
        gj_put(result, "status", gj_str( "no_context"));
        gj_put(result, "first_failure", gj_str( "no public screen"));
        goto done;
    }
    {
        ULONG modeid = GetVPModeID(&scr->ViewPort);
        struct NameInfo ni;
        const char *mname = "?";
        if (modeid != (ULONG)INVALID_ID && GetDisplayInfoData(NULL, (UBYTE *)&ni, sizeof(ni), DTAG_NAME, modeid) > 0)
            mname = (const char *)ni.Name;
        gj_set(result, "screen", gj_strf("%dx%d, depth %d, %s", scr->Width, scr->Height,
                                         (int)GetBitMapAttr(scr->RastPort.BitMap, BMA_DEPTH), mname));
    }

    jlog("STEP open the window");
    win = OpenWindowTags(NULL,
                         WA_PubScreen, (IPTR)scr,
                         WA_Title, (IPTR)"GPUInfo render test",
                         WA_Left, 16, WA_Top, scr->BarHeight + 16,
                         WA_InnerWidth, WIN_W, WA_InnerHeight, WIN_H,
                         WA_DragBar, TRUE, WA_DepthGadget, TRUE, WA_SizeGadget, FALSE,
                         WA_MinWidth, 32, WA_MinHeight, 24, WA_MaxWidth, ~0, WA_MaxHeight, ~0,
                         WA_Activate, FALSE, WA_SmartRefresh, TRUE, WA_GimmeZeroZero, FALSE,
                         WA_NoCareRefresh, TRUE, WA_IDCMP, IDCMP_NEWSIZE,
                         TAG_DONE);
    if (!win)
    {
        gj_put(result, "status", gj_str( "no_context"));
        gj_put(result, "first_failure", gj_str( "the test window could not be opened"));
        goto done;
    }
    WindowToFront(win);

    jlog("STEP create the OpenGL context (glACreateContext)");
    {
        struct TagItem tags[] =
        {
            { GLA_Window, (IPTR)win },
            { GLA_Left, win->BorderLeft }, { GLA_Top, win->BorderTop },
            { GLA_Width, WIN_W }, { GLA_Height, WIN_H },
            { GLA_DoubleBuf, GL_TRUE }, { GLA_RGBMode, GL_TRUE },
            { GLA_NoStencil, GL_TRUE }, { GLA_NoAccum, GL_TRUE },
            { TAG_DONE, 0 }
        };
        t0 = now_ms();
        ctx = glACreateContext(tags);
        gj_set_int(result, "context_ms", now_ms() - t0);
    }
    if (GetVar((CONST_STRPTR)"VirGL-Status", (STRPTR)var, sizeof(var), GVF_GLOBAL_ONLY) >= 0)
        gj_set_str(result, "virgl_status_at_context", var);
    if (!ctx)
    {
        gj_put(result, "status", gj_str( "no_context"));
        gj_put(result, "first_failure", gj_str( "glACreateContext returned no context"));
        goto done;
    }
    jlog("STEP make it current and read the GL strings");
    glAMakeCurrent(ctx);
    {
        const char *v = (const char *)glGetString(GL_VENDOR);
        const char *r = (const char *)glGetString(GL_RENDERER);
        const char *ver = (const char *)glGetString(GL_VERSION);
        const char *ext = (const char *)glGetString(GL_EXTENSIONS);
        GLint mts = 0, vp[2] = { 0, 0 };
        gj_set(result, "vendor", gj_str(v));
        gj_set(result, "renderer", gj_str(r));
        gj_set(result, "version", gj_str(ver));
        if (ver && ver[0] >= '2')
            gj_set(result, "glsl", gj_str((const char *)glGetString(0x8B8C /* GL_SHADING_LANGUAGE_VERSION */)));
        gj_set_int(result, "extensions", count_words(ext));
        glGetIntegerv(GL_MAX_TEXTURE_SIZE, &mts);
        glGetIntegerv(GL_MAX_VIEWPORT_DIMS, vp);
        gj_set_int(result, "max_texture_size", mts);
        gj_set(result, "max_viewport", gj_strf("%dx%d", (int)vp[0], (int)vp[1]));
        jlog("INFO renderer %s", r ? r : "(null)");
    }
    save_result();
    glReadBuffer(GL_BACK);
    glDrawBuffer(GL_BACK);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_DITHER);

    test_solids(w, h);
    test_channels(w, h);
    test_blend(w, h);
    test_scissor(w, h);
    test_pitch(w, h);
    test_texture(w, h, 0);
    test_texture(w, h, 1);
    test_presentation(win, ctx, w, h);
    test_resize(win, ctx, &w, &h);
    test_resize_twice(win, ctx, &w, &h);
    test_resize_cycles(win, ctx, &w, &h);
    test_frame_sequence(win, ctx, w, h);
    test_frames(ctx, w, h);
    read_scanout(win, gj_put(result, "scanout_at_end", gj_obj()));

    gj_put(result, "status", gj_str( failures ? "fail" : "pass"));
    if (first_failure[0])
        gj_put(result, "first_failure", gj_str( first_failure));

done:
    jlog("STEP clean up");
    if (ctx)
        glADestroyContext(ctx);
    if (win)
        CloseWindow(win);
    if (scr)
        UnlockPubScreen(NULL, scr);
    if (GetVar((CONST_STRPTR)"VirGL-Status", (STRPTR)var, sizeof(var), GVF_GLOBAL_ONLY) >= 0)
        gj_set_str(result, "virgl_status_at_end", var);
    save_result();
    if (CyberGfxBase)
        CloseLibrary(CyberGfxBase);
#ifdef GI_ABI_V1
    if (GalliumBase)
        CloseLibrary(GalliumBase);
#endif
    if (GLBase)
        CloseLibrary(GLBase);
    jlog("END %d", rc);
    if (journal)
        Close(journal);
    gj_free(result);
    FreeArgs(rd);
    return rc;
}

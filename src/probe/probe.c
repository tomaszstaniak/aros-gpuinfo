/*
 * GPUInfoProbe: GPUInfo's render test, a program of its own.
 *
 * It opens a small window on the default public screen, creates its own
 * OpenGL context and checks what the renderer produces: solid colours,
 * channel order, alpha blending, clipped edges, an odd-width readback
 * (row pitch), texture uploads in RGBA and BGRA order, a resize, and finally
 * whether the window shows what OpenGL read back (presentation).
 *
 * Every step is written to the journal before it runs, and the result file
 * is rewritten after each test, so a crash still leaves the last step and
 * the tests done so far. The results describe this program's context, not
 * the context of the program the report is about.
 *
 *   GPUInfoProbe RESULT=<file> JOURNAL=<file> [INJECT=swap|nocontext]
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

#include "../json.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>

const char version_tag[] = "$VER: GPUInfoProbe 0.1 (13.12.2026)";

struct Library *GLBase;
struct Library *CyberGfxBase;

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

/* What the window shows after the swap, read from its RastPort */
static void test_presentation(struct Window *win, GLAContext ctx, int w, int h)
{
    gj *t = test_begin("presentation", "presentation");
    struct rgba e = { 255, 0, 255, 255 }, a;
    unsigned char *buf;
    int ok;

    /* first the buffer itself */
    clear(1, 0, 1);
    read_pixel(w / 2, h / 2, &a);
    ok = near(a, e, 2);
    if (!ok)
    {
        set_expect(t, e, a, w / 2, h / 2);
        test_end(t, 0, "the GL buffer itself is wrong before presenting (%d,%d,%d)", a.r, a.g, a.b);
        return;
    }
    glASwapBuffers(ctx);
    glFinish();
    Delay(10);
    if (!CyberGfxBase || GetBitMapAttr(win->RPort->BitMap, BMA_DEPTH) < 15)
    {
        test_skip(t, "the screen is not a true-colour CyberGraphX screen");
        return;
    }
    if (win->WLayer && win->WLayer->ClipRect == NULL)
    {
        test_skip(t, "the window is fully covered");
        return;
    }
    if (!(buf = calloc(1, (size_t)w * h * 4)))
    {
        test_skip(t, "out of memory");
        return;
    }
    ReadPixelArray(buf, 0, 0, (UWORD)(w * 4), win->RPort, win->BorderLeft, win->BorderTop, (UWORD)w, (UWORD)h,
                   RECTFMT_RGBA);
    {
        /* window rows run top down */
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
                test_end(t, 0, "OpenGL read back the right colour but the window shows %d,%d,%d at %d,%d: "
                         "the picture is lost or changed on its way to the screen", s.r, s.g, s.b, pts[i][0], pts[i][1]);
                free(buf);
                return;
            }
        }
    }
    free(buf);
    test_end(t, 1, NULL);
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

static void test_resize(struct Window *win, GLAContext ctx, int *w, int *h)
{
    gj *t = test_begin("resize", "readback");
    int nw = *w + 31, nh = *h + 17;
    struct rgba a, e = { 255, 255, 0, 255 };
    SizeWindow(win, 31, 17);
    if (!wait_newsize(win, 3000))
    {
        test_skip(t, "the window could not be made larger");
        return;
    }
    nw = win->Width - win->BorderLeft - win->BorderRight;
    nh = win->Height - win->BorderTop - win->BorderBottom;
    {
        struct TagItem tags[] =
        {
            { GLA_Window, (IPTR)win },
            { GLA_Left, win->BorderLeft }, { GLA_Top, win->BorderTop },
            { GLA_Width, nw }, { GLA_Height, nh },
            { TAG_DONE, 0 }
        };
        glASetRast(ctx, tags);
    }
    glAMakeCurrent(ctx);
    glViewport(0, 0, nw, nh);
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
}

static void test_frames(GLAContext ctx, int w, int h)
{
    gj *t = test_begin("frame-time", "presentation");
    long t0, t1;
    int i;
    (void)w; (void)h;
    t0 = now_ms();
    for (i = 0; i < 20; i++)
    {
        clear((i & 1) ? 0.2f : 0.4f, 0.3f, 0.5f);
        glASwapBuffers(ctx);
    }
    glFinish();
    t1 = now_ms();
    gj_set_int(t, "ms_per_frame", (t1 - t0) / 20);
    test_end(t, 1, "%ld ms per frame (clear and swap, 20 frames)", (t1 - t0) / 20);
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
    static const char template_[] = "RESULT/K/A,JOURNAL/K/A,INJECT/K";
    IPTR args[3] = { 0, 0, 0 };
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
    if (args[2] && !strcmp((const char *)args[2], "swap"))
        inject_swap = 1;

    result = gj_obj();
    gj_put(result, "status", gj_str( "running"));
    gj_set_str(result, "tool", "GPUInfoProbe 0.1");
    gj_set_str(result, "scope", "this test's own OpenGL context in a small window on the default public "
               "screen; not the context of the program the report is about");
    if (inject_swap)
        gj_put(result, "injected", gj_str( "red and blue exchanged in every readback (test of GPUInfo itself)"));
    tests = gj_arr();
    gj_set(result, "tests", tests);
    jlog("START GPUInfoProbe 0.1");
    save_result();

    jlog("STEP open gl.library");
    if (args[2] && !strcmp((const char *)args[2], "nocontext"))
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
    test_frames(ctx, w, h);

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
    if (GLBase)
        CloseLibrary(GLBase);
    jlog("END %d", rc);
    if (journal)
        Close(journal);
    gj_free(result);
    FreeArgs(rd);
    return rc;
}

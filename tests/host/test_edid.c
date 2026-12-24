/* Host tests of src/edid.c. The EDIDs are made here byte by byte; none comes
   from a real display. */
#include "edid.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(c, what) do { checks++; if (!(c)) { failures++; printf("FAIL  %s (line %d)\n", what, __LINE__); } } while (0)

static void seal(unsigned char *b)
{
    unsigned s = 0, i;
    for (i = 0; i < 127; i++)
        s += b[i];
    b[127] = (unsigned char)(256 - (s & 255));
}

static void timing(unsigned char *p, unsigned clock10k, unsigned w, unsigned hb, unsigned h, unsigned vb, unsigned mmw, unsigned mmh)
{
    memset(p, 0, 18);
    p[0] = clock10k & 255; p[1] = clock10k >> 8;
    p[2] = w & 255; p[3] = hb & 255; p[4] = (w >> 8) << 4 | hb >> 8;
    p[5] = h & 255; p[6] = vb & 255; p[7] = (h >> 8) << 4 | vb >> 8;
    p[12] = mmw & 255; p[13] = mmh & 255; p[14] = (mmw >> 8) << 4 | mmh >> 8;
}

/* A 27 inch 2560x1440 monitor with HDMI 2.1, HDR and variable refresh */
static void monitor(unsigned char *d)
{
    static const unsigned char head[] = { 0, 255, 255, 255, 255, 255, 255, 0, 0x1e, 0x6d, 0x34, 0x12, 0x15, 0xcd, 0x5b, 0x07,
        12, 34, 1, 4, 0xb2, 60, 34, 120, 0x02 };
    static const unsigned char cta[] = {
        0x02, 3, 0, 0xf1,
        0x44, 0x90, 0x04, 0x61, 0x76,                                   /* 1080p60 native, 720p60, 2160p60, 2160p120 */
        0x23, 0x09, 0x7f, 0x07,                                         /* PCM 2 channels */
        0x67, 0x03, 0x0c, 0x00, 0x12, 0x00, 0x38, 0x3c,                 /* HDMI: 1.2.0.0, 30/36 bit, 300 MHz */
        0x6a, 0xd8, 0x5d, 0xc4, 0x01, 0x78, 0x80, 0x60, 0x02, 0x30, 0x90, /* HDMI Forum: 600 MHz, FRL 6, ALLM, 48-144 Hz */
        0xe6, 0x06, 0x05, 0x01, 0x80, 0x60, 0x20,                       /* SDR, PQ; 800 and 400 cd/m2 */
        0xe3, 0x05, 0xc0, 0x00,                                         /* BT.2020 */
        0x67, 0x1a, 0x00, 0x00, 0x01, 0x01, 0x30, 0x90,                 /* FreeSync 48-144 */
    };
    memset(d, 0, 256);
    memcpy(d, head, sizeof(head));
    d[35] = 0x21; d[36] = 0x08;                                         /* 640x480 60, 800x600 60, 1024x768 60 */
    memset(d + 38, 1, 16);
    d[38] = 0xd1; d[39] = 0xc0;                                         /* 1920x1080 60 */
    timing(d + 54, 24150, 2560, 160, 1440, 41, 597, 336);
    memcpy(d + 72, "\0\0\0\xfd\0\x30\x90\x1e\xde\x3c\0\n      ", 18);
    memcpy(d + 90, "\0\0\0\xfc\0TEST 27\n     ", 18);
    memcpy(d + 108, "\0\0\0\xff\0SN12345\n     ", 18);
    d[126] = 1;
    seal(d);
    memcpy(d + 128, cta, sizeof(cta));
    d[130] = sizeof(cta);
    timing(d + 128 + sizeof(cta), 59400, 3840, 560, 2160, 90, 597, 336);
    seal(d + 128);
}

static int has(const char *t, const char *what)
{
    int ok = t && strstr(t, what);
    if (!ok)
        printf("      not found: %s\n", what);
    return ok;
}

static void test_decode(void)
{
    unsigned char d[256];
    char err[100], *t;
    monitor(d);
    CHECK(edid_check(d, 256, err, sizeof(err)), "accepted");
    t = edid_text(d, 256, 0);
    CHECK(has(t, "TEST 27") && has(t, " GSM\n") && has(t, "0x1234") && has(t, "week 12 of 2024"), "who it is");
    CHECK(has(t, "present, not shown") && !strstr(t, "SN12345"), "the serial number stays out");
    CHECK(has(t, "2560 x 1440 at 59.95 Hz, pixel clock 241.50 MHz"), "preferred mode");
    CHECK(has(t, "60 x 34 cm (27.2 inches)") && has(t, "109 x 109 dpi, from 597 x 336 mm"), "size and resolution");
    CHECK(has(t, "digital, HDMI (a)") && has(t, "Bits per colour                    10\n"), "input");
    CHECK(has(t, "48 to 144 Hz\n") && has(t, "30 to 222 kHz") && has(t, "600 MHz"), "ranges");
    CHECK(has(t, "640x480 60, 800x600 60, 1024x768 60\n") && has(t, "1920x1080 60\n"), "old modes");
    CHECK(has(t, "1920x1080p60, 1280x720p60, 3840x2160p60, 3840x2160p120\n"), "video formats");
    CHECK(has(t, "RGB, YCbCr 4:4:4, YCbCr 4:2:2"), "colour formats");
    CHECK(has(t, "PCM 2 channels 32/44.1/48/88.2/96/176.4/192 kHz 16/20/24 bit"), "audio");
    CHECK(has(t, "CEC address                        1.2.0.0") && has(t, "30 bit, 36 bit, also in YCbCr 4:4:4") && has(t, "300 MHz"), "HDMI");
    CHECK(has(t, "4 lanes of 12 Gbit/s") && has(t, "Automatic low latency mode") && has(t, "Variable refresh (HDMI)            48 to 144 Hz"), "HDMI Forum");
    CHECK(has(t, "Variable refresh (FreeSync)        48 to 144 Hz"), "FreeSync");
    CHECK(has(t, "SDR, PQ (HDR10)") && has(t, "800 cd/m2") && has(t, "400 cd/m2") && has(t, "BT.2020 YCC, BT.2020 RGB"), "HDR and colour");
    CHECK(has(t, "3840 x 2160 at 60.00 Hz, pixel clock 594.00 MHz"), "mode in the extension");
    CHECK(has(t, "Checksum                           right"), "checksum");
    free(t);
    t = edid_text(d, 256, 1);
    CHECK(has(t, "SN12345, 123456789"), "the serial number when asked for");
    free(t);
    d[60]++;
    t = edid_text(d, 128, 0);
    CHECK(has(t, "wrong in block 0") && has(t, "2, but only 1 are here"), "a short and damaged EDID says so");
    free(t);
}

static void test_compare(void)
{
    unsigned char a[256], b[256];
    char *t;
    int n = -1;
    monitor(a);
    monitor(b);
    t = edid_compare(a, 256, "direct", b, 256, "grabber", 0, &n);
    CHECK(!n && has(t, "No differences"), "the same");
    free(t);
    /* through a converter: no HDR, no audio, only 1080p */
    memset(b + 128, 0, 128);
    b[128] = 2; b[129] = 3; b[130] = 4;
    seal(b + 128);
    timing(b + 54, 14850, 1920, 280, 1080, 45, 597, 336);
    seal(b);
    t = edid_compare(a, 256, "direct", b, 256, "grabber", 0, &n);
    CHECK(n > 8 && has(t, "HDR transfer functions\n  direct       SDR, PQ (HDR10)\n  grabber      not declared"), "what is missing");
    CHECK(has(t, "Preferred mode\n  direct       2560 x 1440 at 59.95 Hz, pixel clock 241.50 MHz\n  grabber      1920 x 1080 at 60.00 Hz"), "what changed");
    CHECK(!strstr(t, "TEST 27"), "what is equal is left out");
    free(t);
    t = edid_compare(b, 256, "grabber", a, 256, "direct", 0, &n);
    CHECK(has(t, "Audio formats\n  grabber      not declared\n  direct       PCM"), "the other way round");
    free(t);
}

/* No bytes, however wrong, may make it read outside; the sanitizers watch */
static void test_groups(void)
{
    unsigned char m[256];
    char *t, *first;
    monitor(m);
    t = edid_text(m, 256, 0);
    CHECK(t && (first = strstr(t, "\nColour\n")) && !strstr(first + 1, "\nColour\n"), "a group is written once");
    CHECK(t && strstr(t, "Colour spaces") && strstr(t, "Video formats"), "with the facts of the extension");
    free(t);
}

static void test_garbage(void)
{
    unsigned char *d;
    char err[100], *t;
    unsigned long i, k, seed = 12345;
    CHECK(!edid_check((const unsigned char *)"abc", 3, err, sizeof(err)), "too short");
    d = calloc(1, 256);
    CHECK(!edid_check(d, 256, err, sizeof(err)), "zeros are no EDID");
    free(d);
    for (i = 0; i < 20000; i++)
    {
        size_t len = 128 + (i % 3) * 128 + (i % 7 ? 0 : 60);
        d = malloc(len);
        for (k = 0; k < len; k++)
        {
            seed = seed * 1103515245 + 12345;
            d[k] = (unsigned char)(seed >> 16);
        }
        if (i & 1)
        {
            unsigned char m[256];
            monitor(m);
            memcpy(d, m, len < 256 ? len : 256);
            for (k = 0; k < 6; k++)
            {
                seed = seed * 1103515245 + 12345;
                d[(seed >> 16) % (len < 256 ? len : 256)] = (unsigned char)(seed >> 8);
            }
        }
        if (len > 128 && !(i & 1))
        {
            d[128] = 2;
            d[129] = 3;
        }
        t = edid_text(d, len, 1);
        if (!t)
            break;
        free(t);
        free(d);
    }
    CHECK(i == 20000, "random data");
}

int main(void)
{
    test_decode();
    test_compare();
    test_groups();
    test_garbage();
    printf("edid: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}

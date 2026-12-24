/*
 * GPUInfo: decoding of EDID 1.x, CTA-861 extensions and the vendor blocks
 * that matter for HDMI, HDR and variable refresh. See edid.h.
 *
 * Every length in the data is checked against the block it is in: an EDID
 * comes from outside, and converters write strange ones.
 */
#include "edid.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int edid_check(const unsigned char *d, size_t len, char *err, size_t errlen)
{
    static const unsigned char head[8] = { 0, 255, 255, 255, 255, 255, 255, 0 };
    if (len < EDID_BLOCK)
        snprintf(err, errlen, "%lu bytes are too few for an EDID (128 at least)", (unsigned long)len);
    else if (memcmp(d, head, 8))
        snprintf(err, errlen, "the data does not begin like an EDID");
    else
        return 1;
    return 0;
}

struct out
{
    edid_fact put;
    void *user;
    const char *group;
};

static void fact(struct out *o, const char *key, const char *label, const char *fmt, ...)
{
    char b[600];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof(b), fmt, ap);
    va_end(ap);
    o->put(o->user, key, o->group, label, b);
}

/* A list in one text: "a, b, c" */
static void add(char *b, size_t len, const char *fmt, ...)
{
    size_t n = strlen(b);
    va_list ap;
    if (n + 3 >= len)
        return;
    if (n)
    {
        strcpy(b + n, ", ");
        n += 2;
    }
    va_start(ap, fmt);
    vsnprintf(b + n, len - n, fmt, ap);
    va_end(ap);
}

static unsigned le16(const unsigned char *p)
{
    return p[0] | (unsigned)p[1] << 8;
}

/*** Timings ****************************************************************/

struct timing
{
    unsigned w, h, mmw, mmh;
    double mhz, hz;
    int interlaced;
};

static int detailed(const unsigned char *p, struct timing *t)
{
    unsigned clock = le16(p), ht, vt;
    memset(t, 0, sizeof(*t));
    if (!clock)
        return 0;
    t->mhz = clock / 100.0;
    t->w = p[2] | (p[4] & 0xf0u) << 4;
    t->h = p[5] | (p[7] & 0xf0u) << 4;
    ht = t->w + (p[3] | (p[4] & 0x0fu) << 8);
    vt = t->h + (p[6] | (p[7] & 0x0fu) << 8);
    t->mmw = p[12] | (p[14] & 0xf0u) << 4;
    t->mmh = p[13] | (p[14] & 0x0fu) << 8;
    t->interlaced = p[17] >> 7;
    if (ht && vt)
        t->hz = clock * 10000.0 / ht / vt;
    if (t->interlaced)
        t->h *= 2;          /* the block gives one field; hz is then fields per second */
    return t->w && t->h;
}

static void timing_text(const struct timing *t, char *b, size_t len)
{
    snprintf(b, len, "%u x %u%s at %.2f Hz, pixel clock %.2f MHz", t->w, t->h, t->interlaced ? " interlaced" : "", t->hz,
             t->mhz);
}

/* CTA-861 video formats by number; the ones a display can be expected to
   list. Others are shown as their number. */
static const struct { unsigned char vic; const char *what; } vics[] =
{
    { 1, "640x480p60" }, { 2, "720x480p60" }, { 3, "720x480p60 (16:9)" }, { 4, "1280x720p60" }, { 5, "1920x1080i60" },
    { 6, "1440x480i60" }, { 7, "1440x480i60 (16:9)" }, { 16, "1920x1080p60" }, { 17, "720x576p50" },
    { 18, "720x576p50 (16:9)" }, { 19, "1280x720p50" }, { 20, "1920x1080i50" }, { 21, "1440x576i50" },
    { 22, "1440x576i50 (16:9)" }, { 31, "1920x1080p50" }, { 32, "1920x1080p24" }, { 33, "1920x1080p25" },
    { 34, "1920x1080p30" }, { 60, "1280x720p24" }, { 61, "1280x720p25" }, { 62, "1280x720p30" }, { 63, "1920x1080p120" },
    { 64, "1920x1080p100" }, { 93, "3840x2160p24" }, { 94, "3840x2160p25" }, { 95, "3840x2160p30" },
    { 96, "3840x2160p50" }, { 97, "3840x2160p60" }, { 98, "4096x2160p24" }, { 99, "4096x2160p25" },
    { 100, "4096x2160p30" }, { 101, "4096x2160p50" }, { 102, "4096x2160p60" }, { 117, "3840x2160p100" },
    { 118, "3840x2160p120" },
};

static void add_vic(char *b, size_t len, unsigned svd)
{
    unsigned v = svd >= 129 && svd <= 192 ? svd & 127 : svd, i;     /* 129-192: 1-64, marked as native */
    for (i = 0; i < sizeof(vics) / sizeof(vics[0]); i++)
        if (vics[i].vic == v)
        {
            add(b, len, "%s", vics[i].what);
            return;
        }
    add(b, len, "format %u", v);
}

/*** CTA-861 ****************************************************************/

static const struct { unsigned char bit; const char *what; } hdmi_deep[] =
{
    { 0x10, "30 bit" }, { 0x20, "36 bit" }, { 0x40, "48 bit" }
};

static void vendor_block(struct out *o, const unsigned char *p, unsigned n)
{
    unsigned oui, i;
    char b[200] = "";
    if (n < 3)
        return;
    oui = p[0] | (unsigned)p[1] << 8 | (unsigned)p[2] << 16;
    if (oui == 0x000c03)
    {
        fact(o, "hdmi.present", "HDMI", "yes (HDMI Licensing block)");
        if (n >= 5)
            fact(o, "hdmi.address", "CEC address", "%u.%u.%u.%u", p[3] >> 4, p[3] & 15, p[4] >> 4, p[4] & 15);
        if (n >= 6)
        {
            for (i = 0; i < 3; i++)
                if (p[5] & hdmi_deep[i].bit)
                    add(b, sizeof(b), "%s", hdmi_deep[i].what);
            if (*b && (p[5] & 8))
                add(b, sizeof(b), "also in YCbCr 4:4:4");
            fact(o, "hdmi.deep_color", "Deep colour", "%s", *b ? b : "none declared");
        }
        if (n >= 7 && p[6])
            fact(o, "hdmi.tmds_mhz", "Highest TMDS clock", "%u MHz", p[6] * 5u);
    }
    else if (oui == 0xc45dd8)
    {
        static const char *const frl[] = { "none", "3 lanes of 3 Gbit/s", "3 lanes of 6 Gbit/s", "4 lanes of 6 Gbit/s",
                                           "4 lanes of 8 Gbit/s", "4 lanes of 10 Gbit/s", "4 lanes of 12 Gbit/s" };
        if (n >= 5 && p[4])
            fact(o, "hdmi.forum_tmds_mhz", "Highest TMDS rate (HDMI 2)", "%u MHz", p[4] * 5u);
        if (n >= 7)
        {
            i = p[6] >> 4;
            if (i)
                fact(o, "hdmi.frl", "Fixed rate link (HDMI 2.1)", "%s", i < 7 ? frl[i] : "unknown rate");
        }
        if (n >= 8 && (p[7] & 2))
            fact(o, "hdmi.allm", "Automatic low latency mode", "yes");
        if (n >= 10 && (p[8] & 0x3f))
        {
            unsigned lo = p[8] & 0x3f, hi = (p[8] & 0xc0u) << 2 | p[9];
            if (hi)
                fact(o, "vrr.hdmi", "Variable refresh (HDMI)", "%u to %u Hz", lo, hi);
            else
                fact(o, "vrr.hdmi", "Variable refresh (HDMI)", "from %u Hz", lo);
        }
    }
    else if (oui == 0x00001a)
    {
        if (n >= 7 && p[5] && p[6] > p[5])
            fact(o, "vrr.freesync", "Variable refresh (FreeSync)", "%u to %u Hz", p[5], p[6]);
        else
            fact(o, "vrr.freesync", "Variable refresh (FreeSync)", "AMD block without a range");
    }
}

static void audio_block(char *b, size_t len, const unsigned char *p, unsigned n)
{
    static const char *const codec[16] = { NULL, "PCM", "AC-3", "MPEG-1", "MP3", "MPEG-2", "AAC", "DTS", "ATRAC", "DSD",
                                           "E-AC-3", "DTS-HD", "TrueHD", "DST", "WMA Pro", NULL };
    static const char *const rate[7] = { "32", "44.1", "48", "88.2", "96", "176.4", "192" };
    unsigned i, k;
    for (; n >= 3; p += 3, n -= 3)
    {
        unsigned c = p[0] >> 3 & 15;
        char r[60] = "", s[40] = "";
        for (i = 0; i < 7; i++)
            if (p[1] >> i & 1)
                k = strlen(r), snprintf(r + k, sizeof(r) - k, "%s%s", k ? "/" : "", rate[i]);
        if (c == 1)
            for (i = 0; i < 3; i++)
                if (p[2] >> i & 1)
                    k = strlen(s), snprintf(s + k, sizeof(s) - k, "%s%u", k ? "/" : " ", 16 + 4 * i);
        add(b, len, "%s %u channels %s kHz%s%s", codec[c] ? codec[c] : "other", (p[0] & 7) + 1u, r, s, *s ? " bit" : "");
    }
}

static void extended_block(struct out *o, const unsigned char *p, unsigned n, char *vic420, size_t len)
{
    static const char *const cs[8] = { "xvYCC601", "xvYCC709", "sYCC601", "opYCC601", "opRGB", "BT.2020 cYCC", "BT.2020 YCC",
                                       "BT.2020 RGB" };
    static const char *const eotf[4] = { "SDR", "traditional HDR", "PQ (HDR10)", "HLG" };
    char b[300] = "";
    unsigned i;
    if (!n)
        return;
    switch (p[0])
    {
    case 1:             /* vendor-specific video: Dolby Vision, HDR10+ */
        if (n >= 4)
        {
            unsigned oui = p[1] | (unsigned)p[2] << 8 | (unsigned)p[3] << 16;
            if (oui == 0x00d046)
                fact(o, "hdr.dolby_vision", "Dolby Vision", "yes");
            else if (oui == 0x90848b)
                fact(o, "hdr.hdr10plus", "HDR10+", "yes");
        }
        break;
    case 5:
        for (i = 0; n >= 2 && i < 8; i++)
            if (p[1] >> i & 1)
                add(b, sizeof(b), "%s", cs[i]);
        if (n >= 3 && (p[2] & 0x80))
            add(b, sizeof(b), "DCI-P3");
        fact(o, "color.colorimetry", "Colour spaces", "%s", *b ? b : "none declared");
        break;
    case 6:
        for (i = 0; n >= 2 && i < 4; i++)
            if (p[1] >> i & 1)
                add(b, sizeof(b), "%s", eotf[i]);
        fact(o, "hdr.eotf", "HDR transfer functions", "%s", *b ? b : "none declared");
        if (n >= 4 && p[3])
            fact(o, "hdr.max", "Highest luminance", "%.0f cd/m2", 50 * pow(2, p[3] / 32.0));
        if (n >= 5 && p[4])
            fact(o, "hdr.frame", "Highest luminance, whole picture", "%.0f cd/m2", 50 * pow(2, p[4] / 32.0));
        if (n >= 6 && p[3] && p[5])
            fact(o, "hdr.min", "Lowest luminance", "%.4f cd/m2",
                 50 * pow(2, p[3] / 32.0) * (p[5] / 255.0) * (p[5] / 255.0) / 100);
        break;
    case 14:            /* only as YCbCr 4:2:0 */
        for (i = 1; i < n; i++)
            add_vic(vic420, len, p[i]);
        break;
    case 15:
        fact(o, "color.ycbcr420", "YCbCr 4:2:0", "%s", n > 1 ? "for some of the formats it also takes in full colour" :
             "for all its formats");
        break;
    }
}

static void cta(struct out *o, const unsigned char *b, int nth)
{
    unsigned end = b[2], i, off;
    char vic[600] = "", vic420[300] = "", audio[600] = "", t[160], key[32];
    struct timing dt;
    int k = 0;
    (void)nth;
    if (end > 127)
        end = 127;
    if (b[1] >= 2)
    {
        o->group = "Colour";
        t[0] = 0;
        add(t, sizeof(t), "RGB");
        if (b[3] & 0x20)
            add(t, sizeof(t), "YCbCr 4:4:4");
        if (b[3] & 0x10)
            add(t, sizeof(t), "YCbCr 4:2:2");
        fact(o, "color.formats", "Formats (HDMI)", "%s", t);
        o->group = "Audio";
        fact(o, "audio.basic", "Audio over the cable", "%s", b[3] & 0x40 ? "yes" : "not declared");
    }
    for (i = 4; b[1] >= 3 && i < end; i += 1 + (b[i] & 31))
    {
        unsigned n = b[i] & 31;
        const unsigned char *p = b + i + 1;
        if (i + 1 + n > end)
        {
            o->group = "Data";
            fact(o, "data.damaged", "Damaged", "a data block is longer than its table");
            break;
        }
        switch (b[i] >> 5)
        {
        case 1:
            audio_block(audio, sizeof(audio), p, n);
            break;
        case 2:
            while (n--)
                add_vic(vic, sizeof(vic), *p++);
            break;
        case 3:
            o->group = "HDMI and refresh";
            vendor_block(o, p, n);
            break;
        case 7:
            o->group = "Colour";
            extended_block(o, p, n, vic420, sizeof(vic420));
            break;
        }
    }
    o->group = "Audio";
    if (*audio)
        fact(o, "audio.formats", "Audio formats", "%s", audio);
    o->group = "Modes";
    if (*vic)
        fact(o, "modes.video", "Video formats", "%s", vic);
    if (*vic420)
        fact(o, "modes.video420", "Only as YCbCr 4:2:0", "%s", vic420);
    if (b[2] >= 4)
        for (off = b[2]; off + 18 <= 127; off += 18)
        {
            if (!detailed(b + off, &dt))
                break;
            timing_text(&dt, t, sizeof(t));
            snprintf(key, sizeof(key), "modes.extension.%d.%d", nth, ++k);
            fact(o, key, "Detailed (extension)", "%s", t);
        }
}

/*** The base block *********************************************************/

static void string_of(const unsigned char *p, char *b)
{
    int i, n;
    for (i = 0; i < 13 && p[i] != 10; i++)
        b[i] = p[i] >= 32 && p[i] < 127 ? (char)p[i] : '?';
    for (n = i; n > 0 && b[n - 1] == ' '; n--)
        ;
    b[n] = 0;
}

static void established(const unsigned char *d, char *b, size_t len)
{
    static const char *const names[17] = { "720x400 70", "720x400 88", "640x480 60", "640x480 67", "640x480 72", "640x480 75",
        "800x600 56", "800x600 60", "800x600 72", "800x600 75", "832x624 75", "1024x768 87i", "1024x768 60", "1024x768 70",
        "1024x768 75", "1280x1024 75", "1152x870 75" };
    unsigned bits = (unsigned)d[35] << 16 | (unsigned)d[36] << 8 | d[37];
    int i;
    for (i = 0; i < 17; i++)
        if (bits >> (23 - i) & 1)
            add(b, len, "%s", names[i]);
}

void edid_facts(const unsigned char *d, size_t len, int serial, edid_fact put, void *user)
{
    static const char *const input[8] = { "not said", "DVI", "HDMI (a)", "HDMI (b)", "MDDI", "DisplayPort", "unknown", "unknown" };
    static const char *const depth[8] = { "not said", "6", "8", "10", "12", "14", "16", "not said" };
    struct out out = { put, user, "Monitor" }, *o = &out;
    struct timing first;
    char b[400] = "", name[14] = "", more[14] = "", id[4], when[40];
    unsigned i, v, digital = d[20] >> 7, minor = d[19], blocks = d[126] + 1u, have = (unsigned)(len / EDID_BLOCK);
    int have_first = 0, unread = 0;

    v = (unsigned)d[8] << 8 | d[9];
    for (i = 0; i < 3; i++)
    {
        unsigned c = v >> (10 - 5 * i) & 31;
        id[i] = c >= 1 && c <= 26 ? (char)('A' + c - 1) : '?';
    }
    id[3] = 0;
    have_first = detailed(d + 54, &first);
    for (i = 54; i < 126; i += 18)
        if (!d[i] && !d[i + 1])
        {
            if (d[i + 3] == 0xfc)
                string_of(d + i + 5, name);
            else if (d[i + 3] == 0xff)
                string_of(d + i + 5, more);
        }
    fact(o, "monitor.name", "Model", "%s", *name ? name : "no name given");
    fact(o, "monitor.maker", "Maker (PNP ID)", "%s", id);
    fact(o, "monitor.product", "Product code", "0x%04x", le16(d + 10));
    v = d[12] | (unsigned)d[13] << 8 | (unsigned)d[14] << 16 | (unsigned)d[15] << 24;
    if (!v && !*more)
        fact(o, "monitor.serial", "Serial number", "none");
    else if (serial)
        fact(o, "monitor.serial", "Serial number", "%s%s%.0u", more, *more && v ? ", " : "", v);
    else
        fact(o, "monitor.serial", "Serial number", "present, not shown");
    if (d[16] == 255 && minor >= 4)
        snprintf(when, sizeof(when), "model year %u", 1990u + d[17]);
    else if (d[16] >= 1 && d[16] <= 54)
        snprintf(when, sizeof(when), "week %u of %u", d[16], 1990u + d[17]);
    else
        snprintf(when, sizeof(when), "%u", 1990u + d[17]);
    fact(o, "monitor.made", "Made", "%s", when);

    o->group = "Picture";
    if (have_first)
    {
        timing_text(&first, b, sizeof(b));
        fact(o, "modes.preferred", minor >= 4 && !(d[24] & 2) ? "First mode" : "Preferred mode", "%s", b);
    }
    if (d[21] && d[22])
        fact(o, "picture.size", "Size", "%u x %u cm (%.1f inches)", d[21], d[22], sqrt((double)d[21] * d[21] + (double)d[22] * d[22]) / 2.54);
    else
        fact(o, "picture.size", "Size", "not given (a projector or converter often leaves it out)");
    /* The size of a mode is in mm, but some displays put 16 x 9 or the like there */
    if (have_first && first.mmw > 100 && first.mmh > 50)
        fact(o, "picture.dpi", "Resolution", "%.0f x %.0f dpi, from %u x %u mm", first.w * 25.4 / first.mmw,
             first.h * 25.4 / first.mmh, first.mmw, first.mmh);
    else if (have_first && d[21] && d[22])
        fact(o, "picture.dpi", "Resolution", "about %.0f x %.0f dpi", first.w * 2.54 / d[21], first.h * 2.54 / d[22]);
    if (d[23] != 255)
        fact(o, "picture.gamma", "Gamma", "%.2f", (d[23] + 100) / 100.0);

    o->group = "Input";
    if (digital && minor >= 4)
    {
        fact(o, "input.type", "Input", "digital, %s", input[d[20] & 7]);
        i = d[20] >> 4 & 7;
        fact(o, "input.depth", "Bits per colour", "%s", depth[i]);
    }
    else
        fact(o, "input.type", "Input", "%s", digital ? "digital" : "analogue");

    o->group = "Modes";
    for (i = 54; i < 126; i += 18)
    {
        struct timing t;
        char key[32];
        if (detailed(d + i, &t))
        {
            if (i == 54)
                continue;
            timing_text(&t, b, sizeof(b));
            snprintf(key, sizeof(key), "modes.detailed.%u", (i - 54) / 18 + 1);
            fact(o, key, "Detailed", "%s", b);
        }
        else if (d[i + 3] == 0xfd)
        {
            const unsigned char *r = d + i;
            unsigned vlo = r[5], vhi = r[6], hlo = r[7], hhi = r[8];
            if (minor >= 4)
            {
                if (r[4] & 2)
                    vhi += 255;
                if ((r[4] & 3) == 3)
                    vlo += 255;
                if (r[4] & 8)
                    hhi += 255;
                if ((r[4] & 12) == 12)
                    hlo += 255;
            }
            fact(o, "range.vertical", "Refresh range", "%u to %u Hz", vlo, vhi);
            fact(o, "range.horizontal", "Line frequency", "%u to %u kHz", hlo, hhi);
            if (r[9] && r[9] != 255)
                fact(o, "range.clock", "Highest pixel clock", "%u MHz", r[9] * 10u);
        }
    }
    b[0] = 0;
    for (i = 38; i < 54; i += 2)
        if (d[i] > 1)
        {
            unsigned w = (d[i] + 31u) * 8, a = d[i + 1] >> 6, h;
            h = a == 0 ? (minor < 3 ? w : w * 10 / 16) : a == 1 ? w * 3 / 4 : a == 2 ? w * 4 / 5 : w * 9 / 16;
            add(b, sizeof(b), "%ux%u %u", w, h, (d[i + 1] & 63) + 60u);
        }
    if (*b)
        fact(o, "modes.standard", "Standard modes (Hz)", "%s", b);
    b[0] = 0;
    established(d, b, sizeof(b));
    if (*b)
        fact(o, "modes.established", "Established modes (Hz)", "%s", b);

    for (i = 1; i < blocks && i < have; i++)
    {
        const unsigned char *x = d + i * EDID_BLOCK;
        if (x[0] == 0x02)
            cta(o, x, (int)i);
        else if (x[0] != 0xf0)      /* a list of the other blocks */
            unread++;
    }

    o->group = "Data";
    fact(o, "data.version", "EDID version", "%u.%u", d[18], minor);
    fact(o, "data.blocks", "Blocks", have < blocks ? "%u, but only %u are here" : "%u", blocks, have);
    if (unread)
        fact(o, "data.unread", "Not decoded", "%d extension block%s of another kind", unread, unread == 1 ? "" : "s");
    b[0] = 0;
    for (i = 0; i < have && i < blocks; i++)
    {
        unsigned sum = 0, k;
        for (k = 0; k < EDID_BLOCK; k++)
            sum += d[i * EDID_BLOCK + k];
        if (sum & 255)
            add(b, sizeof(b), "%u", i);
    }
    if (*b)
        fact(o, "data.checksum", "Checksum", "wrong in block %s", b);
    else
        fact(o, "data.checksum", "Checksum", "right");
}

/*** Texts ******************************************************************/

struct text
{
    char *p;
    size_t n, cap;
    int failed;
};

static void put_text(struct text *t, const char *fmt, ...)
{
    va_list ap;
    int n;
    if (t->failed)
        return;
    if (t->cap - t->n < 1600)
    {
        char *p = realloc(t->p, t->cap + 8192);
        if (!p)
        {
            t->failed = 1;
            return;
        }
        t->p = p;
        t->cap += 8192;
    }
    va_start(ap, fmt);
    n = vsnprintf(t->p + t->n, t->cap - t->n, fmt, ap);
    va_end(ap);
    t->n += (size_t)n < t->cap - t->n ? (size_t)n : t->cap - t->n - 1;
}

static char *done(struct text *t)
{
    if (t->failed)
    {
        free(t->p);
        return NULL;
    }
    return t->p;
}

#define MAX_FACTS 96
struct list
{
    int n;
    struct { char key[32], label[40], value[600]; const char *group; int used; } f[MAX_FACTS];
};

static void list_fact(void *user, const char *key, const char *group, const char *label, const char *value)
{
    struct list *l = user;
    if (l->n == MAX_FACTS)
        return;
    snprintf(l->f[l->n].key, sizeof(l->f[0].key), "%s", key);
    snprintf(l->f[l->n].label, sizeof(l->f[0].label), "%s", label);
    snprintf(l->f[l->n].value, sizeof(l->f[0].value), "%s", value);
    l->f[l->n].group = group;
    l->f[l->n++].used = 0;
}

/* The extensions come back to groups the base block had: here each group is
   written once, in the order of its first fact */
char *edid_text(const unsigned char *d, size_t len, int serial)
{
    struct list *l = calloc(1, sizeof(*l));
    struct text t;
    int i, k;
    memset(&t, 0, sizeof(t));
    if (!l)
        return NULL;
    edid_facts(d, len, serial, list_fact, l);
    for (i = 0; i < l->n; i++)
    {
        if (l->f[i].used)
            continue;
        put_text(&t, "%s%s\n", i ? "\n" : "", l->f[i].group);
        for (k = i; k < l->n; k++)
            if (!l->f[k].used && !strcmp(l->f[k].group, l->f[i].group))
            {
                put_text(&t, "  %-34s %s\n", l->f[k].label, l->f[k].value);
                l->f[k].used = 1;
            }
    }
    free(l);
    return done(&t);
}

static void difference(struct text *t, const char *label, const char *an, const char *a, const char *bn, const char *b)
{
    put_text(t, "%s\n  %-12.40s %s\n  %-12.40s %s\n", label, an, a, bn, b);
}

char *edid_compare(const unsigned char *a, size_t alen, const char *an, const unsigned char *b, size_t blen, const char *bn,
                   int serial, int *differences)
{
    struct list *l = calloc(2, sizeof(*l));
    struct text t;
    int i, k, n = 0;
    memset(&t, 0, sizeof(t));
    if (!l)
        return NULL;
    edid_facts(a, alen, serial, list_fact, &l[0]);
    edid_facts(b, blen, serial, list_fact, &l[1]);
    for (i = 0; i < l[0].n; i++)
    {
        for (k = 0; k < l[1].n; k++)
            if (!l[1].f[k].used && !strcmp(l[0].f[i].key, l[1].f[k].key))
                break;
        if (k < l[1].n)
            l[1].f[k].used = 1;
        if (k < l[1].n && !strcmp(l[0].f[i].value, l[1].f[k].value))
            continue;
        difference(&t, l[0].f[i].label, an, l[0].f[i].value, bn, k < l[1].n ? l[1].f[k].value : "not declared");
        n++;
    }
    for (k = 0; k < l[1].n; k++)
        if (!l[1].f[k].used)
        {
            difference(&t, l[1].f[k].label, an, "not declared", bn, l[1].f[k].value);
            n++;
        }
    if (!n)
        put_text(&t, "No differences.\n");
    free(l);
    *differences = n;
    return done(&t);
}

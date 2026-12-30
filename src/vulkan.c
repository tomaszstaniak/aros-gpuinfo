/*
 * GPUInfo: Vulkan, what each piece of evidence shows and what it does not.
 *
 * A driver file on disk, a driver that accepted the card, a device in a
 * program's list, work the card has done and a picture in a window are
 * different things. Each is a stage with a status and a source of its own,
 * and no stage is concluded from another.
 */
#include "vulkan.h"
#include "gpuinfo.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*** SHA-256 (FIPS 180-4) *****************************************************/

static const unsigned int K[64] =
{
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(struct gi_sha256 *s)
{
    unsigned int w[64], v[8], a, b;
    int i;
    for (i = 0; i < 16; i++)
        w[i] = (unsigned int)s->block[i * 4] << 24 | (unsigned int)s->block[i * 4 + 1] << 16 |
               (unsigned int)s->block[i * 4 + 2] << 8 | s->block[i * 4 + 3];
    for (; i < 64; i++)
        w[i] = w[i - 16] + w[i - 7] + (ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3)) +
               (ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10));
    memcpy(v, s->h, sizeof(v));
    for (i = 0; i < 64; i++)
    {
        a = v[7] + (ROR(v[4], 6) ^ ROR(v[4], 11) ^ ROR(v[4], 25)) + ((v[4] & v[5]) ^ (~v[4] & v[6])) + K[i] + w[i];
        b = (ROR(v[0], 2) ^ ROR(v[0], 13) ^ ROR(v[0], 22)) + ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        memmove(v + 1, v, 7 * sizeof(v[0]));
        v[4] += a;
        v[0] = a + b;
    }
    for (i = 0; i < 8; i++)
        s->h[i] += v[i];
    s->used = 0;
}

void gi_sha256_init(struct gi_sha256 *s)
{
    static const unsigned int h[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                       0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memset(s, 0, sizeof(*s));
    memcpy(s->h, h, sizeof(h));
}

void gi_sha256_add(struct gi_sha256 *s, const void *data, size_t len)
{
    const unsigned char *p = data;
    s->total += len;
    while (len--)
    {
        s->block[s->used++] = *p++;
        if (s->used == 64)
            sha_block(s);
    }
}

void gi_sha256_hex(struct gi_sha256 *s, char out[65])
{
    unsigned long long bits = s->total * 8;
    int i;
    s->block[s->used++] = 0x80;
    if (s->used > 56)
    {
        memset(s->block + s->used, 0, 64 - s->used);
        s->used = 64;
        sha_block(s);
    }
    memset(s->block + s->used, 0, 56 - s->used);
    for (i = 0; i < 8; i++)
        s->block[56 + i] = (unsigned char)(bits >> (56 - 8 * i));
    sha_block(s);
    for (i = 0; i < 8; i++)
        snprintf(out + i * 8, 9, "%08x", s->h[i]);
}

const struct gi_fwfile gi_gm204_files[GI_GM204_FILES] =
{
    { "acr/bl.bin",            "5b6abc625aefb3cd2a8617d87f1a8308e98fcfc1dfffe0857d77a5185dd45965" },
    { "acr/ucode_load.bin",    "c8259b7db94acf8c01df1a282fd73d9bdfadce70ae9e27c9b17d5d1ddb901a64" },
    { "acr/ucode_unload.bin",  "5109fe637e33e8c6d76a5f4bf93ef4f73e7ea5ba942ee15a934773b8d073576f" },
    { "gr/fecs_bl.bin",        "58a14906a9ad69a141ea417481a9464928aa0e56cff98a35753d712a91029ac7" },
    { "gr/fecs_inst.bin",      "674bdbcf56f011820838ff334688fb8a027aef6ca18371ac382d205491954ef8" },
    { "gr/fecs_data.bin",      "b5794424052f550b701f583c5ac346989eb08359fc17d27169f58203122f44ce" },
    { "gr/fecs_sig.bin",       "1a0b352932e485f6feff6b78a2bda44a35e13163c260d1ac52f74ec427cd294b" },
    { "gr/gpccs_bl.bin",       "af1d42219e8184c10ab89fcd93607b36b2240c9c56e239ec797946890c8064c2" },
    { "gr/gpccs_inst.bin",     "2dc59a73d9e5551c69b9c1e6e305de3e6fc701f2d9b92a710be416a54da591b7" },
    { "gr/gpccs_data.bin",     "33f944b5f2d190ea86f9974fd248328608bb12e981c5844ea909c4cfecbea954" },
    { "gr/gpccs_sig.bin",      "4317101b143f147d431b5267039dd47b72523db21d35d699cc32810e5b156fae" },
    { "gr/sw_bundle_init.bin", "b5732f4e412384f411d3d7e5ec1fcbcc95b93b68957cecf6e351bb6a62675df0" },
    { "gr/sw_ctx.bin",         "bf11e39dfc6b516319bf8834ae74619b89f86993b629b32e372f2d37101fa3a1" },
    { "gr/sw_method_init.bin", "6372e2f6f547d7bd086beb066ce46ac379795f95c38eeeedd9e13c7b32515b24" },
    { "gr/sw_nonctx.bin",      "bd9bd74512a6e4e6c255575c059b85e09635f6a4e9033458d5515899fb63b277" }
};

/*** Known lines of a log or of a test's output *******************************/

static int starts(const char *s, const char *with)
{
    return !strncmp(s, with, strlen(with));
}

/* Once per text; a log repeats itself */
static void push_once(gj *out, const char *key, const char *value)
{
    gj *a = gj_get(out, key), *x;
    if (!a)
        a = gj_set_arr(out, key);
    for (x = a->first; x; x = x->next)
        if (x->s && !strcmp(x->s, value))
            return;
    if (a->count < 40)
        gj_push(a, gj_str(value));
}

/* VulkanProbe: one object per run, the last one counts */
static int probe_line(struct gi_vktext *t, const char *s)
{
    unsigned a, b, c, n, m;
    int r;
    if (starts(s, "instance: Vulkan ") && sscanf(s, "instance: Vulkan %u.%u.%u (%d)", &a, &b, &c, &r) == 4)
    {
        long long runs = 0;
        gj_get_i(gj_get(t->out, "probe"), "runs", &runs);
        t->probe = gj_put(t->out, "probe", gj_obj());
        t->device = NULL;
        gj_set_int(t->probe, "runs", runs + 1);
        gj_set(t->probe, "loader_version", gj_strf("%u.%u.%u", a, b, c));
        gj_set_bool(t->probe, "complete", 0);
        gj_set_arr(t->probe, "devices");
        return 1;
    }
    if (!t->probe)
        return 0;
    /* only these two end the test before any device; vkCreateDevice belongs to one */
    if (starts(s, "FAIL: vkCreateInstance") || starts(s, "FAIL: vkEnumeratePhysicalDevices"))
    {
        gj_put(t->probe, "instance_error", gj_str(s + 6));
        gj_put(t->probe, "complete", gj_bool(1));
        return 1;
    }
    if (sscanf(s, "%u physical device(s)%n", &n, &r) == 1 && strstr(s, "physical device(s)"))
    {
        gj_put(t->probe, "device_count", gj_int(n));
        return 1;
    }
    if (starts(s, "device ") && strstr(s, ", vendor 0x"))
    {
        const char *q = strchr(s, '\''), *e = strstr(s, "', "), *v = strstr(s, ", vendor 0x"), *k;
        while (e && (k = strstr(e + 1, "', ")) && k < v)
            e = k;                                  /* a quote inside the name */
        t->device = NULL;
        if (!q || !e || e <= q || v < e + 3)        /* damaged: counted, never guessed at */
        {
            gj_put(t->probe, "damaged_lines", gj_bool(1));
            return 1;
        }
        t->device = gj_push(gj_get(t->probe, "devices"), gj_obj());
        gj_set(t->device, "name", gj_strn(q + 1, (size_t)(e - q - 1)));
        gj_set(t->device, "type", gj_strn(e + 3, (size_t)(v - e - 3)));
        if (sscanf(v, ", vendor 0x%x device 0x%x, Vulkan %u.%u.%u", &n, &m, &a, &b, &c) == 5)
        {
            gj_set(t->device, "vendor_id", gj_strf("0x%04x", n));
            gj_set(t->device, "device_id", gj_strf("0x%04x", m));
            gj_set(t->device, "api_version", gj_strf("%u.%u.%u", a, b, c));
        }
        gj_set_str(t->device, "result", "incomplete");
        return 1;
    }
    if (starts(s, "result: "))
    {
        if (sscanf(s, "result: %u of %u device(s) passed", &n, &m) == 2)
        {
            gj_put(t->probe, "result_passed", gj_int(n));
            gj_put(t->probe, "result_count", gj_int(m));
        }
        gj_put(t->probe, "complete", gj_bool(1));
        t->device = NULL;
        return 1;
    }
    if (!t->device)
        return 0;
    if (!strcmp(s, "PASS") || !strcmp(s, "FAIL") || starts(s, "FAIL: "))
    {
        gj_put(t->device, "result", gj_str(*s == 'P' ? "pass" : "fail"));
        if (s[4] == ':')
            gj_put(t->device, "detail", gj_str(s + 6));
        t->device = NULL;
        return 1;
    }
    /* why the test failed, or what it checked; the last line says it */
    if (starts(s, "fill check: ") || (starts(s, "vk") && strstr(s, " failed")) || starts(s, "missing entry point") ||
        starts(s, "no host-visible") || starts(s, "buffer memory") || starts(s, "command buffer failed") ||
        starts(s, "recording failed"))
    {
        if (starts(s, "fill check: ") && strstr(s, "words correct"))
            gj_put(t->device, "checked", gj_bool(1));
        gj_put(t->device, "detail", gj_str(s));
        return 1;
    }
    return 0;
}

/* vkwsi: frames presented into a window and read back out of it */
static int wsi_line(struct gi_vktext *t, const char *s)
{
    gj *w = gj_get(t->out, "window_test");
    const char *q, *e;
    unsigned n;
    if (starts(s, "instance version ") || !w)
    {
        w = gj_put(t->out, "window_test", gj_obj());
        gj_set_str(w, "result", "incomplete");
    }
    if ((q = strstr(s, "using '")) && (e = strrchr(q + 7, '\'')))
        gj_put(w, "device", gj_strn(q + 7, (size_t)(e - q - 7)));
    else if (starts(s, "presenting by "))
        gj_put(w, "presented_by", gj_str(s + 14));
    else if (sscanf(s, "colour frames done, %u failure(s) so far", &n) == 1)
        gj_put(w, "colour_frame_failures", gj_int(n));
    else if (sscanf(s, "render pass frames done, %u failure(s) so far", &n) == 1)
        gj_put(w, "render_pass_failures", gj_int(n));
    else if (starts(s, "FAIL: ") && !gj_get(w, "first_failure"))
        gj_put(w, "first_failure", gj_str(s + 6));
    else if (starts(s, "done: "))
    {
        int pass = starts(s + 6, "PASS (0 failure(s))");
        long long f1 = 0, f2 = 0;
        int both = gj_get_i(w, "colour_frame_failures", &f1) & gj_get_i(w, "render_pass_failures", &f2);
        /* a verdict alone proves nothing: the lines it rests on must be there */
        if (pass && (gj_get(w, "first_failure") || f1 || f2))
            gj_put(w, "result", gj_str("contradictory"));
        else if (pass && !(gj_get(w, "device") && gj_get(w, "presented_by") && both))
        {
            gj_put(w, "result", gj_str("incomplete"));
            gj_put(w, "missing", gj_str("the verdict is there, but not all of: the device, the way of presenting, both rounds of checked frames"));
        }
        else
            gj_put(w, "result", gj_str(pass ? "pass" : starts(s + 6, "FAIL") ? "fail" : "incomplete"));
    }
    return 1;
}

static int contains_word(const char *s, const char *w)
{
    size_t n = strlen(w);
    for (; *s; s++)
    {
        size_t i = 0;
        while (i < n && s[i] && tolower((unsigned char)s[i]) == w[i])
            i++;
        if (i == n)
            return 1;
    }
    return 0;
}

static int software_name(const char *s)
{
    return contains_word(s, "llvmpipe") || contains_word(s, "softpipe") || contains_word(s, "lavapipe") ||
           contains_word(s, "swiftshader");
}

/* The PCI vendor an ANGLE name states; 0 when it states none */
static unsigned angle_vendor(const char *text)
{
    static const struct { const char *name; unsigned id; } v[] =
        { { "ANGLE (NVIDIA", 0x10de }, { "ANGLE (AMD", 0x1002 }, { "ANGLE (Intel", 0x8086 } };
    size_t i;
    for (i = 0; i < sizeof(v) / sizeof(v[0]); i++)
        if (starts(text, v[i].name) && strchr(" ,", text[strlen(v[i].name)]))
            return v[i].id;
    if (contains_word(text, "(nvk "))
        return 0x10de;
    if (contains_word(text, "(radv "))
        return 0x1002;
    return 0;
}

/* "ANGLE (NVIDIA, Vulkan 1.3.354 (NVIDIA GeForce GTX 980 (NVK GM204) (0x000013C0)), NVK-26.0.128.7)":
   the device a program's OpenGL runs on when ANGLE draws through Vulkan */
static int angle_line(struct gi_vktext *t, const char *s)
{
    const char *a = strstr(s, "ANGLE ("), *v, *e, *p, *id = NULL;
    int depth = 0;
    char text[300];
    gj *list, *r, *x;
    unsigned dev = 0, ven;
    if (!a)
        return 0;
    for (e = a + 6; *e; e++)
    {
        if (*e == '(')
            depth++;
        else if (*e == ')' && --depth == 0)
            break;
    }
    if (!*e || (size_t)(e - a) + 2 > sizeof(text))
        return 0;
    snprintf(text, sizeof(text), "%.*s", (int)(e - a + 1), a);
    if (!(list = gj_get(t->out, "renderers")))
        list = gj_set_arr(t->out, "renderers");
    for (x = list->first; x; x = x->next)
        if (!strcmp(gj_get_s(x, "text"), text))
            return 1;
    if (list->count >= 8)
    {
        gj_put(t->out, "more_renderers", gj_bool(1));
        return 1;
    }
    r = gj_push(list, gj_obj());
    gj_set_str(r, "text", text);
    gj_set_bool(r, "software", software_name(text));
    if ((ven = angle_vendor(text)))
        gj_set(r, "vendor_id", gj_strf("0x%04x", ven));
    if ((v = strstr(text, ", Vulkan ")))
    {
        gj_set_str(r, "api", "Vulkan");
        for (p = strstr(v, "(0x"); p; p = strstr(p + 1, "(0x"))
            id = p;
        v = strchr(v, '(');
        if (id && v && id > v + 1 && sscanf(id, "(0x%x)", &dev) == 1)
        {
            gj_set(r, "device", gj_strn(v + 1, (size_t)(id - v - 1 - (id[-1] == ' '))));
            if (dev)
                gj_set(r, "device_id", gj_strf("0x%04x", dev));
        }
    }
    else
        gj_set_str(r, "api", contains_word(text, "swiftshader") ? "software" : "not Vulkan");
    return 1;
}

/* nvgfx.hidd, nvk.nvdd and the Linux code in them */
static int driver_line(struct gi_vktext *t, const char *s)
{
    const char *p, *e;
    if (starts(s, "[NVK] "))
    {
        if (strstr(s, "NVK drives the card"))
            gj_put(t->out, "nvk", gj_str("accepted"));
        else if (strstr(s, "NVK cannot drive the card"))
            gj_put(t->out, "nvk", gj_str("rejected"));
        else if (strstr(s, "failed"))
            gj_put(t->out, "nvk_error", gj_str(s + 6));
        else
            return 0;
        return 1;
    }
    if ((p = strstr(s, "Vulkan: no nvk.nvdd")))
    {
        /* OpenLibrary() failed: absent, damaged, or a library it needs */
        gj_put(t->out, "nvk", gj_str("could not be opened"));
        return 1;
    }
    if (strstr(s, "Vulkan: nvk.nvdd has no class"))
    {
        gj_put(t->out, "nvk", gj_str("wrong interface"));
        return 1;
    }
    if (strstr(s, "[Nouveau] this card cannot be driven"))
    {
        gj_put(t->out, "card_refused", gj_bool(1));
        return 1;
    }
    if ((p = strstr(s, "firmware: cannot open ")))
    {
        push_once(t->out, "firmware_not_opened", p + 22);
        return 1;
    }
    if ((p = strstr(s, ": firmware unavailable")))
    {
        char unit[24];
        for (e = p; e > s && (isalnum((unsigned char)e[-1]) || e[-1] == '_'); e--)
            ;
        snprintf(unit, sizeof(unit), "%.*s", (int)(p - e), e);
        push_once(t->out, "firmware_unavailable", unit);
        return 1;
    }
    /* "NVIDIA GM204 (124000a1)": the chip register, read by the driver */
    if ((p = strstr(s, ": NVIDIA ")) && (e = strstr(p, " (")) && strlen(e) == 11 && e[10] == ')' &&
        strspn(e + 2, "0123456789abcdef") == 8 && e - p > 9 && e - p < 25)
    {
        gj_put(t->out, "chip", gj_strn(p + 9, (size_t)(e - p - 9)));
        gj_put(t->out, "chip_register", gj_strf("0x%.8s", e + 2));
        return 1;
    }
    return 0;
}

static void take_line(struct gi_vktext *t)
{
    char *s = t->line, *e;
    int k;
    t->line[t->used] = 0;
    e = s + t->used;
    while (e > s && isspace((unsigned char)e[-1]))
        *--e = 0;
    while (isspace((unsigned char)*s))
        s++;
    t->used = 0;
    if (!*s)
        return;
    t->lines++;
    if (starts(s, "[vkwsi] "))
        k = wsi_line(t, s + 8);
    else
    {
        int tagged = starts(s, "[VulkanProbe] ");
        if (tagged)
            s += 14;
        while (isspace((unsigned char)*s))
            s++;
        k = probe_line(t, s) || (!tagged && (driver_line(t, s) || angle_line(t, s)));
    }
    t->known += k != 0;
}

void gi_vktext_begin(struct gi_vktext *t, gj *out)
{
    memset(t, 0, sizeof(*t));
    t->out = out;
}

void gi_vktext_add(struct gi_vktext *t, const char *text, size_t len)
{
    size_t i;
    for (i = 0; i < len; i++)
    {
        if (text[i] == '\n' || text[i] == '\r')
            take_line(t);
        else if (t->used < sizeof(t->line) - 1)     /* the rest of an overlong line is dropped */
            t->line[t->used++] = (text[i] >= 32 || text[i] < 0) ? text[i] : ' ';
    }
}

void gi_vktext_end(struct gi_vktext *t)
{
    if (t->used)
        take_line(t);
    gj_put(t->out, "lines_read", gj_int((long long)t->lines));
    gj_put(t->out, "lines_known", gj_int((long long)t->known));
}

/*** Conclusions **************************************************************/

static const char *nz(const char *s, const char *fallback)
{
    return (s && *s) ? s : fallback;
}

static int is(const gj *o, const char *key, const char *value)
{
    const char *s = gj_get_s(o, key);
    return s && !strcmp(s, value);
}

static unsigned hex(const gj *o, const char *key)
{
    const char *s = gj_get_s(o, key);
    return s ? (unsigned)strtoul(s, NULL, 16) : 0;
}

/* "GM204" from "NVIDIA GM204 (Maxwell) Gfx Adaptor" or "GM204 [GeForce GTX 980]" */
static int chip_in(const char *s, char *out, size_t len)
{
    size_t n = 0;
    if (!s)
        return 0;
    if (starts(s, "NVIDIA "))
        s += 7;
    while (isupper((unsigned char)s[n]) || isdigit((unsigned char)s[n]))
        n++;
    if (n < 3 || n >= len || !isupper((unsigned char)s[0]) || !strpbrk(s, "0123456789") ||
        (size_t)(strpbrk(s, "0123456789") - s) >= n || (s[n] && s[n] != ' '))
        return 0;
    snprintf(out, len, "%.*s", (int)n, s);
    return 1;
}

/* The names of one chip differ in a suffix for the market: GM204M, GM204GL */
static int same_chip(const char *a, const char *b)
{
    static const char *const suffix[] = { "GLM", "GL", "M" };
    size_t n[2], i;
    int k;
    for (k = 0; k < 2; k++)
    {
        const char *s = k ? b : a;
        n[k] = strlen(s);
        for (i = 0; i < 3; i++)
            if (n[k] > strlen(suffix[i]) + 2 && !strcmp(s + n[k] - strlen(suffix[i]), suffix[i]))
            {
                n[k] -= strlen(suffix[i]);
                break;
            }
    }
    return n[0] == n[1] && !strncmp(a, b, n[0]);
}

/* The device IDs of a GM204 the NVIDIA driver of AROS has names for, for a
   system without DEVS:pci.ids */
static int gm204_id(unsigned device)
{
    static const unsigned short id[] = { 0x13c0, 0x13c2, 0x13d7, 0x13d8, 0x13d9, 0x1617, 0x1618, 0x1619 };
    size_t i;
    for (i = 0; i < sizeof(id) / sizeof(id[0]); i++)
        if (id[i] == device)
            return 1;
    return 0;
}

/* The driver object that names this PCI device; NULL when none does */
static const gj *driver_at(const gj *r, const char *addr)
{
    const gj *l = gj_get(r, "drivers"), *d, *p;
    for (d = l ? l->first : NULL; d; d = d->next)
        for (p = gj_get(d, "pci") ? gj_get(d, "pci")->first : NULL; p; p = p->next)
            if (addr && p->s && !strcmp(p->s, addr))
                return d;
    return NULL;
}

static void chip_from(gj *list, const char *chip, const char *source)
{
    gj *e;
    if (!chip || !*chip)
        return;
    e = gj_push(list, gj_obj());
    gj_set_str(e, "chip", chip);
    gj_set_str(e, "source", source);
}

/* NVIDIA cards: which chip, and who says so. The driver reads it from the
   card; the others look the PCI IDs up in a table. */
static void cards(gj *r, gj *vk, gj *w)
{
    const gj *l = gj_path(r, "pci.display_controllers"), *d, *x, *log = gj_get(vk, "driver_log");
    gj *out = gj_put(vk, "cards", gj_arr());
    int nvidia = 0;
    for (d = l ? l->first : NULL; d; d = d->next)
        nvidia += hex(d, "vendor_id") == 0x10de;
    for (d = l ? l->first : NULL; d; d = d->next)
    {
        const char *addr = gj_get_s(d, "address"), *first;
        const gj *drv = driver_at(r, addr);
        char chip[24];
        gj *c, *ids;
        if (hex(d, "vendor_id") != 0x10de)
            continue;
        c = gj_push(out, gj_obj());
        gj_set_str(c, "pci", nz(addr, "?"));
        gj_set(c, "ids", gj_strf("%04x:%04x", hex(d, "vendor_id"), hex(d, "product_id")));
        gj_set_str(c, "ids_source", "PCI config");
        ids = gj_set_arr(c, "chip_sources");
        if (drv && chip_in(gj_get_s(drv, "hardware_name"), chip, sizeof(chip)))
            chip_from(ids, chip, "driver (chip register)");
        /* the log names no card when there are two */
        if (nvidia == 1 && gj_is_true(gj_get(log, "this_start")))
            chip_from(ids, gj_get_s(log, "chip"), "driver log (chip register)");
        if (chip_in(gj_get_s(d, "product_name"), chip, sizeof(chip)))
            chip_from(ids, chip, "pci.ids (PCI IDs)");
        chip_from(ids, gj_sval(gj_path(d, "reference.fields.chip")), "reference data (PCI IDs)");
        if (gm204_id(hex(d, "product_id")))
            chip_from(ids, "GM204", "device list of the NVIDIA driver (PCI IDs)");
        first = gj_get_s(ids->first, "chip");
        gj_set(c, "chip", first ? gj_str(first) : gj_null());
        gj_set(c, "driver", drv ? gj_str(nz(gj_get_s(drv, "name"), "?")) : gj_null());
        for (x = ids->first; x; x = x->next)
            if (!same_chip(gj_get_s(x, "chip"), first))
            {
                gj_set_bool(c, "sources_differ", 1);
                gi_warning(w, "CHIP_SOURCES_DIFFER", "warning", addr, NULL,
                           "The chip of %s is %s according to %s and %s according to %s. The driver's reading is the "
                           "stronger one.", nz(addr, "?"), first, gj_get_s(ids->first, "source"), gj_get_s(x, "chip"),
                           gj_get_s(x, "source"));
                break;
            }
    }
}

/* Whether the firmware of a GM204 is needed: the same cards and chips as
   above. Returns the card, or NULL. */
static const gj *firmware_card(gj *vk)
{
    const gj *l = gj_get(vk, "cards"), *c, *unsure = NULL;
    gj *fw = gj_get(vk, "firmware");
    for (c = l ? l->first : NULL; c; c = c->next)
    {
        const char *chip = gj_get_s(c, "chip");
        if (!chip || gj_is_true(gj_get(c, "sources_differ")))
            unsure = c;
        else if (same_chip(chip, "GM204"))
            break;
    }
    if (fw)
        gj_put(fw, "needed", c ? gj_strf("yes: %s is a GM204", nz(gj_get_s(c, "pci"), "?")) :
               unsure ? gj_strf("unknown: the chip of %s is not certain", nz(gj_get_s(unsure, "pci"), "?")) :
               gj_str(l && l->count ? "no: the NVIDIA card has another chip, whose firmware is not checked" :
                      "no: no NVIDIA card"));
    return c;
}

/* The device behind the default public screen */
static void screen_gpu(const gj *r, gj *vk)
{
    const gj *l = gj_get(r, "screens"), *s, *d = NULL, *x, *def = NULL, *pci;
    gj *o = gj_put(vk, "screen_gpu", gj_obj());
    const char *id;
    for (s = l ? l->first : NULL; s; s = s->next)
        if (gj_is_true(gj_get(s, "default")))
            def = s;
    if (!def && l)
        def = l->first;
    id = gj_get_s(def, "driver");
    for (x = gj_get(r, "drivers") ? gj_get(r, "drivers")->first : NULL; id && x; x = x->next)
        if (is(x, "id", id))
            d = x;
    pci = d ? gj_get(d, "pci") : NULL;
    gj_set_str(o, "screen", nz(gj_get_s(def, "public_name"), "?"));
    if (!d)
    {
        gj_set_str(o, "status", "unknown");
        gj_set_str(o, "reason", def ? "the driver of the screen could not be identified" : "no public screen in the report");
        return;
    }
    gj_set_str(o, "driver", nz(gj_get_s(d, "name"), "?"));
    if (!pci || pci->count != 1)
    {
        gj_set_str(o, "status", "unknown");
        gj_set_str(o, "reason", pci && pci->count ? "the driver names several PCI devices" : "the driver names no PCI device");
        return;
    }
    gj_set_str(o, "status", "ok");
    gj_set_str(o, "pci", pci->first->s);
    gj_set_str(o, "source", "graphics.library and the driver's PCI relation");
}

/* PCI IDs against this computer's cards: how many match, and the first one.
   A device ID means nothing without its vendor. */
static int cards_with(const gj *r, unsigned vendor, unsigned device, const char **addr)
{
    const gj *l = gj_path(r, "pci.display_controllers"), *d;
    int n = 0;
    for (d = l ? l->first : NULL; d; d = d->next)
        if (vendor && device && hex(d, "product_id") == device && hex(d, "vendor_id") == vendor)
        {
            if (!n++)
                *addr = gj_get_s(d, "address");
        }
    return n;
}

static void application_gpu(const gj *r, gj *vk, gj *w)
{
    const gj *im = gj_get(vk, "imported"), *l = gj_get(im, "renderers"), *x, *a = l ? l->first : NULL;
    const gj *scr = gj_get(vk, "screen_gpu");
    gj *o = gj_put(vk, "application_gpu", gj_obj());
    const char *addr = NULL, *text;
    unsigned dev, ven;
    int n, differ = gj_is_true(gj_get(im, "more_renderers"));
    if (!a)
    {
        gj_set_str(o, "status", "unknown");
        gj_set_str(o, "reason", im ? "the text given names no program's renderer" :
                   "no program's output given (VULKANLOG=<file>)");
        return;
    }
    dev = hex(a, "device_id");
    ven = hex(a, "vendor_id");
    for (x = a->next; x; x = x->next)
        differ |= hex(x, "device_id") != dev || hex(x, "vendor_id") != ven ||
                  strcmp(nz(gj_get_s(x, "device"), gj_get_s(x, "text")), nz(gj_get_s(a, "device"), gj_get_s(a, "text")));
    if (differ)
    {
        gj_set_str(o, "status", "ambiguous");
        gj_set(o, "reason", gj_strf("%s%lu different renderers are named in %s; which one drew is not known",
                                    gj_is_true(gj_get(im, "more_renderers")) ? "more than " : "", (unsigned long)l->count,
                                    nz(gj_get_s(im, "file"), "the text given")));
        return;
    }
    text = gj_get_s(a, "text");
    gj_set_str(o, "status", "reported");
    gj_set(o, "device", gj_get_s(a, "device") ? gj_str(gj_get_s(a, "device")) : gj_str(text));
    gj_set_str(o, "api", nz(gj_get_s(a, "api"), "?"));
    gj_set(o, "source", gj_strf("the program's renderer name in %s", nz(gj_get_s(im, "file"), "the text given")));
    if (gj_is_true(gj_get(a, "software")))
    {
        gj_set_str(o, "compared_with_screen", "software: no GPU");
        gi_warning(w, "VULKAN_APP_SOFTWARE", "info", NULL, NULL,
                   "The program named a software renderer (%s). The reason is not in that name: the files, the driver's "
                   "answer and the program's own settings are to be checked one by one.", text);
        return;
    }
    n = cards_with(r, ven, dev, &addr);
    if (!dev || !ven)
        gj_set_str(o, "compared_with_screen", "unknown: the name does not give both PCI IDs");
    else if (!n)
    {
        gj_set_str(o, "compared_with_screen", "not a card of this computer");
        gi_warning(w, "VULKAN_EVIDENCE_OTHER_CARD", "warning", NULL, NULL,
                   "The program ran on a device with PCI IDs %04x:%04x, which this computer does not have. The text comes "
                   "from another computer, or the card has been changed.", ven, dev);
    }
    else if (n > 1)
        gj_set_str(o, "compared_with_screen", "unknown: several cards of this model");
    else
    {
        gj_set_str(o, "pci", nz(addr, "?"));
        if (!is(scr, "status", "ok"))
            gj_set_str(o, "compared_with_screen", "unknown: the screen's card is not known");
        else if (addr && is(scr, "pci", addr))
            gj_set_str(o, "compared_with_screen", "same model as the screen's card, if the text is from this computer");
        else
        {
            gj_set_str(o, "compared_with_screen", "another card, if the text is from this computer");
            gi_warning(w, "VULKAN_APP_OTHER_GPU", "info", NULL, NULL,
                       "The program named the model of %s while the default screen is on %s. If the text is from this "
                       "computer, its pictures have to be copied between the cards.", nz(addr, "?"), nz(gj_get_s(scr, "pci"), "?"));
        }
    }
}

static gj *stage(gj *stages, const char *key, const char *label, const char *status, const char *source)
{
    gj *s = gj_push(stages, gj_obj());
    gj_set_str(s, "stage", key);
    gj_set_str(s, "label", label);
    gj_set_str(s, "status", status);
    gj_set(s, "source", source ? gj_str(source) : gj_null());
    return s;
}

static const gj *file_of(const gj *vk, const char *name)
{
    const gj *l = gj_get(vk, "driver_files"), *f;
    for (f = l ? l->first : NULL; f; f = f->next)
        if (is(f, "name", name))
            return f;
    return NULL;
}

static void stages(gj *r, gj *vk, gj *w)
{
    const gj *log = gj_get(vk, "driver_log"), *im = gj_get(vk, "imported"), *p = gj_get(im, "probe"), *x;
    const gj *nvk = file_of(vk, "nvk.nvdd"), *l;
    gj *out = gj_put(vk, "stages", gj_arr()), *s;
    char src[200], what[300];
    const char *a;
    int fresh = gj_is_true(gj_get(log, "this_start")), old = is(log, "written", "in an earlier start");

    /* 1. files */
    s = stage(out, "driver_file", "NVIDIA Vulkan driver file", nz(gj_get_s(nvk, "status"), "unknown"), "file system");
    gj_set_str(s, "shows", "whether DEVS:Drivers/nvk.nvdd exists; not that it works with a card");
    if (gj_is_true(gj_get(nvk, "in_memory")))
        gj_set_str(s, "detail", "nvk.nvdd is in memory");

    /* 2. the driver's own answer for the card. A log that outlives a start
       is "logged": it may be of another start, or writing it failed. */
    a = old ? NULL : gj_get_s(log, "nvk");
    snprintf(what, sizeof(what), "%s%s", a && !fresh ? "logged: " : "", nz(a, "unknown"));
    s = stage(out, "driver_answer", "NVK's answer for the card", what, a ? nz(gj_get_s(log, "path"), "driver log") : NULL);
    if (!a)
        gj_set_str(s, "reason", old || !gj_get_s(log, "path") ? nz(gj_get_s(log, "reason"), "no log of nvgfx.hidd") :
                   "the log has no answer: no program asked for Vulkan, or it was not written");
    else if (!fresh)
        gj_set_str(s, "scope", "the start the log was written in; not proven to be this one");
    gj_set_str(s, "shows", "whether NVK made an instance and found the card; no work was given to it");

    /* 3. to 5. only from what a test printed. A text shows what happened where
       it was made: "reported", never a result of this computer. */
    snprintf(src, sizeof(src), "VulkanProbe output in %s", nz(gj_get_s(im, "file"), "the text given"));
    if (!p)
    {
        s = stage(out, "enumeration", "Devices a program gets", "not tested", NULL);
        gj_set_str(s, "reason", "no VulkanProbe output given (VULKANLOG=<file>)");
        gj_set_str(s, "shows", "which devices VulkanProbe would see without a window");
        s = stage(out, "execution", "Work done by the card", "not tested", NULL);
        gj_set_str(s, "reason", "no VulkanProbe output given (VULKANLOG=<file>)");
        gj_set_str(s, "shows", "whether vkCmdFillBuffer writes the expected values, without running a shader");
    }
    else
    {
        long long n = 0, count = 0, rp = 0, rc = 0;
        size_t k = 0;
        int pass = 0, fail = 0, cut = 0, cpu = 0, softpass = 0, elsewhere = 0, odd = 0;
        int whole = gj_is_true(gj_get(p, "complete")), counted = gj_get_i(p, "device_count", &count);
        const char *st;
        what[0] = 0;
        l = gj_get(p, "devices");
        for (x = l ? l->first : NULL; x; x = x->next, n++)
        {
            int soft = is(x, "type", "CPU") || software_name(nz(gj_get_s(x, "name"), ""));
            const char *addr = NULL;
            int here = cards_with(r, hex(x, "vendor_id"), hex(x, "device_id"), &addr);
            if (k < sizeof(what))
                k += (size_t)snprintf(what + k, sizeof(what) - k, "%s%s (%s%s)", n ? "; " : "", nz(gj_get_s(x, "name"), "?"),
                                      soft ? "software" : here > 1 ? "the model of several cards here" :
                                      here ? "the model of " : "no such card in this computer",
                                      here == 1 && !soft ? nz(addr, "?") : "");
            elsewhere += !soft && !here;
            cpu += soft;
            if (is(x, "result", "pass") && !gj_is_true(gj_get(x, "checked")))
                odd = 1;                            /* PASS without the check it rests on */
            else if (is(x, "result", "pass"))
                pass += !soft, softpass += soft;
            else if (is(x, "result", "fail"))
                fail += !soft;
            else
                cut++;
        }
        if (gj_get(p, "result_count") && gj_get_i(p, "result_passed", &rp) && gj_get_i(p, "result_count", &rc))
            odd |= rc != count || (n == count && rp != pass + softpass);
        else if (!gj_get_s(p, "instance_error"))
            whole = 0;
        if (gj_is_true(gj_get(p, "damaged_lines")) || (counted && n != count))
            cut++;
        s = stage(out, "enumeration", "Devices a program gets", gj_get_s(p, "instance_error") ? "reported: failed" :
                  !counted || (n != count) ? "incomplete" : !count ? "reported: none" :
                  cpu == n ? "reported: software only" : "reported: found", src);
        if (gj_get_s(p, "instance_error"))
            gj_set_str(s, "reason", gj_get_s(p, "instance_error"));
        else if (counted)
            gj_set(s, "detail", gj_strf("%lld device%s counted, %lld described%s%s", count, count == 1 ? "" : "s", n,
                                        what[0] ? ": " : "", what));
        if (elsewhere)
            gj_set_str(s, "scope", "another computer or another card");
        else
            gj_set_str(s, "scope", "where the text was made; not proven to be this computer");
        gj_set_str(s, "shows", "what the Vulkan library offered to that test, without a window");

        st = gj_get_s(p, "instance_error") ? "not reached" : odd ? "contradictory" : cut || !whole ? "incomplete" :
             !n ? "not reached" : fail && pass ? "reported: some failed" : fail ? "reported: failed" : pass ? "reported: pass" :
             "reported: software only";
        s = stage(out, "execution", "Work done by the card", st, src);
        for (x = l ? l->first : NULL; x; x = x->next)
            if (gj_get_s(x, "detail") && (!gj_get(s, "detail") || is(x, "result", "fail")))
                gj_put(s, "detail", gj_str(gj_get_s(x, "detail")));
        if (!strcmp(st, "contradictory"))
            gj_set_str(s, "reason", "the lines of the text do not agree with each other");
        else if (!strcmp(st, "incomplete"))
            gj_set(s, "reason", gj_strf("%d of %lld devices passed and the rest is not there: the test stopped or the text "
                                        "is cut or damaged", pass + softpass, count));
        gj_set_str(s, "scope", elsewhere ? "another computer or another card" :
                   "where the text was made; not proven to be this computer");
        gj_set_str(s, "shows", "a buffer filled by vkCmdFillBuffer and checked by the processor; no shader ran");
        if (elsewhere)
            gi_warning(w, "VULKAN_EVIDENCE_OTHER_CARD", "warning", NULL, NULL,
                       "The VulkanProbe output names a device this computer does not have. It comes from another computer, or "
                       "the card has been changed; it says nothing about the card here.");
    }

    x = gj_get(im, "window_test");
    snprintf(src, sizeof(src), "vkwsi output in %s", nz(gj_get_s(im, "file"), "the text given"));
    if (x)
    {
        const char *res = nz(gj_get_s(x, "result"), "?");
        int plain = !strcmp(res, "pass") || !strcmp(res, "fail");
        snprintf(what, sizeof(what), "%s%s", plain ? "reported: " : "", res);
        s = stage(out, "presentation", "Pictures in a window", what, src);
        gj_set(s, "detail", gj_strf("%s%s%s", nz(gj_get_s(x, "device"), "device not named"),
                                    gj_get_s(x, "presented_by") ? ", presented by " : "", nz(gj_get_s(x, "presented_by"), "")));
        if (gj_get_s(x, "first_failure") || gj_get_s(x, "missing"))
            gj_set_str(s, "reason", nz(gj_get_s(x, "first_failure"), gj_get_s(x, "missing")));
        gj_set_str(s, "scope", "where the text was made; not proven to be this computer");
    }
    else
    {
        s = stage(out, "presentation", "Pictures in a window", "not tested", NULL);
        gj_set_str(s, "reason", "no vkwsi output given; neither VulkanProbe nor a renderer name shows this");
    }
    gj_set_str(s, "shows", "pixels read back from the window or from the front buffer the display shows; not the monitor's picture");
}

static void check(const gj *r, gj *vk, gj *w)
{
    const gj *log = gj_get(vk, "driver_log"), *fw = gj_get(vk, "firmware"), *nvk = file_of(vk, "nvk.nvdd"), *c, *x;
    const gj *gm204 = firmware_card(vk), *l;
    const char *when = gj_is_true(gj_get(log, "this_start")) ? "" : " The log may be of another start.";
    long long bad = 0;

    /* Only one place was looked at. The system also searches the other
       drawers of LIBS:, so nothing is concluded about Vulkan itself. */
    for (c = gj_get(vk, "cards") ? gj_get(vk, "cards")->first : NULL; c; c = c->next)
        if (is(c, "driver", "NVGfx") && is(nvk, "status", "absent"))
        {
            if (gj_is_true(gj_get(nvk, "in_memory")))
                gi_warning(w, "VULKAN_DRIVER_ELSEWHERE", "info", "nvk.nvdd", NULL,
                           "nvk.nvdd is in memory although DEVS:Drivers/nvk.nvdd does not exist: it was loaded from another "
                           "place, or the file was removed since. Whether it works is not shown by this.");
            else
                gi_warning(w, "VULKAN_DRIVER_NOT_FOUND", "warning", "nvk.nvdd", NULL,
                           "nvgfx.hidd drives %s, but DEVS:Drivers/nvk.nvdd, the usual place of its Vulkan driver, does not "
                           "exist. Other drawers of LIBS: were not searched. Programs get Vulkan from this card only if the "
                           "system finds the file there.", nz(gj_get_s(c, "pci"), "?"));
            break;
        }
    if (gm204 && gj_get_i(fw, "missing", &bad) && bad)
        gi_warning(w, "FIRMWARE_INCOMPLETE", "warning", gj_get_s(gm204, "pci"), NULL,
                   "%lld of the %d firmware files of a GM204 are missing or empty in %s. Without all of them nvgfx.hidd "
                   "cannot start the card's graphics engine.", bad, GI_GM204_FILES, GI_GM204_DIR);
    if (gm204 && gj_get_i(fw, "different", &bad) && bad)
        gi_warning(w, "FIRMWARE_DIFFERS", "info", gj_get_s(gm204, "pci"), NULL,
                   "%lld firmware files of the GM204 are not those of %s. They may be of another release or damaged; "
                   "the driver does not check them.", bad, GI_GM204_RELEASE);
    if (!log || is(log, "written", "in an earlier start") || !gj_get(vk, "cards")->count)
        return;
    if (is(log, "nvk", "rejected"))
        gi_warning(w, "NVK_REJECTED_CARD", "warning", "nvk.nvdd", NULL,
                   "According to the driver's log NVK was asked for Vulkan and answered that it cannot drive the card%s%s.%s",
                   gj_get_s(log, "nvk_error") ? ": " : "", nz(gj_get_s(log, "nvk_error"), ""), when);
    if (gj_is_true(gj_get(log, "card_refused")))
        gi_warning(w, "NVGFX_REFUSED_CARD", "warning", "nvgfx.hidd", NULL,
                   "According to its log nvgfx.hidd cannot drive the card: the chip is not supported or its firmware is "
                   "missing.%s", when);
    l = gj_get(log, "firmware_unavailable");
    for (x = l ? l->first : NULL; x; x = x->next)
        if (x->s && (!strcmp(x->s, "gr") || !strcmp(x->s, "acr")))
        {
            gi_warning(w, "FIRMWARE_NOT_LOADED", "warning", "nvgfx.hidd", NULL,
                       "According to its log nvgfx.hidd could not load the firmware of the unit \"%s\". The graphics engine "
                       "does not work without it.%s", x->s, when);
            break;
        }
    (void)r;
}

void gi_vulkan_analyse(gj *r, gj *w)
{
    gj *vk = gj_get(r, "vulkan");
    if (!vk || vk->type != GJ_OBJ)
        return;
    cards(r, vk, w);
    screen_gpu(r, vk);
    application_gpu(r, vk, w);
    stages(r, vk, w);
    check(r, vk, w);
}

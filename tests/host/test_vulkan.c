/* Host tests of src/vulkan.c: the known lines of VulkanProbe, vkwsi,
   nvgfx.hidd and ANGLE as their sources print them, and what is concluded
   from them. No text here is a result of a real card. */
#include "gpuinfo.h"
#include "vulkan.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failures;
#define CHECK(c, what) do { checks++; if (!(c)) { failures++; printf("FAIL  %s (line %d)\n", what, __LINE__); } } while (0)

#define DEV980 "device 0: 'NVIDIA GeForce GTX 980 (NVK GM204)', discrete GPU, vendor 0x10de device 0x13c0, Vulkan 1.3.354, driver 0x06800007\n"
#define DEVCPU "device 1: 'llvmpipe (LLVM 20.1.0, 256 bits)', CPU, vendor 0x10005 device 0x0000, Vulkan 1.4.354, driver 0x06800007\n"
#define QUEUE  "  queue family 0: 16 queue(s) graphics compute transfer\n  memory heap 0: 4096 MB device-local\n"
#define DONE   "  device and queue (family 0) created; fill test:\n    fill check: 1024 words correct (memory type 1)\n  PASS\n"
#define INST   "instance: Vulkan 1.3.0 (0)\n"
#define ANGLE980 "ANGLE (NVIDIA, Vulkan 1.3.354 (NVIDIA NVIDIA GeForce GTX 980 (NVK GM204) (0x000013C0)), NVK-26.0.128.7)"
#define ANGLESW  "ANGLE (Mesa, Vulkan 1.4.354 (llvmpipe (LLVM 20.1.0 256 bits) (0x00000000)), llvmpipe-26.2.7)"

/* A report with cards "vvvv:dddd" at 01:00.0, 02:00.0; the screen is on the first */
static gj *report(const char *a, const char *b, int nvgfx)
{
    gj *r = gj_obj(), *l = gj_set_arr(gj_set_obj(r, "pci"), "display_controllers"), *d, *s, *vk, *f;
    const char *id[2];
    int i;
    id[0] = a;
    id[1] = b;
    gj_set_str(r, "schema", GI_SCHEMA);
    for (i = 0; i < 2 && id[i]; i++)
    {
        d = gj_push(l, gj_obj());
        gj_set_str(d, "address", i ? "02:00.0" : "01:00.0");
        gj_set(d, "vendor_id", gj_strf("0x%.4s", id[i]));
        gj_set(d, "product_id", gj_strf("0x%.4s", id[i] + 5));
        if (!strcmp(id[i], "10de:13c0"))
            gj_set_str(d, "product_name", "GM204 [GeForce GTX 980]");
    }
    d = gj_push(gj_set_arr(r, "drivers"), gj_obj());
    gj_set_str(d, "id", "driver:0");
    gj_set_str(d, "name", nvgfx ? "NVGfx" : "Other");
    if (nvgfx)
        gj_set_str(d, "hardware_name", "NVIDIA GM204 (Maxwell) Gfx Adaptor");
    if (a)
        gj_push(gj_set_arr(d, "pci"), gj_str("01:00.0"));
    s = gj_push(gj_set_arr(r, "screens"), gj_obj());
    gj_set_bool(s, "default", 1);
    gj_set_str(s, "public_name", "Workbench");
    gj_set_str(s, "driver", "driver:0");
    vk = gj_set_obj(r, "vulkan");
    f = gj_push(gj_set_arr(vk, "driver_files"), gj_obj());
    gj_set_str(f, "name", "nvk.nvdd");
    gj_set_str(f, "status", "present");
    return r;
}

static void give(gj *r, const char *key, const char *text)
{
    struct gi_vktext t;
    gj *o = gj_put(gj_get(r, "vulkan"), key, gj_obj());
    gj_set_str(o, "file", "given.txt");
    gi_vktext_begin(&t, o);
    gi_vktext_add(&t, text, strlen(text));
    gi_vktext_end(&t);
}

static const char *stage(const gj *r, const char *name, const char *key)
{
    const gj *l = gj_path(r, "vulkan.stages"), *x;
    for (x = l ? l->first : NULL; x; x = x->next)
        if (!strcmp(gj_get_s(x, "stage"), name))
            return gj_get_s(x, key) ? gj_get_s(x, key) : "";
    return "(none)";
}

static int warned(const gj *r, const char *code)
{
    const gj *l = gj_get(r, "warnings"), *x;
    for (x = l ? l->first : NULL; x; x = x->next)
        if (!strcmp(gj_get_s(x, "code"), code))
            return 1;
    return 0;
}

static const char *app(const gj *r, const char *key)
{
    const char *s = gj_get_s(gj_path(r, "vulkan.application_gpu"), key);
    return s ? s : "";
}

#define IS(name, want) CHECK(!strcmp(stage(r, name, "status"), want), name " is " want)

static void test_sha(void)
{
    struct gi_sha256 s;
    char hex[65], big[200];
    gi_sha256_init(&s);
    gi_sha256_hex(&s, hex);
    CHECK(!strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), "SHA-256 of nothing");
    gi_sha256_init(&s);
    gi_sha256_add(&s, "abc", 3);
    gi_sha256_hex(&s, hex);
    CHECK(!strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), "SHA-256 of abc");
    gi_sha256_init(&s);
    gi_sha256_add(&s, "abcdbcdecdefdefgefghfghighijhi", 30);
    gi_sha256_add(&s, "jkijkljklmklmnlmnomnopnopq", 26);
    gi_sha256_hex(&s, hex);
    CHECK(!strcmp(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), "SHA-256, padding in a second block");
    memset(big, 'a', sizeof(big));
    gi_sha256_init(&s);
    { int i; for (i = 0; i < 5000; i++) gi_sha256_add(&s, big, 200); }
    gi_sha256_hex(&s, hex);
    CHECK(!strcmp(hex, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"), "SHA-256 of a million a");
}

static void test_nothing_given(void)
{
    gj *r = report("10de:13c0", NULL, 1);
    gi_analyse(r);
    IS("driver_file", "present");
    IS("driver_answer", "unknown");
    IS("enumeration", "not tested");
    IS("execution", "not tested");
    CHECK(strstr(stage(r, "enumeration", "shows"), "without a window"), "passive enumeration explained");
    CHECK(strstr(stage(r, "execution", "shows"), "vkCmdFillBuffer"), "passive buffer check explained");
    IS("presentation", "not tested");
    CHECK(!strcmp(app(r, "status"), "unknown"), "no program known");
    CHECK(!strcmp(gj_sval(gj_path(r, "vulkan.screen_gpu.pci")), "01:00.0"), "card of the screen");
    CHECK(!strcmp(gj_get_s(gj_at(gj_path(r, "vulkan.cards"), 0), "chip"), "GM204"), "chip from the driver");
    CHECK(!warned(r, "VULKAN_DRIVER_NOT_FOUND") && !warned(r, "VULKAN_DRIVER_ELSEWHERE"), "file is there");
    gj_put(gj_at(gj_path(r, "vulkan.driver_files"), 0), "status", gj_str("absent"));
    gi_analyse(r);
    IS("driver_file", "absent");
    CHECK(warned(r, "VULKAN_DRIVER_NOT_FOUND"), "no file in the usual place for nvgfx's card");
    CHECK(!warned(r, "VULKAN_DRIVER_ELSEWHERE"), "and none in memory");
    {
        const gj *x;
        for (x = gj_get(r, "warnings")->first; x; x = x->next)
            if (!strcmp(gj_get_s(x, "code"), "VULKAN_DRIVER_NOT_FOUND"))
                CHECK(strstr(gj_get_s(x, "message"), "DEVS:Drivers/nvk.nvdd") && !strstr(gj_get_s(x, "message"), "OpenGL") &&
                      strstr(gj_get_s(x, "message"), "were not searched"), "it speaks of the place looked at only");
    }
    gj_put(gj_at(gj_path(r, "vulkan.driver_files"), 0), "in_memory", gj_bool(1));
    gi_analyse(r);
    IS("driver_file", "absent");
    CHECK(warned(r, "VULKAN_DRIVER_ELSEWHERE") && !warned(r, "VULKAN_DRIVER_NOT_FOUND"), "loaded from another place");
    CHECK(!strcmp(stage(r, "driver_file", "detail"), "nvk.nvdd is in memory"), "and the step says so");
    CHECK(gj_path(r, "vulkan.stages")->count == 5, "a second analysis replaces the first");
    gj_free(r);
    r = report("1234:1111", NULL, 0);
    gj_put(gj_at(gj_path(r, "vulkan.driver_files"), 0), "status", gj_str("absent"));
    gi_analyse(r);
    CHECK(!warned(r, "VULKAN_DRIVER_NOT_FOUND"), "no NVIDIA card, nothing missing");
    give(r, "driver_log", "[NVK] NVK cannot drive the card\nnouveau: gr: firmware unavailable\n");
    gi_analyse(r);
    CHECK(!warned(r, "NVK_REJECTED_CARD") && !warned(r, "FIRMWARE_NOT_LOADED"), "a log without a card warns of nothing");
    gj_free(r);
}

static void test_probe(void)
{
    gj *r = report("10de:13c0", NULL, 1);
    give(r, "imported", INST "1 physical device(s)\n" DEV980 QUEUE DONE "result: 1 of 1 device(s) passed\n");
    gi_analyse(r);
    IS("enumeration", "reported: found");
    IS("execution", "reported: pass");
    IS("presentation", "not tested");
    IS("driver_answer", "unknown");
    CHECK(strstr(stage(r, "execution", "scope"), "not proven to be this computer"), "a text is no local proof");
    CHECK(strstr(stage(r, "execution", "shows"), "no shader ran"), "what the fill test is");
    CHECK(!strcmp(app(r, "status"), "unknown"), "the probe is not the program");

    /* a console text with the log's prefixes and other lines between */
    give(r, "imported", "[VulkanProbe] " INST "[Nouveau] x\n[VulkanProbe] 1 physical device(s)\r\n[VulkanProbe] " DEV980
         "[VulkanProbe]     fill check: 1024 words correct (memory type 1)\n[VulkanProbe]   PASS\n"
         "[VulkanProbe] result: 1 of 1 device(s) passed\n");
    gi_analyse(r);
    IS("execution", "reported: pass");

    /* two counted, one passed, the rest missing */
    give(r, "imported", INST "2 physical device(s)\n" DEV980 QUEUE DONE);
    gi_analyse(r);
    IS("enumeration", "incomplete");
    IS("execution", "incomplete");
    give(r, "imported", INST "2 physical device(s)\n" DEV980 QUEUE DONE "result: 2 of 2 device(s) passed\n");
    gi_analyse(r);
    IS("execution", "incomplete");
    give(r, "imported", INST "2 physical device(s)\n" DEV980 QUEUE DONE DEVCPU QUEUE DONE "result: 2 of 2 device(s) passed\n");
    gi_analyse(r);
    IS("execution", "reported: pass");
    give(r, "imported", INST "1 physical device(s)\n" DEV980 QUEUE DONE "result: 0 of 1 device(s) passed\n");
    gi_analyse(r);
    IS("execution", "contradictory");
    give(r, "imported", INST "1 physical device(s)\n" DEV980 "  PASS\nresult: 1 of 1 device(s) passed\n");
    gi_analyse(r);
    IS("execution", "contradictory");
    give(r, "imported", INST "1 physical device(s)\n" DEV980 QUEUE);
    gi_analyse(r);
    IS("enumeration", "reported: found");
    IS("execution", "incomplete");
    give(r, "imported", INST "1 physical device(s)\n" DEVCPU QUEUE DONE "result: 1 of 1 device(s) passed\n");
    gi_analyse(r);
    IS("enumeration", "reported: software only");
    IS("execution", "reported: software only");

    /* a failure of one device is not a failure of the instance */
    give(r, "imported", INST "1 physical device(s)\n" DEV980 QUEUE "  FAIL: vkCreateDevice (-3)\nresult: 0 of 1 device(s) passed\n");
    gi_analyse(r);
    CHECK(!gj_path(r, "vulkan.imported.probe.instance_error"), "vkCreateDevice is no instance error");
    IS("enumeration", "reported: found");
    IS("execution", "reported: failed");
    CHECK(!strcmp(stage(r, "execution", "detail"), "vkCreateDevice (-3)"), "the failure is named");
    give(r, "imported", INST "FAIL: vkCreateInstance (-9): no Vulkan driver for this display, and no software one\nRC 20\n");
    gi_analyse(r);
    IS("enumeration", "reported: failed");
    IS("execution", "not reached");
    CHECK(strstr(stage(r, "enumeration", "reason"), "(-9)"), "the instance error is named");
    give(r, "imported", INST "FAIL: vkEnumeratePhysicalDevices (-3)\n");
    gi_analyse(r);
    IS("enumeration", "reported: failed");
    give(r, "imported", INST "0 physical device(s)\nresult: 0 of 0 device(s) passed\n");
    gi_analyse(r);
    IS("enumeration", "reported: none");
    IS("execution", "not reached");

    /* the last run counts */
    give(r, "imported", INST "FAIL: vkCreateInstance (-9): x\n" INST "1 physical device(s)\n" DEV980 DONE "result: 1 of 1 device(s) passed\n");
    gi_analyse(r);
    IS("execution", "reported: pass");
    gj_free(r);

    /* the same text beside another card */
    r = report("10de:1c03", NULL, 1);
    give(r, "imported", INST "1 physical device(s)\n" DEV980 QUEUE DONE "result: 1 of 1 device(s) passed\n");
    gi_analyse(r);
    CHECK(!strcmp(stage(r, "execution", "scope"), "another computer or another card"), "text of another card");
    CHECK(warned(r, "VULKAN_EVIDENCE_OTHER_CARD"), "and a warning");
    gj_free(r);
}

static void test_damaged(void)
{
    static const char *const bad[] =
    {
        "device 0: 'X', vendor 0x10de device 0x13c0, Vulkan 1.3.0\n", "device 0: 'X'', vendor 0x10de\n",
        "device 0: X, vendor 0x10de device 0x13c0\n", "device 0: ', vendor 0x', \n", "device 0: '', vendor 0x\n",
        "device 0: ', ', vendor 0x1\n"
    };
    static const char all[] = INST "2 physical device(s)\n" DEV980 QUEUE DONE DEVCPU "  FAIL: vkCreateDevice (-3)\n"
        "result: 1 of 2 device(s) passed\n[vkwsi] instance version 1.3.0\n[vkwsi] 1 device(s), using 'X'\n"
        "[vkwsi] presenting by scan-out: 3 buffers, on a plane\n[vkwsi] done: PASS (0 failure(s))\nx " ANGLE980 " y\n"
        "nouveau: NVIDIA GM204 (124000a1)\nnouveau: gr: firmware unavailable\n[NVK] NVK drives the card\n";
    size_t i, j;
    gj *r;
    for (i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    {
        char text[400];
        snprintf(text, sizeof(text), INST "1 physical device(s)\n%s  FAIL: vkCreateDevice (-3)\n", bad[i]);
        r = report("10de:13c0", NULL, 1);
        give(r, "imported", text);
        gi_analyse(r);
        CHECK(strcmp(stage(r, "execution", "status"), "reported: pass"), "a damaged device line");
        CHECK(!gj_path(r, "vulkan.imported.probe.instance_error"), "and the error after it");
        gj_free(r);
    }
    /* cut after every byte, and with one byte changed */
    for (i = 0; i <= sizeof(all) - 1; i++)
    {
        for (j = 0; j < 4; j++)
        {
            char *t = malloc(sizeof(all));
            memcpy(t, all, sizeof(all));
            if (!j)
                t[i] = 0;
            else if (i < sizeof(all) - 1)
                t[i] = "\0\n',"[j];
            r = report("10de:13c0", NULL, 1);
            give(r, "imported", t);
            give(r, "driver_log", t);
            gi_analyse(r);
            if (!j && i < sizeof(INST "2 physical device(s)\n" DEV980 QUEUE DONE DEVCPU) && !strncmp(stage(r, "execution", "status"), "reported", 8))
                CHECK(0, "a cut text gives no result");
            gj_free(r);
            free(t);
        }
    }
    checks++;
}

static void test_window(void)
{
#define WSI "[vkwsi] instance version 1.3.0\n[vkwsi] 1 device(s), using 'NVIDIA GeForce GTX 980 (NVK GM204)'\n"
#define SCAN "[vkwsi] colour frames done, 0 failure(s) so far\n[vkwsi] presenting by scan-out: 3 buffers, on a plane\n" \
    "[vkwsi] render pass frames done, 0 failure(s) so far\n"
#define WIN(a, b) WSI "[vkwsi] colour frames done, " a " failure(s) so far\n[vkwsi] presenting by read-back\n" \
    "[vkwsi] render pass frames done, " b " failure(s) so far\n[vkwsi] done: PASS (0 failure(s))\n"
    gj *r = report("10de:13c0", NULL, 1);
    give(r, "imported", "[vkwsi] done: PASS (0 failure(s))\n");
    gi_analyse(r);
    IS("presentation", "incomplete");
    give(r, "imported", WSI "[vkwsi] done: PASS (0 failure(s))\n");
    gi_analyse(r);
    IS("presentation", "incomplete");
    give(r, "imported", WSI SCAN);
    gi_analyse(r);
    IS("presentation", "incomplete");
    give(r, "imported", WSI SCAN "[vkwsi] done: PASS (0 failure(s))\n");
    gi_analyse(r);
    IS("presentation", "reported: pass");
    IS("execution", "not tested");
    CHECK(strstr(stage(r, "presentation", "shows"), "front buffer"), "what is read back");
    give(r, "imported", WIN("1", "1"));
    gi_analyse(r);
    IS("presentation", "contradictory");
    give(r, "imported", WIN("0", "2"));
    gi_analyse(r);
    IS("presentation", "contradictory");
    give(r, "imported", WSI "[vkwsi] colour frames done, 0 failure(s) so far\n[vkwsi] presenting by read-back\n[vkwsi] done: PASS (0 failure(s))\n");
    gi_analyse(r);
    IS("presentation", "incomplete");
    give(r, "imported", WSI SCAN "[vkwsi] FAIL: frame 1: window has 000000, expected ff0000\n[vkwsi] done: PASS (0 failure(s))\n");
    gi_analyse(r);
    IS("presentation", "contradictory");
    give(r, "imported", WSI SCAN "[vkwsi] FAIL: frame 1: x\n[vkwsi] done: FAIL (1 failure(s))\n");
    gi_analyse(r);
    IS("presentation", "reported: fail");
    gj_free(r);
}

static void test_program(void)
{
    char many[2000] = "";
    int i;
    gj *r = report("10de:13c0", NULL, 1);
    give(r, "imported", "GL_RENDERER " ANGLE980 "\nVulkan: Disabled\n" ANGLE980 "\n");
    gi_analyse(r);
    CHECK(!strcmp(app(r, "status"), "reported") && !strcmp(app(r, "api"), "Vulkan"), "\"Vulkan: Disabled\" does not matter");
    CHECK(!strcmp(app(r, "device"), "NVIDIA NVIDIA GeForce GTX 980 (NVK GM204)"), "the program's device");
    CHECK(strstr(app(r, "compared_with_screen"), "same model"), "the model of the screen's card");
    IS("enumeration", "not tested");
    IS("execution", "not tested");
    IS("presentation", "not tested");
    give(r, "imported", ANGLE980 "\n" ANGLESW "\n");
    gi_analyse(r);
    CHECK(!strcmp(app(r, "status"), "ambiguous"), "two different renderers");
    CHECK(!warned(r, "VULKAN_APP_SOFTWARE"), "and no verdict");
    give(r, "imported", ANGLESW "\n");
    gi_analyse(r);
    CHECK(strstr(app(r, "compared_with_screen"), "software") && warned(r, "VULKAN_APP_SOFTWARE"), "software renderer");
    for (i = 0; i < 9; i++)     /* the same device, nine driver versions */
        snprintf(many + strlen(many), sizeof(many) - strlen(many),
                 "ANGLE (NVIDIA, Vulkan 1.3.%d (GTX (NVK GM204) (0x000013C0)), NVK-%d)\n", i, i);
    give(r, "imported", many);
    gi_analyse(r);
    CHECK(!strcmp(app(r, "status"), "ambiguous") && strstr(app(r, "reason"), "more than 8"), "more than eight names");
    gj_free(r);

    /* the same device number of three makers */
    r = report("1002:13c0", "10de:13c0", 0);
    give(r, "imported", ANGLE980 "\n");
    gi_analyse(r);
    CHECK(!strcmp(app(r, "pci"), "02:00.0") && strstr(app(r, "compared_with_screen"), "another card"), "NVIDIA's 13c0");
    CHECK(warned(r, "VULKAN_APP_OTHER_GPU"), "another card than the screen's");
    give(r, "imported", "ANGLE (AMD, Vulkan 1.4.0 (AMD Radeon X (RADV Y) (0x000013C0)), radv-26.3.0)\n");
    gi_analyse(r);
    CHECK(!strcmp(app(r, "pci"), "01:00.0"), "AMD's 13c0");
    give(r, "imported", "ANGLE (Intel, Vulkan 1.4.0 (Intel X (0x000013C0)), ANV-26.3.0)\n");
    gi_analyse(r);
    CHECK(!*app(r, "pci") && strstr(app(r, "compared_with_screen"), "not a card"), "Intel's 13c0 is not here");
    give(r, "imported", "ANGLE (Who, Vulkan 1.4.0 (X (0x000013C0)), d)\n");
    gi_analyse(r);
    CHECK(!*app(r, "pci") && strstr(app(r, "compared_with_screen"), "unknown"), "a maker that is not named");
    gj_free(r);
    r = report("10de:13c0", "10de:13c0", 1);
    give(r, "imported", ANGLE980 "\n");
    gi_analyse(r);
    CHECK(strstr(app(r, "compared_with_screen"), "several cards"), "two cards of one model");
    gj_free(r);
}

static void test_log(void)
{
    gj *r = report("10de:13c0", NULL, 1), *log;
#define LOG(text, fresh) do { give(r, "driver_log", text); log = gj_path(r, "vulkan.driver_log"); \
    gj_set_bool(log, "this_start", fresh == 1); if (!fresh) gj_set_str(log, "written", "in an earlier start"); gj_set_str(log, "path", "SYS:nouveau.log"); gi_analyse(r); } while (0)
    LOG("nouveau: NVIDIA GM204 (124000a1)\nnouveau: pmu: firmware unavailable\n[NVK] NVK drives the card\n", 1);
    IS("driver_answer", "accepted");
    IS("execution", "not tested");
    CHECK(!warned(r, "FIRMWARE_NOT_LOADED"), "no PMU firmware is normal for this chip");
    CHECK(!warned(r, "CHIP_SOURCES_DIFFER"), "all sources agree");
    CHECK(gj_get(gj_at(gj_path(r, "vulkan.cards"), 0), "chip_sources")->count == 4, "four sources of the chip");
    LOG("[NVK] NVK drives the card\n", 0);
    IS("driver_answer", "unknown");
    LOG("[NVK] NVK cannot drive the card\nnouveau: gr: firmware unavailable\n", 0);
    CHECK(!warned(r, "NVK_REJECTED_CARD") && !warned(r, "FIRMWARE_NOT_LOADED"), "an old log warns of nothing");
    LOG("nouveau: NVIDIA GM200 (120000a1)\n[NVK] NVK drives the card\n", 2);
    IS("driver_answer", "logged: accepted");
    CHECK(strstr(stage(r, "driver_answer", "scope"), "not proven"), "a log on disk is not certain");
    CHECK(!warned(r, "CHIP_SOURCES_DIFFER"), "and names no chip of this start");
    LOG("[NVK] vkCreateInstance failed (-3)\n[NVK] NVK cannot drive the card\n", 1);
    IS("driver_answer", "rejected");
    CHECK(warned(r, "NVK_REJECTED_CARD"), "rejection");
    LOG("[Nouveau] Vulkan: no nvk.nvdd - none for this card\n", 1);
    IS("driver_answer", "could not be opened");
    IS("driver_file", "present");
    LOG("nouveau: gr: firmware unavailable\n[nouveau] firmware: cannot open DEVS:Firmware/nvidia/gm204/gr/sw_ctx.bin\n", 1);
    CHECK(warned(r, "FIRMWARE_NOT_LOADED"), "graphics firmware");
    CHECK(gj_path(r, "vulkan.driver_log.firmware_not_opened")->count == 1, "the file is named");
    LOG("nouveau: NVIDIA GM200 (120000a1)\n", 1);
    CHECK(warned(r, "CHIP_SOURCES_DIFFER"), "sources differ");
    gj_free(r);
}

static const char *needed(gj *r)
{
    gj *vk = gj_get(r, "vulkan");
    if (!gj_get(vk, "firmware"))
        gj_set_int(gj_set_obj(vk, "firmware"), "missing", 15);
    gi_analyse(r);
    return gj_sval(gj_path(r, "vulkan.firmware.needed"));
}

static void test_firmware(void)
{
    gj *r = report("10de:13c0", NULL, 0), *d = gj_at(gj_path(r, "pci.display_controllers"), 0);
    gj_remove(d, "product_name");
    CHECK(!strncmp(needed(r), "yes", 3), "13c0 without pci.ids");
    CHECK(warned(r, "FIRMWARE_INCOMPLETE"), "and its files are missing");
    gj_put(d, "product_name", gj_str("GM204M [GeForce GTX 980M]"));
    CHECK(!strncmp(needed(r), "yes", 3) && !warned(r, "CHIP_SOURCES_DIFFER"), "GM204M is a GM204");
    gj_put(d, "product_name", gj_str("GP106 [GeForce GTX 1060]"));
    CHECK(!strncmp(needed(r), "unknown", 7) && !warned(r, "FIRMWARE_INCOMPLETE"), "sources that differ");
    gj_free(r);
    r = report("10de:1c03", NULL, 0);
    CHECK(!strncmp(needed(r), "unknown", 7) && !warned(r, "FIRMWARE_INCOMPLETE"), "a card nobody names");
    gj_put(gj_at(gj_path(r, "pci.display_controllers"), 0), "product_name", gj_str("GP106 [GeForce GTX 1060 6GB]"));
    CHECK(!strncmp(needed(r), "no: the NVIDIA", 14), "another chip");
    gj_free(r);
    r = report("1002:13c0", NULL, 0);
    CHECK(!strcmp(needed(r), "no: no NVIDIA card") && !warned(r, "FIRMWARE_INCOMPLETE"), "13c0 of another maker");
    gj_free(r);
    r = report("10de:1c03", "10de:13c0", 0);
    CHECK(!strncmp(needed(r), "yes: 02:00.0", 12), "the second card");
    gj_free(r);
}

int main(void)
{
    gj *old = gj_obj();
    gi_analyse(old);
    CHECK(!gj_get(old, "vulkan"), "an older report stays without the section");
    gj_free(old);
    test_sha();
    test_nothing_given();
    test_probe();
    test_damaged();
    test_window();
    test_program();
    test_log();
    test_firmware();
    printf("vulkan: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}

/*
 * GPUInfoTestFiles: saving files while a session records, on a running AROS.
 * It is linked with GPUInfo's own modules and starts GPUInfo from its drawer
 * for the readings. Not packaged.
 *
 *   GPUInfoTestFiles DIR=RAM:gitest [LONG=<minutes>] [FULL=<dir on the volume to fill>]
 *                    [SESSIONS=<n>] [RUNS=<n>]
 *
 * SESSIONS: n sessions one after the other in this process, RUNS: GPUInfo
 * MONITOR n times; both with the free memory after each.
 *
 * Everything it makes is inside DIR (and FULL) and is deleted by name.
 */
#include "mon_aros.h"
#include "gpuinfo.h"

#include <devices/timer.h>
#include <dos/dostags.h>
#include <proto/timer.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static int checks, failures;
static char err[300], dir[200];
#define CHECK(c, what) do { int good = (c) != 0; checks++; failures += !good; \
    printf("%s  %s%s%s\n", good ? "ok  " : "FAIL", what, err[0] ? "   | " : "", err); fflush(stdout); err[0] = 0; } while (0)

static const char *in(const char *name)
{
    static char b[4][400];
    static int k;
    k = (k + 1) & 3;
    snprintf(b[k], sizeof(b[k]), "%s%s%s", dir, dir[strlen(dir) - 1] == ':' ? "" : "/", name);
    return b[k];
}

static char *text_of(const char *path)
{
    char e[200];
    size_t n;
    return gi_load_file(path, 64 << 20, &n, e, sizeof(e));
}

static int holds(const char *path, const char *text)
{
    char *t = text_of(path);
    int same = t && !strcmp(t, text);
    free(t);
    return same;
}

static int save(const char *path, const char *text)
{
    err[0] = 0;
    return gi_save_file(path, text, strlen(text), err, sizeof(err));
}

/* Names in d that contain part */
static int count(const char *d, const char *part)
{
    struct FileInfoBlock *f = AllocDosObject(DOS_FIB, NULL);
    BPTR l = Lock((CONST_STRPTR)d, SHARED_LOCK);
    int n = 0;
    if (l && f && Examine(l, f))
        while (ExNext(l, f))
            n += strstr((const char *)f->fib_FileName, part) != NULL;
    if (l)
        UnLock(l);
    if (f)
        FreeDosObject(DOS_FIB, f);
    return n;
}

static int begin(struct mon_config *c, const char *csv)
{
    memset(c, 0, sizeof(*c));
    c->interval_ms = 250;
    c->period_ms = MON_PERIOD_MS;
    snprintf(c->csv, sizeof(c->csv), "%s", csv);
    NameFromLock(GetProgramDir(), (STRPTR)c->prog, sizeof(c->prog));
    AddPart((STRPTR)c->prog, (CONST_STRPTR)"GPUInfo", sizeof(c->prog));
    return mon_session_start(c, FindTask(NULL), SIGBREAKF_CTRL_F, err, sizeof(err));
}

static void wait_rows(unsigned long n)
{
    int i;
    for (i = 0; mon.rows_seen < n && mon.state != MON_ST_IDLE && i < 25 * 60 * 100; i++)
        Delay(2);
}

static void finish(void)
{
    mon_session_ask_stop();
    mon_session_wait();
}

/* Every sample line of the export is in the recording, and in this order */
static long compare(const char *exported, const char *recorded, long *missing)
{
    char *x = text_of(exported), *r = text_of(recorded), *p, *q, *from = r;
    long n = 0;
    *missing = 0;
    for (p = x; p && *p; p = q + 1)
    {
        char keep, *hit;
        if (!(q = strchr(p, '\n')))
            break;
        if (strncmp(p, "sample,", 7))
            continue;
        keep = q[1];
        q[1] = 0;
        n++;
        if (from && (hit = strstr(from, p)))
            from = hit;
        else
        {
            if (!*missing)
                printf("      first line not in the recording: %s", p);
            ++*missing;
        }
        q[1] = keep;
    }
    free(x);
    free(r);
    return n;
}

static double seconds(void)
{
    return (double)mon_now() / mon_clk.per_us / 1e6;
}

static void set_time(LONG by)
{
    struct MsgPort *p = CreateMsgPort();
    struct timerequest *t = (struct timerequest *)CreateIORequest(p, sizeof(*t));
    if (t && !OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_VBLANK, (struct IORequest *)t, 0))
    {
        t->tr_node.io_Command = TR_GETSYSTIME;
        DoIO((struct IORequest *)t);
        t->tr_time.tv_secs += by;
        t->tr_node.io_Command = TR_SETSYSTIME;
        DoIO((struct IORequest *)t);
        CloseDevice((struct IORequest *)t);
    }
    DeleteIORequest((struct IORequest *)t);
    DeleteMsgPort(p);
}

static int has_event(int type, const char *part)
{
    unsigned long i;
    int n = 0;
    for (i = 0; i < mon_event_count(&mon.d); i++)
    {
        const struct mon_event *e = mon_event_at(&mon.d, i);
        if (e->type == type)
        {
            printf("      %.0f ms: %s\n", e->t_ms, e->text);
            n += strstr(e->text, part) != NULL;
        }
    }
    return n;
}

static int protected_file(const char *path)
{
    struct FileInfoBlock *f = AllocDosObject(DOS_FIB, NULL);
    BPTR l = Lock((CONST_STRPTR)path, SHARED_LOCK);
    int is = f && l && Examine(l, f) && (f->fib_Protection & FIBF_DELETE);
    if (l)
        UnLock(l);
    if (f)
        FreeDosObject(DOS_FIB, f);
    return is;
}

static void test_replace(void)
{
    char b[400], longer[420];
    APTR *held = NULL, *m;
    ULONG n;
    int i, ok;
    CHECK(save(in("a.txt"), "first") && holds(in("a.txt"), "first"), "a new file");
    CHECK(save(in("a.txt"), "second") && holds(in("a.txt"), "second"), "an old file is replaced");
    CHECK(!count(dir, ".tmp"), "no temporary file stays");
    SetProtection((CONST_STRPTR)in("a.txt"), FIBF_DELETE);
    if (protected_file(in("a.txt")))
    {
        CHECK(!save(in("a.txt"), "third"), "a protected file is refused");
        SetProtection((CONST_STRPTR)in("a.txt"), 0);
        CHECK(holds(in("a.txt"), "second"), "and is unchanged");
    }
    else
        printf("      this file system does not keep the protection from deletion\n");
    CHECK(!save(dir, "x"), "a drawer is refused");
    CHECK(!save(in(""), "x"), "no name is refused");
    memset(longer, 'x', sizeof(longer));
    longer[sizeof(longer) - 1] = 0;
    memcpy(longer, "RAM:", 4);
    CHECK(!save(longer, "x"), "a path that is too long is refused");
    longer[299] = 0;
    CHECK(!mon_unused_name(longer, b, 256, err, sizeof(err)) && !b[0], "as the name of a recording too");
    CHECK(!save("NOSUCHVOLUME:x/a.csv", "x"), "a missing volume is an error");
    for (ok = 1, i = 1; ok && i < 1000; i++)
    {
        BPTR f;
        mon_name_numbered(in("n.csv"), i, b, sizeof(b));
        if ((f = Open((CONST_STRPTR)b, MODE_NEWFILE)))
            Close(f);
        else
            ok = 0;
    }
    CHECK(ok && !mon_unused_name(in("n.csv"), b, sizeof(b), err, sizeof(err)), "all numbers in use is an error");
    for (i = 1; i < 1000; i++)
    {
        mon_name_numbered(in("n.csv"), i, b, sizeof(b));
        DeleteFile((CONST_STRPTR)b);
    }
    /* no memory: every block larger than 16 KB is taken for a moment */
    if (mon.d.s)
    {
        Forbid();
        for (n = 0x40000000; n >= 16384; n /= 2)
            while ((m = AllocVec(n, MEMF_ANY)))
            {
                *m = held;
                held = m;
            }
        ok = mon_session_export(in("a.txt"), err, sizeof(err));
        while ((m = held))
        {
            held = *m;
            FreeVec(m);
        }
        Permit();
        CHECK(!ok && holds(in("a.txt"), "second"), "without memory an export fails and the old file stays");
    }
    DeleteFile((CONST_STRPTR)in("a.txt"));
}

static void test_recording(void)
{
    struct mon_config c;
    char b[400], cmd[700], *t;
    long missing, n;
    BPTR l, old;
    size_t was;
    mon_history_rows = 40;
    strcpy(b, in("Rec.csv"));
    if (!begin(&c, b))
    {
        CHECK(0, "session");
        return;
    }
    wait_rows(16);
    t = text_of(b);
    was = t ? strlen(t) : 0;
    free(t);
    CHECK(was > 0, "the recording has begun");
    CHECK(!mon_session_export(b, err, sizeof(err)), "export into the recording is refused");
    CHECK(!mon_session_export(in("rEC.CSV"), err, sizeof(err)), "other letters");
    CHECK(!mon_session_export(in("sub//Rec.csv"), err, sizeof(err)), "through another drawer");
    if ((l = Lock((CONST_STRPTR)dir, SHARED_LOCK)))
    {
        AssignLock((CONST_STRPTR)"GITEST", l);
        CHECK(!mon_session_export("GITEST:rec.csv", err, sizeof(err)), "through an assign");
        CHECK(!save("GITEST:Rec.csv", "x"), "a report over the recording");
        AssignLock((CONST_STRPTR)"GITEST", BNULL);
    }
    if ((l = Lock((CONST_STRPTR)dir, SHARED_LOCK)))
    {
        old = CurrentDir(l);
        CHECK(!mon_session_export("Rec.csv", err, sizeof(err)), "a name in the current drawer");
        UnLock(CurrentDir(old));
    }
    CHECK(mon_unused_name(b, cmd, sizeof(cmd), err, sizeof(err)) && !strcasecmp(cmd, in("Rec-2.csv")), "a second recording gets a number");
    snprintf(cmd, sizeof(cmd), "\"%s\" MONITOR LATENCY QUIET DURATION=12 CSV=%s", c.prog, in("other.csv"));
    SystemTags((CONST_STRPTR)cmd, SYS_Asynch, TRUE, SYS_Input, (IPTR)Open((CONST_STRPTR)"NIL:", MODE_OLDFILE), SYS_Output,
               (IPTR)Open((CONST_STRPTR)"RAM:gitest-other.txt", MODE_NEWFILE), TAG_DONE);
    for (n = 0; n < 200 && !gi_exists(in("other.csv"), err, sizeof(err)); n++)
        Delay(5);
    CHECK(n < 200, "another GPUInfo has begun a recording");
    Delay(25);
    CHECK(!save(in("OTHER.csv"), "x"), "its file is refused");
    wait_rows(60);
    CHECK(mon.d.used == 40, "the history has gone round");
    CHECK(mon_session_export(in("exp.csv"), err, sizeof(err)), "export while recording");
    CHECK(mon_session_export(in("exp.csv"), err, sizeof(err)), "again over the last export");
    CHECK(mon_save_set(in("set"), NULL, 1, err, sizeof(err)), "a set while recording");
    set_time(5);
    wait_rows(mon.rows_seen + 4);
    set_time(-5);
    wait_rows(mon.rows_seen + 4);
    CHECK(has_event(MON_EV_CLOCK, "system time was changed by +5000 ms") == 1 &&
          has_event(MON_EV_CLOCK, "system time was changed by -5000 ms") == 1, "a changed system time is named as that");
    CHECK(!has_event(MON_EV_CLOCK, "is off by"), "and not as lost time");
    test_replace();
    finish();
    CHECK(!mon.csv_dropped && !mon.csv_error[0], "the recording is complete");
    n = compare(in("exp.csv"), b, &missing);
    printf("      %ld samples exported, %ld not in the recording\n", n, missing);
    CHECK(n == 40 && !missing, "the exported lines are the recorded ones");
    n = compare(in("set/monitor.csv"), b, &missing);
    CHECK(n == 40 && !missing, "in the set too");
    CHECK(!count(dir, ".tmp"), "no temporary file stays");
    CHECK(save(b, "free") && holds(b, "free"), "after the session the file may be replaced");
    for (n = 0; n < 200 && !save(in("other.csv"), "free"); n++)
        Delay(5);
    CHECK(n < 200, "and that of the other GPUInfo when it has ended");
    mon_session_free();
    DeleteFile((CONST_STRPTR)b);
    DeleteFile((CONST_STRPTR)in("other.csv"));
    DeleteFile((CONST_STRPTR)in("exp.csv"));
    DeleteFile((CONST_STRPTR)in("set/monitor.csv"));
    DeleteFile((CONST_STRPTR)in("set/summary.txt"));
    DeleteFile((CONST_STRPTR)in("set"));
}

/* GPUInfo with these arguments, not waited for; its text goes to out */
static void run(const char *prog, const char *args, const char *out)
{
    char cmd[700];
    snprintf(cmd, sizeof(cmd), "\"%s\" %s", prog, args);
    SystemTags((CONST_STRPTR)cmd, SYS_Asynch, TRUE, SYS_Input, (IPTR)Open((CONST_STRPTR)"NIL:", MODE_OLDFILE), SYS_Output,
               (IPTR)Open((CONST_STRPTR)out, MODE_NEWFILE), TAG_DONE);
}

static int times(const char *path, const char *what)
{
    char *t = text_of(path), *p;
    int n = 0;
    for (p = t; p && (p = strstr(p, what)); p++)
        n++;
    free(t);
    return n;
}

/* The recording is whole: one session's header, start and stop */
static int whole(const char *path)
{
    return times(path, "elapsed_ms") == 1 && times(path, "stopped") == 1 && times(path, "sample,") > 2;
}

#define TOGETHER 4
static void test_together(void)
{
    struct mon_config c;
    char name[400], set[300], args[500], what[80];
    int i, n, claimed;
    LONG rc;
    void *a, *b;
    a = mon_claim_name(in("c.csv"), name, sizeof(name), err, sizeof(err));
    CHECK(a && !strcasecmp(name, in("c.csv")), "a name is taken before the file exists");
    CHECK(!save(in("C.csv"), "x"), "a report does not take its place");
    b = mon_claim_name(in("sub//c.csv"), name, sizeof(name), err, sizeof(err));
    CHECK(b && strstr(name, "c-2.csv"), "the next recording gets a number");
    gi_recording_end(a);
    gi_recording_end(b);
    a = mon_claim_name(in("c.csv"), name, sizeof(name), err, sizeof(err));
    CHECK(a && !strcasecmp(name, in("c.csv")), "a name given back is free again");
    gi_recording_end(a);

    begin(&c, in("one.csv"));
    err[0] = 0;
    CHECK(mon.state != MON_ST_IDLE && !begin(&c, in("two.csv")) && gi_exists(in("two.csv"), err, sizeof(err)) == 0,
          "a second session in one program is refused");
    wait_rows(4);
    finish();
    CHECK(whole(in("one.csv")), "the first one is not disturbed");
    DeleteFile((CONST_STRPTR)in("one.csv"));

    for (i = 0; i < TOGETHER; i++)
    {
        snprintf(args, sizeof(args), "MONITOR LATENCY QUIET INTERVAL=250 DURATION=3 CSV=%s", in("same.csv"));
        run(c.prog, args, "NIL:");
        snprintf(args, sizeof(args), "MONITOR LATENCY QUIET INTERVAL=250 DURATION=3 SESSION=%s", in("ses"));
        run(c.prog, args, "NIL:");
    }
    Delay(250);
    for (i = 1; i <= TOGETHER; i++)
    {
        mon_name_numbered(in("same.csv"), i, name, sizeof(name));
        for (n = 0; n < 150 && !whole(name); n++)
            Delay(10);
        snprintf(what, sizeof(what), "CSV %d of %d started together is whole", i, TOGETHER);
        CHECK(whole(name), what);
        mon_name_numbered(in("ses"), i, set, sizeof(set));
        snprintf(name, sizeof(name), "%s/monitor.csv", set);
        for (n = 0; n < 150 && !whole(name); n++)
            Delay(10);
        snprintf(name, sizeof(name), "%s/summary.txt", set);
        for (n = 0; n < 50 && !times(name, "Largest"); n++)
            Delay(10);
        claimed = times(name, "Largest") > 0;
        snprintf(name, sizeof(name), "%s/monitor.csv", set);
        snprintf(what, sizeof(what), "session %d of %d started together is whole", i, TOGETHER);
        CHECK(whole(name) && claimed, what);
    }
    mon_name_numbered(in("same.csv"), i, name, sizeof(name));
    CHECK(!gi_exists(name, err, sizeof(err)), "and there is no other file");
    Delay(50);
    for (i = 1; i <= TOGETHER; i++)
    {
        static const char *const files[] = { "report.json", "report.txt", "monitor.csv", "summary.txt" };
        mon_name_numbered(in("same.csv"), i, name, sizeof(name));
        DeleteFile((CONST_STRPTR)name);
        mon_name_numbered(in("ses"), i, set, sizeof(set));
        for (n = 0; n < 4; n++)
        {
            snprintf(name, sizeof(name), "%s/%s", set, files[n]);
            DeleteFile((CONST_STRPTR)name);
        }
        DeleteFile((CONST_STRPTR)set);
    }

    snprintf(args, sizeof(args), "\"%s\" MONITOR QUIET DURATION=2 CSV=%s SESSION=%s", c.prog, in("both.csv"), in("both"));
    rc = SystemTags((CONST_STRPTR)args, TAG_DONE);
    CHECK(rc == RETURN_ERROR && !gi_exists(in("both.csv"), err, sizeof(err)) && !gi_exists(in("both"), err, sizeof(err)),
          "SESSION with CSV is refused and leaves nothing");
    mon_session_free();
}

/* Free memory after each of n sessions. The first ones may load things that
   stay (libraries, fonts, buffers), so the growth counts from the third. */
#define WARM 3
static long left_kb(void)
{
    Delay(50);                  /* processes that are ending */
    return (long)(AvailMem(MEMF_ANY) >> 10);
}

static void memory_result(long first, long last, int n, const char *what)
{
    char b[120];
    printf("      %ld KB less after %d than after %d\n", first - last, n, WARM);
    snprintf(b, sizeof(b), "%s: less than 4 KB each stays", what);
    CHECK(n <= WARM || first - last < 4 * (n - WARM), b);
}

static void test_sessions(int n)
{
    struct mon_config c;
    char *text;
    size_t len;
    int i, ok = 1, keep;
    long start = left_kb(), first = start, now = start;
    for (keep = 0; keep < 2; keep++)        /* 1: as the window does, freed only at the end */
    {
        for (i = 1; i <= n; i++)
        {
            ok &= begin(&c, in("s.csv"));
            wait_rows(6);
            ok &= mon_session_export(in("e.csv"), err, sizeof(err));
            finish();
            ok &= whole(in("s.csv")) && !mon.csv_dropped;
            text = mon_session_summary(&len);
            ok &= text != NULL;
            free(text);
            if (!keep)
                mon_session_free();
            DeleteFile((CONST_STRPTR)in("s.csv"));
            DeleteFile((CONST_STRPTR)in("e.csv"));
            now = left_kb();
            if (i == WARM)
                first = now;
            printf("      %s %2d: %ld KB free, %+ld\n", keep ? "kept" : "freed", i, now, now - start);
            fflush(stdout);
        }
        CHECK(ok, "every session ran and was recorded");
        memory_result(first, now, n, keep ? "sessions without freeing" : "sessions");
    }
    mon_session_free();
    printf("      %+ld KB at the end\n", left_kb() - start);
}

static void test_runs(int n)
{
    char prog[300], cmd[700];
    int i, ok = 1;
    long start = left_kb(), first = start, now = start;
    NameFromLock(GetProgramDir(), (STRPTR)prog, sizeof(prog));
    AddPart((STRPTR)prog, (CONST_STRPTR)"GPUInfo", sizeof(prog));
    snprintf(cmd, sizeof(cmd), "\"%s\" MONITOR QUIET INTERVAL=250 DURATION=2 CSV=%s", prog, in("r.csv"));
    for (i = 1; i <= n; i++)
    {
        ok &= SystemTags((CONST_STRPTR)cmd, TAG_DONE) == 0 && whole(in("r.csv"));
        DeleteFile((CONST_STRPTR)in("r.csv"));
        now = left_kb();
        if (i == WARM)
            first = now;
        printf("      run %2d: %ld KB free, %+ld\n", i, now, now - start);
        fflush(stdout);
    }
    CHECK(ok, "every run returned 0 and wrote its file");
    memory_result(first, now, n, "GPUInfo MONITOR");
}

/* The volume of d is filled; a save must fail and leave the old file */
static void test_full(const char *d)
{
    static char block[65536], *big;
    struct mon_config c;
    char f[300], old[300];
    BPTR fh;
    LONG step;
    long missing;
    snprintf(dir, sizeof(dir), "%s", d);
    snprintf(old, sizeof(old), "%s", in("old.csv"));
    snprintf(f, sizeof(f), "%s", in("filler.bin"));
    big = malloc(600000);
    memset(big, 'y', 599999);
    big[599999] = 0;
    CHECK(save(old, "keep me"), "a file on the volume");
    if (!begin(&c, in("rec.csv")))
    {
        CHECK(0, "session");
        return;
    }
    wait_rows(16);
    if ((fh = Open((CONST_STRPTR)f, MODE_NEWFILE)))
    {
        for (step = sizeof(block); step >= 512; step /= 2)
            while (Write(fh, block, step) == step)
                ;
        Close(fh);
    }
    CHECK(!save(old, big), "saving on the full volume fails");
    CHECK(holds(old, "keep me"), "the old file is unchanged");
    CHECK(!mon_session_export(old, err, sizeof(err)), "so does an export");
    CHECK(holds(old, "keep me") && !count(dir, ".tmp"), "unchanged, no temporary file");
    wait_rows(mon.rows_seen + 40);
    CHECK(mon.status[0], "the session says that it cannot write");
    printf("      %s\n", mon.status);
    DeleteFile((CONST_STRPTR)f);
    wait_rows(mon.rows_seen + 30);
    CHECK(mon_session_export(old, err, sizeof(err)), "export when there is room again");
    finish();
    CHECK(!mon.csv_dropped && !mon.csv_error[0], "the recording lost nothing");
    CHECK(compare(old, in("rec.csv"), &missing) > 80 && !missing, "export and recording agree");
    mon_session_free();
    DeleteFile((CONST_STRPTR)old);
    DeleteFile((CONST_STRPTR)in("rec.csv"));
    free(big);
}

static void test_long(long minutes)
{
    struct mon_config c;
    long m, missing, n;
    ULONG before = AvailMem(MEMF_ANY) >> 10;
    double gap = 0;
    if (!begin(&c, in("long.csv")))
    {
        CHECK(0, "session");
        return;
    }
    wait_rows(2);
    gap = (double)mon_uptime_us() / 1000 - seconds() * 1000;
    for (m = 5; m <= minutes; m += 5)
    {
        double t0, t1;
        wait_rows((unsigned long)m * 240);
        t0 = seconds();
        CHECK(mon_session_export(in("long-export.csv"), err, sizeof(err)), "export");
        t1 = seconds();
        printf("      minute %ld: %lu rows kept, %d readings, export %.0f ms, %ld KB less memory than before\n", m,
               mon.d.used, mon.d.nseries, (t1 - t0) * 1000, (long)before - (long)(AvailMem(MEMF_ANY) >> 10));
        printf("      timer.device against the processor's counter since the start: %+.0f ms\n",
               (double)mon_uptime_us() / 1000 - seconds() * 1000 - gap);
        fflush(stdout);
    }
    finish();
    n = compare(in("long-export.csv"), in("long.csv"), &missing);
    printf("      %ld samples exported, %ld not in the recording\n", n, missing);
    CHECK(n == (minutes > 60 ? mon_history_rows : n) && n > 0 && !missing, "the last export agrees with the recording");
    CHECK(!mon.csv_dropped && !mon.csv_error[0], "the recording is complete");
    has_event(MON_EV_CLOCK, "");
    mon_session_free();
    Delay(100);
    printf("      %ld KB less memory after the session\n", (long)before - (long)(AvailMem(MEMF_ANY) >> 10));
}

int main(void)
{
    IPTR a[5] = { 0, 0, 0, 0, 0 };
    struct RDArgs *rd = ReadArgs((CONST_STRPTR)"DIR/A,LONG/K/N,FULL/K,SESSIONS/K/N,RUNS/K/N", (APTR)a, NULL);
    BPTR l;
    if (!rd)
        return RETURN_FAIL;
    ((struct Process *)FindTask(NULL))->pr_WindowPtr = (APTR)-1;      /* errors, no requesters */
    if (a[2])
        test_full((const char *)a[2]);
    snprintf(dir, sizeof(dir), "%s", (const char *)a[0]);
    if ((l = CreateDir((CONST_STRPTR)dir)))
        UnLock(l);
    if (a[1] && *(LONG *)a[1] > 0)
        test_long(*(LONG *)a[1]);
    else if (a[3] || a[4])
    {
        if (a[3])
            test_sessions((int)*(LONG *)a[3]);
        if (a[4])
            test_runs((int)*(LONG *)a[4]);
        DeleteFile((CONST_STRPTR)dir);
    }
    else if (!a[2])
    {
        if ((l = CreateDir((CONST_STRPTR)in("sub"))))
            UnLock(l);
        test_together();
        test_recording();
        DeleteFile((CONST_STRPTR)in("sub"));
        DeleteFile((CONST_STRPTR)dir);
    }
    printf("%d checks, %d failures\n", checks, failures);
    FreeArgs(rd);
    return failures ? RETURN_ERROR : RETURN_OK;
}

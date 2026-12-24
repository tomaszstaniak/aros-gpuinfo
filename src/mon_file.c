/*
 * GPUInfo: the CSV file of a monitoring session.
 *
 * The session only copies text into memory. A process of its own writes it
 * every few seconds, so a slow or waiting disk never holds up a
 * measurement. The file is opened, extended and closed for each piece:
 * after a crash everything up to the last piece is in a properly closed
 * file. A piece that could not be written whole is cut off again and tried
 * later; what no longer fits into memory meanwhile is counted as lost.
 */
#include "mon_aros.h"
#include "gpuinfo.h"

#include <devices/timer.h>
#include <dos/dostags.h>

#include <stdio.h>
#include <string.h>

#define ROOM (256 * 1024)
#define EVERY_TICKS 3           /* seconds between pieces */

static struct
{
    struct SignalSemaphore sem;
    struct Task *parent, *task;
    ULONG done_sig, go_sig;
    volatile int quit;
    char path[300];
    char *text, *copy;
    size_t used;
    LONG good;                  /* bytes known to be in the file */
    volatile int failing;
    char err[200];
    void *announced;            /* keeps every GPUInfo from replacing the file */
} F;

static void set_error(LONG code, const char *what)
{
    char msg[96];
    if (!code)
        snprintf(msg, sizeof(msg), "not all could be written, the volume may be full");
    else if (!Fault(code, NULL, (STRPTR)msg, sizeof(msg)))
        snprintf(msg, sizeof(msg), "error %ld", (long)code);
    ObtainSemaphore(&F.sem);
    snprintf(F.err, sizeof(F.err), "%s %.90s: %.80s", what, F.path, msg);
    F.failing = 1;
    ReleaseSemaphore(&F.sem);
}

/* One piece: 1 written or nothing to write */
static int write_piece(void)
{
    size_t n;
    BPTR fh;
    LONG done;
    ObtainSemaphore(&F.sem);
    n = F.used;
    memcpy(F.copy, F.text, n);
    ReleaseSemaphore(&F.sem);
    if (!n)
        return 1;
    /* Not MODE_OLDFILE: that gives a shared lock, and the FAT file system of
       ABIv11 2026.09 writes only with an exclusive one */
    if (!(fh = Open((CONST_STRPTR)F.path, MODE_READWRITE)))
    {
        set_error(IoErr(), "Cannot open");
        return 0;
    }
    if (Seek(fh, F.good, OFFSET_BEGINNING) == -1)
    {
        set_error(IoErr(), "Cannot continue");
        Close(fh);
        return 0;
    }
    done = Write(fh, F.copy, (LONG)n);
    if (done != (LONG)n)
    {
        LONG code = IoErr();
        SetFileSize(fh, F.good, OFFSET_BEGINNING);
        Close(fh);
        set_error(code, "Cannot write");
        return 0;
    }
    if (!Close(fh))
    {
        set_error(IoErr(), "Cannot write");
        return 0;
    }
    ObtainSemaphore(&F.sem);
    F.good += (LONG)n;
    memmove(F.text, F.text + n, F.used - n);
    F.used -= n;
    F.failing = 0;
    ReleaseSemaphore(&F.sem);
    return 1;
}

static void file_process(void)
{
    BYTE sig = AllocSignal(-1);
    struct MsgPort *port = CreateMsgPort();
    struct timerequest *tr = port ? (struct timerequest *)CreateIORequest(port, sizeof(*tr)) : NULL;
    int timer = tr && !OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_VBLANK, (struct IORequest *)tr, 0);

    /* a full or missing volume is an error here, not a requester */
    ((struct Process *)FindTask(NULL))->pr_WindowPtr = (APTR)-1;
    F.go_sig = sig >= 0 ? 1UL << sig : SIGBREAKF_CTRL_F;
    F.task = FindTask(NULL);
    Signal(F.parent, F.done_sig);
    while (!F.quit)
    {
        if (timer)
        {
            tr->tr_node.io_Command = TR_ADDREQUEST;
            tr->tr_time.tv_secs = EVERY_TICKS;
            tr->tr_time.tv_micro = 0;
            SetSignal(0, 1UL << port->mp_SigBit);   /* an aborted request leaves it set */
            SendIO((struct IORequest *)tr);
            Wait(F.go_sig | (1UL << port->mp_SigBit));
            if (!CheckIO((struct IORequest *)tr))
                AbortIO((struct IORequest *)tr);
            WaitIO((struct IORequest *)tr);
        }
        else
            Wait(F.go_sig);
        write_piece();
    }
    write_piece();
    if (timer)
        CloseDevice((struct IORequest *)tr);
    if (tr)
        DeleteIORequest((struct IORequest *)tr);
    if (port)
        DeleteMsgPort(port);
    Forbid();
    Signal(F.parent, F.done_sig);
}

static void release(void)
{
    ULONG sig = F.done_sig;
    int b;
    gi_recording_end(F.announced);
    F.announced = NULL;
    if (F.text)
        FreeVec(F.text);
    if (F.copy)
        FreeVec(F.copy);
    F.text = F.copy = NULL;
    if (sig)
    {
        for (b = 0; !(sig & (1UL << b)); b++)
            ;
        FreeSignal(b);
    }
    F.done_sig = 0;
    F.parent = NULL;
}

int mon_file_start(const char *path, void *claim, char *err, size_t len)
{
    BPTR fh;
    BYTE sig;
    int taken;
    memset(&F, 0, sizeof(F));
    InitSemaphore(&F.sem);
    if (!claim && !(claim = gi_recording_begin(path, &taken, err, len)))
        return 0;
    F.announced = claim;
    if (strlen(path) >= sizeof(F.path))
    {
        release();
        snprintf(err, len, "the path of the CSV file is too long");
        return 0;
    }
    strcpy(F.path, path);
    if (!(fh = Open((CONST_STRPTR)path, MODE_NEWFILE)))
    {
        char msg[96];
        LONG code = IoErr();
        if (!Fault(code, NULL, (STRPTR)msg, sizeof(msg)))
            snprintf(msg, sizeof(msg), "error %ld", (long)code);
        release();
        snprintf(err, len, "cannot create %s: %s", path, msg);
        return 0;
    }
    Close(fh);
    F.text = AllocVec(ROOM, MEMF_ANY);
    F.copy = AllocVec(ROOM, MEMF_ANY);
    if (!F.text || !F.copy || (sig = AllocSignal(-1)) < 0)
    {
        release();
        snprintf(err, len, "not enough memory for the CSV file");
        return 0;
    }
    F.parent = FindTask(NULL);
    F.done_sig = 1UL << sig;
    SetSignal(0, F.done_sig);
    if (!CreateNewProcTags(NP_Entry, (IPTR)file_process, NP_Name, (IPTR)"GPUInfo CSV writer", NP_Priority, 0,
                           NP_StackSize, 65536, NP_Input, 0, NP_Output, 0, NP_CloseInput, FALSE, NP_CloseOutput, FALSE,
                           TAG_DONE))
    {
        release();
        snprintf(err, len, "the writing process could not be started");
        return 0;
    }
    Wait(F.done_sig);
    return 1;
}

int mon_file_put(const char *text, size_t len)
{
    int ok = 0, half = 0;
    if (!F.parent)
        return 1;
    ObtainSemaphore(&F.sem);
    if (F.used + len <= ROOM)
    {
        memcpy(F.text + F.used, text, len);
        F.used += len;
        ok = 1;
        half = F.used > ROOM / 4;
    }
    ReleaseSemaphore(&F.sem);
    if (half && !F.failing)
        mon_file_flush();
    return ok;
}

void mon_file_flush(void)
{
    if (F.parent)
        Signal(F.task, F.go_sig);
}

/* Returns the rows that did not get into the file */
unsigned long mon_file_stop(void)
{
    unsigned long left = 0;
    size_t i;
    if (!F.parent)
        return 0;
    SetSignal(0, F.done_sig);
    F.quit = 1;
    Signal(F.task, F.go_sig);
    Wait(F.done_sig);
    for (i = 0; i < F.used; i++)
        left += F.text[i] == '\n';
    release();
    return left;
}

int mon_file_error(char *buf, size_t len)
{
    int f;
    if (!F.path[0])
        return 0;
    ObtainSemaphore(&F.sem);
    f = F.failing;
    if (f)
        snprintf(buf, len, "%s", F.err);
    ReleaseSemaphore(&F.sem);
    return f;
}

/*
 * GPUInfoTestStall: makes delays of a known length, for test machines only.
 *
 *   GPUInfoTestStall DISABLE|FORBID|BUSY [MS=50] [EVERY=2000] [COUNT=5] [PRI=20]
 *   GPUInfoTestStall FILL=Volume:name [MS=8000]
 *
 * DISABLE  interrupts off for MS milliseconds: the timer itself answers late
 * FORBID   no task switches for MS: the timer answers, the tasks do not run
 * BUSY     a loop at priority PRI for MS: only tasks below PRI are held up
 * FILL     writes this file until the volume is full, deletes it after MS
 *
 * Not part of the GPUInfo package. x86_64, both ABIs; MIT licence.
 */
#include <exec/types.h>
#include <dos/dos.h>
#include <dos/dosextens.h>
#include <dos/rdargs.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include <stdio.h>

static unsigned long long tsc(void)
{
    unsigned int lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((unsigned long long)hi << 32) | lo;
}

int main(void)
{
    static const char template_[] = "DISABLE/S,FORBID/S,BUSY/S,MS/K/N,EVERY/K/N,COUNT/K/N,PRI/K/N,FILL/K";
    SIPTR a[8] = { 0 };
    struct RDArgs *rd = ReadArgs((CONST_STRPTR)template_, a, NULL);
    long ms = 50, every = 2000, count = 5, pri = 20, i;
    unsigned long long t0, per_ms;
    int kind;
    if (!rd)
    {
        PrintFault(IoErr(), (CONST_STRPTR)"GPUInfoTestStall");
        return RETURN_ERROR;
    }
    kind = a[0] ? 0 : a[1] ? 1 : a[2] ? 2 : -1;
    if (a[3]) ms = *(LONG *)a[3];
    if (a[4]) every = *(LONG *)a[4];
    if (a[5]) count = *(LONG *)a[5];
    if (a[6]) pri = *(LONG *)a[6];
    if (a[7])
    {
        static char block[65536];
        BPTR fh;
        long kb = 0, size = sizeof(block);
        ((struct Process *)FindTask(NULL))->pr_WindowPtr = (APTR)-1;
        if ((fh = Open((CONST_STRPTR)a[7], MODE_NEWFILE)))
        {
            for (; size >= 512; size /= 2)
                while (Write(fh, block, size) == size)
                    kb += size / 512;
            Close(fh);
            printf("full after %ld KB\n", kb / 2);
            fflush(stdout);
            Delay((a[3] ? ms : 8000) / 20);
            DeleteFile((CONST_STRPTR)a[7]);
            printf("deleted\n");
        }
        FreeArgs(rd);
        return RETURN_OK;
    }
    FreeArgs(rd);
    if (kind < 0 || ms < 1 || ms > 3000 || every < 20 || count < 1)
    {
        printf("GPUInfoTestStall DISABLE|FORBID|BUSY [MS=50] [EVERY=2000] [COUNT=5] [PRI=20]\n");
        return RETURN_ERROR;
    }
    t0 = tsc();
    Delay(25);
    per_ms = (tsc() - t0) / 500;
    for (i = 0; i < count; i++)
    {
        struct DateStamp ds;
        unsigned long long start, end;
        BYTE old = 0;
        DateStamp(&ds);
        if (kind == 0)
            Disable();
        else if (kind == 1)
            Forbid();
        else
            old = SetTaskPri(FindTask(NULL), (BYTE)pri);
        start = tsc();
        end = start + per_ms * ms;
        while (tsc() < end)
            ;
        end = tsc();
        if (kind == 0)
            Enable();
        else if (kind == 1)
            Permit();
        else
            SetTaskPri(FindTask(NULL), old);
        printf("%02ld:%02ld:%02ld.%02ld %s %ld ms\n", (long)ds.ds_Minute / 60, (long)ds.ds_Minute % 60,
               (long)ds.ds_Tick / 50, (long)ds.ds_Tick % 50 * 2, kind == 0 ? "disable" : kind == 1 ? "forbid" : "busy",
               (long)((end - start) / per_ms));
        fflush(stdout);
        if (SetSignal(0, 0) & SIGBREAKF_CTRL_C)
            break;
        Delay(every / 20);
    }
    return RETURN_OK;
}

/*
 * GPUInfo: the measuring task and its clock.
 *
 * The task asks timer.device for a wake-up at fixed moments and notes how
 * long after each moment it runs. The timer answers to a port with a
 * software interrupt, which notes when it sees the answer; so a delay has
 * two parts, up to that moment and from there to the task. The first grows
 * when interrupts are off, but also when timer.device or the software
 * interrupt itself is late; the second when another task runs or task
 * switching is forbidden, among others. Neither proves a cause.
 *
 * Time comes from the processor's counter. timer.device's own clock cannot
 * be used alone: on processors without a constant counter rate it adds up
 * a 16-bit hardware timer that wraps every 55 ms, so it loses time exactly
 * when interrupts are off for long. Of its two clocks the uptime is used:
 * the EClock is moved when somebody sets the system time.
 *
 * On a kernel for one processor the interrupt also sees whether a task was
 * running or the processor was idle (exec's ThisTask and its state); that
 * gives the processor load, which such a kernel does not measure itself.
 */
#include "mon_aros.h"

#include <devices/timer.h>
#include <exec/interrupts.h>
#include <dos/dostags.h>
#include <proto/timer.h>

#include <stdio.h>
#include <string.h>

struct mon_clock mon_clk;

/* ABIv11's headers name the field where exec keeps the running task only
   Private1; whether it holds the task is checked before it is used */
#ifdef GI_ABI_V11
#define RUNNING_TASK ((struct Task *)SysBase->Private1)
#else
#define RUNNING_TASK (SysBase->ThisTask)
#endif

/*** Clock ******************************************************************/

struct Device *TimerBase;
static struct timerequest *clkreq;
static struct MsgPort *clkport;
static ULONG eclock_rate;

static inline mon_ticks rdtsc(void)
{
    unsigned int lo, hi;
    __asm__ __volatile__("rdtsc" : "=a"(lo), "=d"(hi));
    return ((mon_ticks)hi << 32) | lo;
}

static inline void cpuid(unsigned int leaf, unsigned int *a, unsigned int *d)
{
    unsigned int b, c;
    __asm__ __volatile__("cpuid" : "=a"(*a), "=b"(b), "=c"(c), "=d"(*d) : "a"(leaf), "c"(0));
}

static mon_ticks eclock(void)
{
    struct EClockVal v;
    ReadEClock(&v);
    return ((mon_ticks)v.ev_hi << 32) | v.ev_lo;
}

mon_ticks mon_uptime_us(void)
{
    struct timeval tv;
    GetUpTime(&tv);
    return (mon_ticks)tv.tv_secs * 1000000 + tv.tv_micro;
}

mon_ticks mon_now(void)
{
    return mon_clk.tsc ? rdtsc() : mon_uptime_us();
}

mon_ticks mon_eclock_us(void)
{
    mon_ticks e = eclock();
    return e / eclock_rate * 1000000 + e % eclock_rate * 1000000 / eclock_rate;
}

/* Both clocks at one moment: the pair with the shortest time between */
static void both(mon_ticks *t, mon_ticks *e)
{
    mon_ticks best = ~0ULL;
    int i;
    for (i = 0; i < 9; i++)
    {
        mon_ticks a = rdtsc(), x = mon_uptime_us(), b = rdtsc();
        if (b - a < best)
        {
            best = b - a;
            *t = a + (b - a) / 2;
            *e = x;
        }
    }
}

static double rate_over(int ticks50)
{
    mon_ticks t0 = 0, t1 = 0, e0 = 0, e1 = 0;
    both(&t0, &e0);
    Delay(ticks50);
    both(&t1, &e1);
    if (e1 <= e0 || t1 <= t0)
        return 0;
    return (double)(t1 - t0) / (double)(e1 - e0);
}

int mon_clock_init(char *err, size_t len)
{
    unsigned int a = 0, d = 0;
    int i;
    if (TimerBase)
        return 1;
    if (!(clkport = CreateMsgPort()) ||
        !(clkreq = (struct timerequest *)CreateIORequest(clkport, sizeof(struct timerequest))) ||
        OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest *)clkreq, 0))
    {
        if (clkreq)
            DeleteIORequest((struct IORequest *)clkreq);
        if (clkport)
            DeleteMsgPort(clkport);
        clkreq = NULL;
        clkport = NULL;
        snprintf(err, len, "timer.device could not be opened");
        return 0;
    }
    TimerBase = clkreq->tr_node.io_Device;
    {
        struct EClockVal v;
        eclock_rate = ReadEClock(&v);
    }
    cpuid(0x80000000u, &a, &d);
    if (a >= 0x80000007u)
    {
        cpuid(0x80000007u, &a, &d);
        mon_clk.invariant = (d >> 8) & 1;
    }
    /* Two measurements must agree */
    for (i = 0; i < 3 && !mon_clk.tsc; i++)
    {
        double x = rate_over(5), y = rate_over(5);
        if (x > 1 && y > 1 && x / y < 1.005 && y / x < 1.005)
        {
            mon_clk.per_us = (x + y) / 2;
            mon_clk.tsc = 1;
        }
    }
    if (mon_clk.tsc)
        snprintf(mon_clk.text, sizeof(mon_clk.text), "processor counter, %.1f MHz%s", mon_clk.per_us,
                 mon_clk.invariant ? ", constant rate" : " (the processor does not promise a constant rate)");
    else
    {
        mon_clk.per_us = 1;
        snprintf(mon_clk.text, sizeof(mon_clk.text), "timer.device (long delays may be underestimated)");
    }
    return 1;
}

void mon_clock_exit(void)
{
    if (!TimerBase)
        return;
    CloseDevice((struct IORequest *)clkreq);
    DeleteIORequest((struct IORequest *)clkreq);
    DeleteMsgPort(clkport);
    clkreq = NULL;
    clkport = NULL;
    TimerBase = NULL;
    memset(&mon_clk, 0, sizeof(mon_clk));
}

/*** The task ***************************************************************/

static struct
{
    struct Task *parent, *task;
    ULONG done_sig, wake_sig, ctl_sig;
    volatile int quit, pause, ok;
    long period_ms;
    struct MsgPort port;            /* PA_SOFTINT */
    struct Interrupt irq;
    struct timerequest req;
    /* written by the software interrupt */
    volatile mon_ticks answered;
    volatile int busy;
    char name[MON_TASK_NAME];
    /* one writer (the task), one reader (the session) */
    struct mon_raw_wake ring[MON_DELAY_RING];
    volatile unsigned long wr, rd;
    volatile unsigned long lost;
    int state_valid;
} L;

static AROS_INTH1(timer_answer, APTR, data)
{
    AROS_INTFUNC_INIT
    (void)data;
    if (GetMsg(&L.port))
    {
        L.answered = mon_now();
        /* Between switching a task out and the next one in, ThisTask is
           still the old one, no longer in the state TS_RUN */
        /* A mainline system runs a task "CPU Idle" of priority -128 when it
           has nothing to do; other kernels stop without one */
        L.busy = !L.state_valid || !RUNNING_TASK ||
                 (RUNNING_TASK->tc_State == TS_RUN && RUNNING_TASK->tc_Node.ln_Pri > -128);
        L.name[0] = 0;
        if (L.state_valid && RUNNING_TASK)
        {
            const char *n = (const char *)RUNNING_TASK->tc_Node.ln_Name;
            int i = 0;
            if (!n || !*n)
                n = "?";
            for (; i < MON_TASK_NAME - 1 && n[i]; i++)
                L.name[i] = n[i];
            L.name[i] = 0;
        }
        Signal(L.task, L.wake_sig);
    }
    return FALSE;
    AROS_INTFUNC_EXIT
}

static void delay_task(void)
{
    BYTE wsig = AllocSignal(-1), csig = AllocSignal(-1);
    mon_ticks period = (mon_ticks)(L.period_ms * 1000 * mon_clk.per_us), next;
    int open = 0;

    L.task = FindTask(NULL);
    if (wsig >= 0 && csig >= 0)
    {
        L.wake_sig = 1UL << wsig;
        L.ctl_sig = 1UL << csig;
        memset(&L.port, 0, sizeof(L.port));
        memset(&L.irq, 0, sizeof(L.irq));
        L.irq.is_Node.ln_Type = NT_INTERRUPT;
        L.irq.is_Node.ln_Name = (char *)"GPUInfo monitoring";
        L.irq.is_Code = (VOID_FUNC)(APTR)timer_answer;
        L.port.mp_Node.ln_Type = NT_MSGPORT;
        L.port.mp_Flags = PA_SOFTINT;
        L.port.mp_SigTask = &L.irq;
        NEWLIST(&L.port.mp_MsgList);
        memset(&L.req, 0, sizeof(L.req));
        L.req.tr_node.io_Message.mn_ReplyPort = &L.port;
        L.req.tr_node.io_Message.mn_Length = sizeof(L.req);
        open = OpenDevice((CONST_STRPTR)TIMERNAME, UNIT_MICROHZ, (struct IORequest *)&L.req, 0) == 0;
        /* On a kernel for several processors ThisTask is not kept */
        L.state_valid = RUNNING_TASK == L.task;
    }
    L.ok = open;
    Forbid();
    Signal(L.parent, L.done_sig);
    if (!open)
        return;             /* Forbid ends with the task */
    Permit();

    next = mon_now() + period;
    while (!L.quit)
    {
        mon_ticks now = mon_now(), wait;
        struct mon_raw_wake w;
        ULONG us, got;

        if (L.pause)
        {
            Wait(L.ctl_sig);
            next = mon_now() + period;
            continue;
        }
        wait = next > now ? next - now : 0;
        us = (ULONG)(wait / mon_clk.per_us);
        L.req.tr_node.io_Command = TR_ADDREQUEST;
        L.req.tr_time.tv_secs = us / 1000000;
        L.req.tr_time.tv_micro = us % 1000000;
        SetSignal(0, L.wake_sig);
        SendIO((struct IORequest *)&L.req);
        got = Wait(L.wake_sig | L.ctl_sig);
        w.woke = mon_now();
        if (!(got & L.wake_sig))
        {
            /* asked to stop or pause: take the request back. The device
               answers an aborted request through the interrupt as well. */
            AbortIO((struct IORequest *)&L.req);
            Wait(L.wake_sig);
            continue;
        }
        w.due = next;
        w.timer = L.answered;
        w.busy = L.busy;
        memcpy(w.task, L.name, sizeof(w.task));
        w.missed = 0;
        next += period;
        if (next <= w.woke)
        {
            w.missed = (unsigned int)((w.woke - next) / period + 1);
            next += period * w.missed;
        }
        if (L.wr - L.rd < MON_DELAY_RING)
        {
            L.ring[L.wr % MON_DELAY_RING] = w;
            __asm__ __volatile__("" : : : "memory");
            L.wr++;
        }
        else
            L.lost++;
    }
    CloseDevice((struct IORequest *)&L.req);
    Forbid();
    Signal(L.parent, L.done_sig);
}

int mon_delay_start(long period_ms, char *err, size_t len)
{
    BYTE sig;
    memset(&L, 0, sizeof(L));
    if ((sig = AllocSignal(-1)) < 0)
    {
        snprintf(err, len, "no free signal");
        return 0;
    }
    L.parent = FindTask(NULL);
    L.done_sig = 1UL << sig;
    L.period_ms = period_ms;
    SetSignal(0, L.done_sig);
    if (!CreateNewProcTags(NP_Entry, (IPTR)delay_task, NP_Name, (IPTR)"GPUInfo delay measurement", NP_Priority,
                           MON_DELAY_PRI, NP_StackSize, 65536, NP_Input, 0, NP_Output, 0, NP_CloseInput, FALSE,
                           NP_CloseOutput, FALSE, TAG_DONE))
    {
        FreeSignal(sig);
        L.parent = NULL;
        snprintf(err, len, "the measuring task could not be started");
        return 0;
    }
    Wait(L.done_sig);
    if (!L.ok)
    {
        FreeSignal(sig);
        L.parent = NULL;
        snprintf(err, len, "the measuring task could not open timer.device");
        return 0;
    }
    return 1;
}

/* From the task that started it */
void mon_delay_stop(void)
{
    ULONG sig = L.done_sig;
    int b;
    if (!L.parent)
        return;
    SetSignal(0, sig);
    L.quit = 1;
    Signal(L.task, L.ctl_sig);
    Wait(sig);
    L.parent = NULL;
    for (b = 0; !(sig & (1UL << b)); b++)
        ;
    FreeSignal(b);
}

void mon_delay_pause(int on)
{
    if (!L.parent)
        return;
    L.pause = on;
    Signal(L.task, L.ctl_sig);
}

int mon_delay_get(struct mon_raw_wake *w)
{
    if (L.rd == L.wr)
        return 0;
    *w = L.ring[L.rd % MON_DELAY_RING];
    __asm__ __volatile__("" : : : "memory");
    L.rd++;
    return 1;
}

unsigned long mon_delay_lost(void)
{
    unsigned long n;
    Forbid();
    n = L.lost;
    L.lost = 0;
    Permit();
    return n;
}

int mon_delay_state_valid(void)
{
    return L.state_valid;
}

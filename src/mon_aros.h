/*
 * GPUInfo: live monitoring on AROS.
 *
 *   mon_delay.c    the measuring task: wakes from timer.device, notes how late
 *   mon_sources.c  the reading processes (GPUInfo started again), which hold
 *                  every call into a driver
 *   mon_engine.c   one row per step: takes what the others left, never waits
 *                  for a driver or a disk
 *   mon_file.c     the CSV file, written by a process of its own
 *   mon_shell.c    GPUInfo MONITOR
 *   mon_gui.c      the monitoring window
 */
#ifndef GPUINFO_MON_AROS_H
#define GPUINFO_MON_AROS_H

#include "platform.h"
#include "monitor.h"

typedef unsigned long long mon_ticks;

/*** The clock: the processor's counter, scaled with timer.device's EClock */
struct mon_clock
{
    int tsc;                /* 0: EClock itself */
    int invariant;          /* the processor promises a constant rate */
    double per_us;          /* ticks per microsecond */
    char text[120];
};
extern struct mon_clock mon_clk;
extern struct Device *TimerBase;                /* open between init and exit */
int mon_clock_init(char *err, size_t len);      /* takes about 0.2 s; again: nothing */
void mon_clock_exit(void);
mon_ticks mon_now(void);                        /* may be called from interrupts */
mon_ticks mon_uptime_us(void);                  /* timer.device's time since the start */
mon_ticks mon_eclock_us(void);                  /* its EClock, which follows the system time */

/*** The measuring task */
#define MON_DELAY_RING 4096
#define MON_DELAY_PRI  5
#define MON_PERIOD_MS  10
struct mon_raw_wake
{
    mon_ticks due, timer, woke;
    unsigned int missed;
    int busy;
    char task[MON_TASK_NAME];   /* running when the timer answered; "" unknown */
};
int  mon_delay_start(long period_ms, char *err, size_t len);
void mon_delay_stop(void);                      /* returns when the task has ended */
void mon_delay_pause(int on);
int  mon_delay_get(struct mon_raw_wake *w);     /* the oldest not taken yet; 0: none */
unsigned long mon_delay_lost(void);             /* dropped because nobody took them; resets */
int  mon_delay_state_valid(void);               /* the running task's state tells busy from idle here */

/*** Reading processes */
#define MON_SHARE_MAGIC 0x47504D31UL
#define MON_MAX_CHAN    64
#define MON_MAX_CARDS   8
enum { MON_KIND_CARD, MON_KIND_SENSORS, MON_KINDS };
enum { MON_CH_COUNTER = 1, MON_CH_RATE = 2 };   /* also / only its increase per second */

struct mon_chan
{
    char key[128], card[24], label[64], source[72], reason[120];
    int role, unit, flags, status;
    long long value, limit;
    mon_ticks at;
};

struct mon_share
{
    ULONG magic;
    struct mon_share *self;
    struct SignalSemaphore sem;                 /* held for copying only, never during a reading */
    int kind;
    struct Task *client;
    ULONG client_sig;
    struct Task *worker;                        /* NULL until it runs and after it has ended */
    ULONG worker_sig;
    volatile int quit, client_gone, worker_gone;
    volatile ULONG asked, answered;
    volatile mon_ticks started;                 /* of the reading under way */
    char busy_with[96];
    double read_ms;                             /* the last complete reading */
    double read_ms_max;
    int nchan;
    struct mon_chan chan[MON_MAX_CHAN];
    int ncards;
    struct { char addr[24]; char ids[24]; } cards[MON_MAX_CARDS];
    double per_us;                              /* the client's clock */
    int tsc;
};
/* The other side: GPUInfo MONWORKER=<address of the share> */
int mon_worker_main(const char *address);

/*** The CSV file */
/* Creates it; 0 and the reason on failure. claim: from mon_claim_name, or
   NULL to take the name here; it ends with the file or the failure */
int  mon_file_start(const char *path, void *claim, char *err, size_t len);
int  mon_file_put(const char *text, size_t len);                /* never waits; 0: no room, text dropped */
void mon_file_flush(void);
unsigned long mon_file_stop(void);              /* writes what is left, waits for the process; rows that did not get in */
int  mon_file_error(char *buf, size_t len);     /* 1 and the text while writing fails */

/*** The session */
enum { MON_ST_IDLE, MON_ST_STARTING, MON_ST_RUNNING, MON_ST_PAUSED, MON_ST_STOPPING };
struct mon_config
{
    long interval_ms, period_ms;
    int delay_only;                     /* no sensors, no driver is called */
    char card[24];                      /* "" = all */
    char csv[300];                      /* "" = none */
    void *claim;                        /* csv's, from mon_claim_name; mon_session_start takes it over */
    char prog[300];                     /* this program's file */
};
struct mon_session
{
    struct SignalSemaphore sem;         /* protects d; readers share it and copy */
    struct mon_data d;
    struct mon_config cfg;
    struct mon_wallclock wall;
    volatile int state;
    volatile unsigned long rows_seen;
    unsigned long csv_dropped;
    char csv_error[200];                /* why the file is incomplete */
    char cpu_source[96];
    char status[200];                   /* for the user, "" when all is well */
    double read_ms[MON_KINDS];
    int every[MON_KINDS];
    int ncards;
    struct { char addr[24]; char ids[24]; } cards[MON_MAX_CARDS];
    char hotkey[40];                    /* "" when it could not be installed */
};
extern struct mon_session mon;
extern long mon_history_rows;

int  mon_session_start(const struct mon_config *cfg, struct Task *client, ULONG client_sig, char *err, size_t len);
void mon_session_pause(int on);
void mon_session_reset(void);
void mon_session_mark(const char *text);
void mon_session_interval(long ms);
void mon_session_ask_stop(void);        /* returns at once; the state goes to IDLE */
void mon_session_wait(void);            /* until it is IDLE */
void mon_session_free(void);            /* the history too; ends a session first */
char *mon_session_summary(size_t *len);
/* The history in memory as CSV, from a copy made at once; also while a session runs */
int  mon_session_export(const char *path, char *err, size_t len);
/* path, or path with -2, -3... before the suffix when it exists. 0: err says why there is none */
int  mon_unused_name(const char *path, char *buf, size_t len, char *err, size_t errlen);

/* The same for a new recording: the name is taken at once, so that no other
   GPUInfo gets it. NULL: err says why; else for mon_config.claim */
void *mon_claim_name(const char *path, char *buf, size_t len, char *err, size_t errlen);
/* A new drawer, numbered in the same way; it is made here. 0: err */
int  mon_new_drawer(const char *path, char *buf, size_t len, char *err, size_t errlen);

/* drawer/report.json, report.txt, monitor.csv, summary.txt */
#include "json.h"
int mon_save_set(const char *drawer, const gj *report, int with_csv, char *err, size_t len);

struct mon_shell_args
{
    long interval, duration;
    int latency, quiet;
    const char *csv, *session, *adapter;
};
int mon_shell(const struct mon_shell_args *a);

#endif

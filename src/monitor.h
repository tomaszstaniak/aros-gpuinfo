/*
 * GPUInfo: live monitoring, the parts that know nothing about AROS.
 *
 * A session has one time axis: milliseconds since its start, from one
 * clock. Every source adds series; every sampling step adds one row with a
 * value (or a gap) for each series. Sources, history, drawing and the CSV
 * writer only meet here, so a new source needs no change in the others.
 */
#ifndef GPUINFO_MONITOR_H
#define GPUINFO_MONITOR_H

#include <stddef.h>

#define MON_MAX_SERIES   96
#define MON_MAX_EVENTS   512
#define MON_TOP_DELAYS   32
#define MON_HISTORY_MS   3600000L       /* the longest range shown */
#define MON_THRESHOLDS   6

extern const int mon_threshold_ms[MON_THRESHOLDS];     /* 10 20 50 100 250 500 */
extern const long mon_intervals[];                     /* ms, 0 ends the list */
int mon_interval_valid(long ms);

/* Units; the first ones are telemetry.hidd's codes */
enum
{
    MON_U_RAW = 2, MON_U_PERCENT = 3, MON_U_RPM = 4, MON_U_CELSIUS = 5, MON_U_VOLTS = 6, MON_U_AMPS = 7, MON_U_WATTS = 8,
    MON_U_MILLI = 9 - 5,                /* distance of the milli units */
    MON_U_BYTES = 100, MON_U_MS, MON_U_PER_S, MON_U_HZ, MON_U_PCIE_GEN, MON_U_LANES
};

/* Where a series comes from */
enum { MON_SRC_DELAY, MON_SRC_SYSTEM, MON_SRC_CARD, MON_SRC_SENSOR, MON_SRC_COUNT };

/* What a series is, for its place in the window */
enum
{
    MON_R_NONE, MON_R_TEMP, MON_R_POWER, MON_R_VOLT, MON_R_FAN_RPM, MON_R_FAN_DUTY, MON_R_VRAM_USED, MON_R_VRAM_FREE,
    MON_R_VRAM_PCT, MON_R_PCIE_GEN, MON_R_PCIE_WIDTH, MON_R_VBLANK, MON_R_MEMCLOCK, MON_R_GPUCLOCK, MON_R_GPULOAD,
    MON_R_COUNTER, MON_R_RATE, MON_R_CPU, MON_R_MEMFREE, MON_R_DISPATCH, MON_R_DELAY_MAX, MON_R_DELAY_AVG,
    MON_R_DELAY_P95, MON_R_DELAY_P99, MON_R_TIMER_MAX
};

enum
{
    MON_WAITING,        /* no reading yet */
    MON_OK,
    MON_STALE,          /* the source has not answered in time */
    MON_LOST,           /* the source is gone */
    MON_UNAVAILABLE     /* cannot be read here; reason says why */
};
const char *mon_status_name(int status);
#define MON_ROW_FRESH  0x40     /* read since the row before */
#define MON_ROW_ABSENT 0x80     /* the series did not exist yet */

struct mon_series
{
    char key[128];              /* the same for the same thing in every reading */
    char card[24];              /* PCI address, "" for the system, "?" when no card was declared */
    char label[64];
    char source[72];
    char reason[120];           /* for every status but MON_OK */
    int  src, role, unit, status;
    double cur, min, max, sum;
    unsigned long count;        /* readings in the statistics */
    double last_ok_ms;          /* time of the last good reading, < 0: none */
    double limit;               /* as given by the driver, < 0: none */
    double hold_ms;             /* a reading stands for this long in the graphs */
    int  fresh;                 /* read since the last row */
    double *hist;               /* rows values, NaN for a gap; owned by the caller */
    unsigned char *state;       /* rows of them: status, MON_ROW_FRESH; owned by the caller */
};

enum
{
    MON_EV_DELAY, MON_EV_MARK, MON_EV_START, MON_EV_PAUSE, MON_EV_RESUME, MON_EV_RESET, MON_EV_STOP, MON_EV_LOST,
    MON_EV_BACK, MON_EV_STALE, MON_EV_NEW, MON_EV_CLOCK, MON_EV_FILE, MON_EV_INTERVAL
};
const char *mon_event_name(int type);

struct mon_event
{
    double t_ms;
    int type;
    double value, part;         /* delay in ms and the part until the timer's answer was seen */
    char text[96];
};

/* Distribution with a fixed size: 32 steps per octave from 1 us, so a
   percentile is right to about 3 % however long the session is */
#define MON_HIST_SUB  32
#define MON_HIST_OCT  27
struct mon_dist
{
    unsigned int n[MON_HIST_OCT * MON_HIST_SUB];
    unsigned long count;
    double sum, max;            /* us */
};
void mon_dist_reset(struct mon_dist *d);
void mon_dist_add(struct mon_dist *d, double us);
double mon_dist_percentile(const struct mon_dist *d, double pct);     /* us; < 0 without samples */

/* One wake-up of the measuring task, times in us since the session start */
struct mon_wake
{
    double due, timer, woke, prev;  /* planned, answered by the timer, running; prev: the wake-up before */
    int busy;                       /* a task was running when the timer answered */
    const char *task;               /* its name; NULL when the system does not tell */
    unsigned long missed;           /* periods that passed while it was late */
};

struct mon_delay_stats
{
    struct mon_dist dist;           /* whole delay */
    double timer_max;               /* us, part up to the timer's answer */
    unsigned long over[MON_THRESHOLDS];
    unsigned long missed, lost;     /* lost: samples dropped in the program itself */
    struct mon_event top[MON_TOP_DELAYS];   /* largest first */
    int ntop;
};

/* What a row needs from the wake-ups since the last one */
struct mon_delay_row
{
    unsigned long n, over[MON_THRESHOLDS], missed;
    double sum, max, timer_max;     /* us */
    double busy_us, span_us;
    float *us;                      /* delays of this row, for its percentiles */
    unsigned long cap;
};

/* The delays of one row as the CSV file shows them */
struct mon_delay_kept
{
    float avg, p95, p99, max, timer_max;    /* us */
    unsigned short n, missed, over[MON_THRESHOLDS];     /* 65535: that many or more */
    unsigned char gap;          /* no row of readings, only a break in the graphs */
};

/* Which task was seen at the wake-ups; samples, not processor time */
#define MON_MAX_TASKS 64
#define MON_TASK_NAME 32
struct mon_tasks
{
    struct { char name[MON_TASK_NAME]; unsigned long n; } t[MON_MAX_TASKS];
    int nt;
    unsigned long total, idle, other;   /* other: no room for more names */
};

struct mon_data
{
    int nseries;
    struct mon_series *s;           /* MON_MAX_SERIES of them */
    double *t;                      /* ms, rows of them */
    struct mon_delay_kept *kept;    /* rows of them */
    struct mon_delay_kept row;      /* goes into the next row */
    unsigned long rows, head, used; /* ring: head is the next row to write */
    unsigned long total_rows;
    struct mon_event *ev;           /* MON_MAX_EVENTS, ring */
    unsigned long ev_total;
    struct mon_delay_stats delay;
    struct mon_tasks tasks;
    double now_ms, stats_since_ms;
};

void mon_reset_stats(struct mon_data *d);       /* min, max, average, delays; the history stays */
int  mon_find(const struct mon_data *d, const char *key);
/* A series with this key, added when new (-1: no room). The caller gives it
   its history column. */
int  mon_series(struct mon_data *d, const char *key, const char *card, const char *label, const char *source, int src,
                int role, int unit);
void mon_value(struct mon_series *s, double v, double t_ms);
void mon_no_value(struct mon_series *s, int status, const char *reason);
void mon_row(struct mon_data *d, double t_ms);
/* A gap in every series: the time a pause or a long stop took */
void mon_row_gap(struct mon_data *d, double t_ms);
void mon_event_add(struct mon_data *d, double t_ms, int type, double value, double part, const char *text);
const struct mon_event *mon_event_at(const struct mon_data *d, unsigned long index);  /* 0: oldest kept */
unsigned long mon_event_count(const struct mon_data *d);

void mon_delay_row_reset(struct mon_delay_row *r);
void mon_delay_add(struct mon_data *d, struct mon_delay_row *r, const struct mon_wake *w);
void mon_delay_keep(struct mon_delay_row *r, struct mon_delay_kept *k);
/* The task with the rank-th most samples (0: most), or -1 */
int mon_task_rank(const struct mon_data *d, int rank);
double mon_delay_row_percentile(struct mon_delay_row *r, double pct);  /* us; sorts */

/* Graph columns: for each of width pixels of [t0, t1) the smallest and the
   largest value of the rows in it, so a single high reading stays visible
   however many rows a pixel stands for. have: 0 no reading, 1 reading,
   2 the value of an earlier row still stands. Returns the columns filled. */
int mon_columns(const struct mon_data *d, int series, double t0, double t1, int width, float *lo, float *hi,
                unsigned char *have);
/* The row nearest to t_ms, or -1 */
long mon_row_at(const struct mon_data *d, double t_ms);
double mon_row_time(const struct mon_data *d, long index);          /* 0: oldest kept */
double mon_row_value(const struct mon_data *d, int series, long index);
/* A rounded scale for values lo..hi */
void mon_scale(int unit, double lo, double hi, double *from, double *to);

/* Naming and grouping of telemetry entries */
int  mon_role_of(const char *hwname, const char *entry, int unit);
void mon_label_of(int role, const char *hwname, const char *entry, char *buf, size_t len);
int  mon_counter_kind(const char *entry);   /* VirGL counters: 1 grows (an increase per second makes sense), 0 not */

void mon_format(char *buf, size_t len, int unit, double v);         /* "54.0 C", "1.21 GiB", "Gen3" */
const char *mon_unit_text(int unit);                                /* for column titles: "C", "bytes" */
void mon_format_span(char *buf, size_t len, double ms);             /* "1:02:03" */
int  mon_read_every(long interval_ms, double read_ms);              /* steps between readings of a source this slow */

/* CSV: every row has the same columns. The series are fixed when the
   header is written. */
struct mon_csv
{
    int col[MON_MAX_SERIES];
    int ncol;
};
struct mon_wallclock
{
    long days, ms;              /* days since 1 Jan 1978 and ms of the day at the session start */
};
void mon_clock_text(const struct mon_wallclock *w, double t_ms, char *buf, size_t len);  /* 2026-12-22 12:32:15.340 */
int mon_csv_header(struct mon_csv *c, const struct mon_data *d, const char *card, char *buf, size_t len);
int mon_csv_row(const struct mon_csv *c, const struct mon_data *d, const struct mon_wallclock *w, const char *card,
                double t_ms, const struct mon_delay_kept *r, char *buf, size_t len);
int mon_csv_event(const struct mon_csv *c, const struct mon_data *d, const struct mon_wallclock *w, const char *card,
                  const struct mon_event *e, char *buf, size_t len);

/* The whole history as CSV, the same lines a recording has. d is a copy that
   nobody else changes; the present values in its series are overwritten.
   put returns 0 to stop. buf has room for one line. */
typedef int (*mon_put)(void *user, const char *text, size_t len);
int mon_csv_history(struct mon_data *d, const struct mon_wallclock *w, const char *card, mon_put put, void *user,
                    char *buf, size_t len);

/* Name number n for a new file: path itself, then path-2.csv, path-3.csv.
   0 when it does not fit or path names no file */
int mon_name_numbered(const char *path, int n, char *buf, size_t len);

/* The session in words; malloc'd */
struct mon_session_info
{
    struct mon_wallclock wall;
    long interval_ms, period_ms;
    const char *card, *clock, *cpu_source, *csv, *version, *target, *notes;
    int priority;
    unsigned long csv_dropped;
    const char *csv_error;
};
char *mon_summary(const struct mon_data *d, const struct mon_session_info *i, size_t *len);

#endif

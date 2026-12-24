# Monitoring format

## CSV file

Comma-separated, CR LF line ends, a point as the decimal sign, text in double
quotes. The first line names the columns. Every line has the same number of
fields. Lines come in two kinds, told apart by `record`:

- `sample`: one reading of everything,
- `event`: something that happened between readings; the reading columns are
  empty.

| Column | What |
|---|---|
| `record` | `sample` or `event` |
| `time` | local date and time with milliseconds. It is the clock at the start of the session plus the elapsed time, so a change of the system clock during the session does not show in it |
| `elapsed_ms` | time since the session began, from a clock that only moves forward |
| `card` | PCI address chosen with ADAPTER or in the window, or `all` |
| `delay_samples` | wake-ups measured since the last sample |
| `delay_avg_ms`, `delay_p95_ms`, `delay_p99_ms`, `delay_max_ms` | wake-up delay of those |
| `delay_timer_part_max_ms` | largest time from the planned moment until GPUInfo saw the timer's answer |
| `delays_over_10_ms` ... `delays_over_500_ms` | how many delays were longer |
| `missed_periods` | 10 ms periods in which the measuring task could not run |
| readings | one column each, `"[card address] name [unit]"`; `unassigned` stands for a sensor that names no card |
| `other` | readings that appeared after the file was begun, as `name [unit]=value; ...` |
| `not_ok` | readings without a value now, as `name=status; ...` |
| `event` | kind of event |
| `event_value_ms`, `event_timer_part_ms` | length of a delay and its timer part |
| `note` | text of a mark, name of the reading, or the task seen at the timer's answer |

An empty reading field means there is no new value in this sample. It is never
written as 0. `not_ok` says why when something is wrong:

| Status | Meaning |
|---|---|
| `waiting` | no answer yet |
| `stale` | the source has stopped answering |
| `lost` | the object that gave the reading is gone |
| `unavailable` | nothing gives this reading |

A source that takes long to answer is read less often than the interval; the
samples between its readings have an empty field and no entry in `not_ok`.
Readings that are not available at the start have no column; the summary lists
them with the reason.

Events: `delay` (20 ms or longer), `mark`, `start`, `pause`, `resume`, `reset`, `stop`, `lost`
and `back` (a reading went away or returned), `stale`, `new` (a reading
appeared), `clock` (see below),
`file` (writing works again after an error), `interval`.

`clock` events compare timer.device with the processor's counter from one
sample to the next. "the system time was changed by" means that somebody set
the system time, for example AROSTCP's timesyncd, which does it once an hour by
default. "timer.device's clock is off by" means that timer.device lost or gained
time, for example while interrupts were off for longer than its hardware counter
runs. `elapsed_ms` is not affected by either. Steps below 40 ms between two
samples are not reported.

Rows are written every 3 seconds. A piece that cannot be written stays in
memory (up to 256 KB) and is tried again. The file's length is only ever a
whole number of pieces.

## Wake-up delay

A task of priority 5 asks timer.device for a wake-up every 10 ms. The delay is
the time from the planned moment until the task runs. The moment at which the
timer request was answered is taken in a software interrupt and splits the
delay. The part before it (timer part) contains everything up to that software
interrupt: interrupts that were off, a late timer.device and a late software
interrupt look the same. The part after it is the time until the task got the
processor. The name of the current task is taken in the same software interrupt.
It is a sample of one moment and does not show what caused the delay.

The delay is not an interrupt or driver latency. A delay cannot be shorter than
the timer's own resolution: with the 1 ms tick of the QEMU machines used for
testing, an idle system gives 0.8 to 1 ms on average and 1.6 to 1.8 ms at the
99th percentile, on both ABIs.

## Saving the history

"Save CSV..." writes the history in memory: up to 60 minutes of samples and the
last 512 events. The lines are the same as in a file recorded at the time, with
these differences: every reading has a column of its own, also one that appeared
later, so `other` is empty; events older than the last 512 are missing; delay
counts above 65535 per sample are written as 65535.

The file is made from a copy of the history taken in one step, so a running
session does not change it. History and copy need for each sample 48 bytes and 9
for each reading: with 20 readings at 250 ms, 3.3 MB each for a full hour. The
copy is freed after saving.

All files are written as `gpuinfo-new-<n>.tmp` in the same drawer first. The old
file is renamed to `gpuinfo-old-<n>.tmp` for the moment of the exchange and
deleted last. A file into which any running GPUInfo records is not replaced: each
recording is announced as a public message port named `GPUInfo recording <n>`
(at most 8 at a time). The port is there before the file is created, so copies of
GPUInfo that start together get different names.

## Session drawer

`SESSION=drawer` and "Save set..." write `report.json` and `report.txt` (the
passive report), `monitor.csv` and `summary.txt` (minimum, average, maximum
and source of every reading, delay statistics, the largest delays, events,
readings that were not available and why). The drawer is always a new one. It has
its own recording, so `SESSION` and `CSV` cannot be given together (return code 10,
nothing is written).

## A driver that does not answer

The columns of a CSV file are fixed after the first reading. GPUInfo waits up to
3 seconds for it. A source that has not answered by then has the state "no answer",
and the usual readings of a card (temperature, power, voltage, fan) still get
columns, which stay empty until it answers. Other readings that appear later go to
the column `other`.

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
| `delay_timer_part_max_ms` | largest time from the planned moment to the timer's answer |
| `delays_over_10_ms` ... `delays_over_500_ms` | how many delays were longer |
| `missed_periods` | 10 ms periods in which the measuring task could not run |
| readings | one column each, `"[card address] name [unit]"`; `unassigned` stands for a sensor that names no card |
| `other` | readings that appeared after the file was begun, as `name [unit]=value; ...` |
| `not_ok` | readings without a value now, as `name=status; ...` |
| `event` | kind of event |
| `event_value_ms`, `event_timer_part_ms` | length of a delay and its timer part |
| `note` | text of a mark, name of the reading, or the task that was running |

An empty reading field means there is no new value in this sample. It is never
written as 0. `not_ok` says why when something is wrong:

| Status | Meaning |
|---|---|
| `waiting` | no answer yet |
| `stale` | the source has stopped answering |
| `lost` | the object that gave the reading is gone |

A source that takes long to answer is read less often than the interval; the
samples between its readings have an empty field and no entry in `not_ok`.
Readings that are not available at the start have no column; the summary lists
them with the reason.

Events: `delay` (20 ms or longer), `mark`, `start`, `pause`, `resume`, `reset`, `stop`, `lost`
and `back` (a reading went away or returned), `stale`, `new` (a reading
appeared), `clock` (timer.device's clock and the processor counter moved apart),
`file` (writing works again after an error), `interval`.

Rows are written every 3 seconds. A piece that cannot be written stays in
memory (up to 256 KB) and is tried again. The file's length is only ever a
whole number of pieces.

## Wake-up delay

A task of priority 5 asks timer.device for a wake-up every 10 ms. The delay is
the time from the planned moment until the task runs. The moment at which the
timer request was answered is taken in a software interrupt and splits the
delay: the part before it (timer part) grows when interrupts are off or late,
the part after it when another task keeps the processor. The name of the task
running at the answer is taken at the same moment.

The delay is not an interrupt or driver latency. A delay cannot be shorter than
the timer's own resolution: with the 1 ms tick of the QEMU machines used for
testing, an idle system gives 0.8 to 1 ms on average and 1.6 to 1.8 ms at the
99th percentile, on both ABIs.

## Session drawer

`SESSION=drawer` and "Save set..." write `report.json` and `report.txt` (the
passive report), `monitor.csv` and `summary.txt` (minimum, average, maximum
and source of every reading, delay statistics, the largest delays, events,
readings that were not available and why).

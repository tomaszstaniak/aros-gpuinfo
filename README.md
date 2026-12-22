# GPUInfo

GPUInfo shows the graphics hardware of an AROS system and how the system
uses it: each graphics card with its PCI IDs, board maker, PCI Express link
(for example `PCIe Gen3 x16 @ PCIe Gen2 x8`), MSI and MSI-X, BARs and
Resizable BAR, the driver and its version, video memory, the display modes
with their timing and refresh rate, sensors (temperature, fan, voltage,
power) where a driver offers them, and manufacturer specifications from a
local data file, marked as reference values.

It checks values that depend on each other: the refresh rate from the pixel
clock and totals against the rate the display counts, DisplayInfo.PixelSpeed,
power readings against their limits, the link against the card's and the
port's capabilities, and screen rows against width and pixel format. A
result 1000 times off is reported as a likely unit error, with the values
the driver gave, which are never changed.

For problem reports it also collects the graphics libraries in memory and
on disk, the variables that choose a renderer, and what the last OpenGL
program got from VirGL. It is meant for the moment something looks wrong: broken colours, stripes, a
black window, an OpenGL program that falls back to software. It collects
without opening OpenGL, changes nothing in the system, and saves the report
as text and as JSON. A separate render test checks the renderer and the way a
picture reaches the screen, and two reports can be compared to see what
changed between a good and a bad run.

The OpenGL diagnostics window runs the render test with scan-out on (3 or 2
buffers) and off, shows the results side by side with what they mean, and
starts a chosen program with one of those settings. The setting is made for
that one process only; ENV: and ENVARC: stay as they are.

The monitoring window reads temperature, power, voltage, fan, video memory,
the PCI Express link, processor load and free memory over time and draws them
on one time axis. It also measures how late a task wakes up, which shows when
the whole system stops for a moment, for how long, and which task was running.
Sessions go into a CSV file while they run, also during a full-screen game.

## Download

Archives are on the [releases page](https://github.com/tomaszstaniak/aros-gpuinfo/releases):

- `GPUInfo-<version>-r<N>-aros-x86_64-abiv1-pc.zip` for AROS x86_64 ABIv1
  (mainline nightlies of 2026-11-24 or later),
- `GPUInfo-<version>-r<N>-aros-x86_64-abiv11-pc.zip` for AROS x86_64 ABIv11
  distributions.

Unpack the archive anywhere; the `GPUInfo` drawer holds the program, its
render test, the reference data and a ReadMe. Nothing is installed into the
system.

## Use

From Workbench, double-click GPUInfo. The window opens on the graphics
card (one entry per card), with Diagnostics, PCI and bus, Drivers,
Displays and Sensors next to it; the sensors can be read again every two
seconds; Notes adds the program, symptom and steps; Save writes text and
JSON; the Project menu opens a saved report or compares it with the one
shown.

From a Shell:

```
GPUInfo                                text report
GPUInfo CARD                           graphics cards and warnings only
GPUInfo JSON REPORT=RAM:gpu.json       JSON report to a file
GPUInfo SENSORS REPORT=RAM:s.json      the sensors only
GPUInfo APP=Program SYMPTOM="what is wrong" STEPS="how" WINDOW
GPUInfo PROBE JSON REPORT=RAM:gpu.json passive report saved, then the render test
GPUInfo ALLMODES REPORT=RAM:gpu.txt    render test in the current settings, then scan-out 3, 2, off
GPUInfo MONITOR INTERVAL=500 DURATION=300 CSV=Work:gpu.csv
GPUInfo MONITOR LATENCY CSV=RAM:latency.csv
GPUInfo START=SYS:Games/Quake/Quake SCANOUT=OFF
GPUInfo COMPARE=good.json WITH=bad.json
```

The package ReadMe (`packaging/ReadMe`) describes every option for users.

## Targets

AROS x86_64 ABIv1 (mainline) and AROS x86_64 ABIv11. Each target is built
with its own compiler and SDK; see [development](docs/development.md).

## Report format

The JSON report has `"schema": "gpuinfo-report"` and a `schema_version`.
Every measured value keeps the number the system gave, with its unit and
source; a value that could not be read has a status and a reason instead.
Sensors are tied to a card only through relations their providers declare
(AROS hiddclass 1.3 and later), never by name or order. See
[report format](docs/report-format.md) and, for monitoring sessions,
[CSV format](docs/monitoring-format.md).

## Licence

MIT, see [LICENSE](LICENSE). `src/compat/abiv11/include` holds AROS headers
under the AROS Public License.

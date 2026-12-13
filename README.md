# GPUInfo

GPUInfo collects a diagnostic report about the graphics side of an AROS
system: the graphics cards on the PCI bus, the graphics drivers and the
displays they drive, every open public screen with its mode and pixel layout,
sensors (temperature, fan, voltage, power) where a driver offers them, the
graphics libraries in memory and on disk, the variables that choose a
renderer, and what the last OpenGL program got from VirGL.

It is meant for the moment something looks wrong: broken colours, stripes, a
black window, an OpenGL program that falls back to software. It collects
without opening OpenGL, changes nothing in the system, and saves the report
as text and as JSON. A separate render test checks the renderer and the way a
picture reaches the screen, and two reports can be compared to see what
changed between a good and a bad run.

The OpenGL diagnostics window runs the render test with scan-out on (3 or 2
buffers) and off, shows the results side by side with what they mean, and
starts a chosen program with one of those settings. The setting is made for
that one process only; ENV: and ENVARC: stay as they are.

## Use

From Workbench, double-click GPUInfo. The window shows the report in
sections; Notes adds the program, symptom and steps; Save writes text and
JSON; the Project menu opens a saved report or compares it with the one
shown.

From a Shell:

```
GPUInfo                                text report
GPUInfo JSON REPORT=RAM:gpu.json       JSON report to a file
GPUInfo APP=Program SYMPTOM="what is wrong" STEPS="how" WINDOW
GPUInfo PROBE JSON REPORT=RAM:gpu.json passive report saved, then the render test
GPUInfo ALLMODES REPORT=RAM:gpu.txt    render test in the current settings, then scan-out 3, 2, off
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
[report format](docs/report-format.md).

## Licence

MIT, see [LICENSE](LICENSE). `src/compat/abiv11/include` holds AROS headers
under the AROS Public License, and the icon comes from the AROS distribution
(see `packaging/assets/README.md`).

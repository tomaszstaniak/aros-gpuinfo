# Development

## Layout

| Path | What |
|---|---|
| `src/json.c` | the report tree, its writer and parser |
| `src/collect*.c` | the passive collection (AROS only) |
| `src/analysis.c` | summary and warnings, from the report alone |
| `src/view.c`, `src/textreport.c` | rows for the window and the text report |
| `src/compare.c` | comparison of two reports |
| `src/gui.c` | the Zune window |
| `src/probe_run.c`, `src/probe/probe.c` | the render test and the code that runs it |
| `src/compat/abiv11/include` | OOP, HIDD, PCI and telemetry headers for ABIv11 (see its README) |
| `src/pciconf.c` | configuration space decoding behind a read callback (tested on the host with simulated registers) |
| `tests/host`, `tests/fixtures` | host tests and synthetic reports |
| `tests/q35` | GPUInfo on a QEMU q35 machine with PCI Express devices |
| `tests/sensors` | GPUInfoTestSensors, a telemetry provider for test machines |
| `scripts/specdb.py` | checks `packaging/Data/gpu-specs.txt` |
| `tests/packaging` | checks that `scripts/package.sh` packs only a complete build of the committed sources |

## Building

Set the compilers and SDKs in the environment or in `local.env` (copy
`local.env.example`):

| Variable | Meaning |
|---|---|
| `GPUINFO_V1_CC`, `GPUINFO_V1_SDK` | GCC 10.5 for AROS x86_64 ABIv1 and the Developer drawer of the matching nightly |
| `GPUINFO_V11_CC`, `GPUINFO_V11_SDK` | GCC 10.5 for AROS x86_64 ABIv11 and the ABIv11 2026.09 SDK (`Development`) |

```
scripts/build.sh host-tests       # portable parts with sanitizers, the reference data check, the packaging check
scripts/build.sh x86_64-abiv1     # build/x86_64-abiv1/GPUInfo, GPUInfoProbe and GPUInfoTestSensors
scripts/build.sh x86_64-abiv11
scripts/package.sh x86_64-abiv1 1 # dist/GPUInfo-<version>-r1-aros-x86_64-abiv1-pc.zip
```

`build.sh` removes `build/<target>/BUILDINFO` first, builds into
`build/<target>.new` and replaces the outputs only after everything has
built; `BUILDINFO` then names the full commit, the number of package inputs
that differ from it (`scripts/source-state.sh`) and the SHA-256 of both
binaries. `package.sh` packs only when that record exists, names HEAD with
no change, the binaries match it and the package inputs equal HEAD.

The build refuses a compiler or SDK of the other ABI. ABIv11 builds pass
`-Wno-pointer-sign` because that SDK declares `CONST_STRPTR` as unsigned; the
same sources are checked strictly in the ABIv1 build.

## Testing on AROS

Run the packaged binaries from RAM: and write results to a new drawer:

```
GPUInfo JSON REPORT=RESULTS:run/passive.json QUIET
GPUInfo PROBE JSON REPORT=RESULTS:run/probe.json
GPUInfoProbe RESULT=RESULTS:run/swap.json JOURNAL=RESULTS:run/swap.log INJECT=swap
GPUInfoProbe RESULT=RESULTS:run/none.json JOURNAL=RESULTS:run/none.log INJECT=nocontext
```

`INJECT=swap` exchanges red and blue in every readback and `INJECT=nocontext`
behaves as if no context could be created; both exist to check that GPUInfo
reports such failures. Fixtures under `tests/fixtures` are synthetic and say
so in their `fixture` member; they are not results from a system.

A library is opened from the current drawer before `LIBS:` and `DEVS:`, so a
test build of a driver such as `virgl.hidd` can be tried from the drawer a
program is started in, without replacing the installed file.

## PCI Express on QEMU q35

`tests/q35/run-q35.sh` starts an AROS x86_64 ABIv1 system disk on a q35
machine with std VGA and two virtio GPUs behind PCI Express root ports,
runs the Shell reports in the guest and checks them on the host
(`check-q35.py`): links, upstream ports, identical cards, interrupts,
extended configuration space, the sensor output. The system disk is opened
with `snapshot=on` and never written. Inputs and results travel on a copy
of an empty FAT32 disk labelled RESULTS; the guest signals the end on its
serial port. It needs qemu-system-x86_64, mtools and python3.

```
tests/q35/run-q35.sh --disk aros-v1.qcow2 --results-template results-empty.img --out /tmp/q35-two
tests/q35/run-q35.sh ... --topology bridge --ext-source attribute --out /tmp/q35-bridge
```

Topologies: `two` (two identical virtio GPUs, each behind a root port),
`one`, `bridge` (one GPU behind a PCI Express switch), `mixed` (a virtio GPU
and a bochs-display, which has std VGA's IDs and behind a root port a PCI
Express link, so two different cards share IDs). `--ext-source`
requires the extended configuration space to be reported by pci.hidd's
method (`method`, pci.hidd 40.14 and later) or by the attribute
(`attribute`, older). An `--out` that already holds a run is refused.

## Tests for each release

| Environment | Every release |
|---|---|
| Host tests (`scripts/build.sh host-tests`) | yes |
| ABIv1 with softpipe (pool v1 slot), the archive | yes |
| ABIv11 with softpipe (pool v11 slot), the archive | yes |
| ABIv1 with VirGL (pool v1-3 or v1-4), the archive: Shell reports, render test, window, sensors | yes |
| q35 topologies `two`, `one`, `bridge`, `mixed` | yes |
| GPUInfoTestSensors: slow, hanging (several minutes with reading every 2 seconds), wrong units, disappearing, identical | yes |
| A second VirGL slot with another VirGL version | larger changes |
| Physical cards | when available |

## Sensors on a test machine

`GPUInfoTestSensors` (ABIv1 build, not packaged) adds sensor objects to the
hardware tree and relates them to the display controllers, so the sensor
paths can be tested without a card that has sensors:

```
Run >NIL: GPUInfoTestSensors TWIN BADUNITS SECONDS=60   two identical objects, power limit in W
Run >NIL: GPUInfoTestSensors DELAY=1000 SECONDS=60      every entry answers after 1 s
Run >NIL: GPUInfoTestSensors HANG SECONDS=300           no entry ever answers
Run >NIL: GPUInfoTestSensors VANISH=10 SECONDS=40       the object goes away after 10 s
```

The objects' code is in the program: let it end by itself or with Ctrl-C.
A HANG reading leaves the reading process waiting until the next boot, so
use it only on a machine that is rebooted afterwards.

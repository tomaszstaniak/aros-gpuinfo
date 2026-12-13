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
| `tests/host`, `tests/fixtures` | host tests and synthetic reports |

## Building

Set the compilers and SDKs in the environment or in `local.env` (copy
`local.env.example`):

| Variable | Meaning |
|---|---|
| `GPUINFO_V1_CC`, `GPUINFO_V1_SDK` | GCC 10.5 for AROS x86_64 ABIv1 and the Developer drawer of the matching nightly |
| `GPUINFO_V11_CC`, `GPUINFO_V11_SDK` | GCC 10.5 for AROS x86_64 ABIv11 and the ABIv11 2026.09 SDK (`Development`) |

```
scripts/build.sh host-tests       # portable parts, with sanitizers
scripts/build.sh x86_64-abiv1     # build/x86_64-abiv1/GPUInfo and GPUInfoProbe
scripts/build.sh x86_64-abiv11
scripts/package.sh x86_64-abiv1 1 # dist/GPUInfo-<version>-r1-aros-x86_64-abiv1-pc.zip
```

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

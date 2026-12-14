# Report format

A GPUInfo report is one JSON object. Members appear in the order below;
readers should look members up by name. Strings hold the bytes the system
gave; characters above 0x7f are written as `\u00XX` (the local 8-bit
character set read as Latin-1), so the file is plain ASCII.

## Identification

| Member | Meaning |
|---|---|
| `schema` | always `"gpuinfo-report"` |
| `schema_version` | 1. A reader keeps members it does not know. |
| `tool` | `name`, `version`, `target` (`x86_64-abiv1`, `x86_64-abiv11`) |
| `capture` | `time` (local clock, time zone not recorded), `time_source`, `entry` (`shell` or `workbench`), `mode` (`passive`), `duration_ms`, `relations_supported`, `probe_run` |
| `incident` | `application`, `application_version`, `symptom`, `steps`, `presentation` (`window`, `fullscreen`); null when not given |
| `summary` | lines for a reader in a hurry |
| `warnings` | `code`, `severity` (`error`, `warning`, `info`), `message`, `subject`; errors first |

## Measurements

A measured value is an object:

```json
{"value": 2105634144, "unit": "bytes", "status": "ok", "source": "exec AvailMem"}
{"value": null, "status": "unavailable", "reason": "not reported by the driver", "source": "Gfx MemoryAttribs"}
```

`status` is `ok`, `unavailable`, `error` or `skipped`. Zero is a value
(`ok` with 0), never a stand-in for a missing one.

## Sections

| Member | Content |
|---|---|
| `system` | `arch`, `abi`, `exec`, `exec_id`, `version_library`, `graphics_library`, `intuition_library`, `hiddclass`, `memory` (`free`, `largest_block`, `total`) |
| `environment` | graphics variables only: `name`, `env` (now), `envarc` (saved for the next start) |
| `virgl` | `env` (`VirGL-Status`, `VirGL-Released`, `VirGL-Timeout` as left by the last OpenGL program, age unknown), `provider` (the sensor holding the VirGL driver's counters, when present) |
| `pci` | `status`, `device_count`, `names_source`, `display_controllers`: `address` (bus:device.function), numeric `vendor_id`, `product_id`, `subsystem_vendor_id`, `subsystem_id`, `revision`, `class_code`, names when `DEVS:pci.ids` has them, `owner`, `device_path`, `bars` (address windows, not memory), `pci_express`, `drivers` |
| `drivers` | graphics drivers in the hardware tree: `id`, `name`, `hardware_name`, `class`, `driver_name`, `windowed`, `device_path`, `memory` (measurements), `pci` with `pci_link` (`relation` or `aHW_Device`), `displays` (ABIv1), `screens`, `exposes` |
| `screens` | public screens: size, `depth`, `mode_id`, `mode_name`, `monitor`, `pixel_format`, `bytes_per_pixel`, `bytes_per_row`, `timing` (as graphics.library reports it; no refresh rate), `driver`, `driver_name`, `display` |
| `sensors` | `status`, `association_method`, `objects`: `id`, `name`, `hardware_name`, `class`, `monitors` (what the provider says it measures), `association` (`relation` or `none`), `exposed_by`, `entries` |
| `components` | `loaded` (libraries and HIDD modules in memory with their version), `files` (graphics files on disk with size, date and `$VER`) |
| `probe` | the render test in the current settings, when it ran: `status` (`pass`, `fail`, `no_context`, `incomplete`), `mode` (`system`), `env_system`, `env_set_for_test`, `env_seen_by_mesa` (the scan-out variables in ENV:, set for the test, and as `GetVar()` returns them in the test process), `scope`, GL strings and limits of the test's own context, `scanout` and `scanout_at_end` (`query`, `gallium_library`, `active`, `buffers`, `on_plane`, `swaps`, `no_wait`, from gallium.library 26.1 or later), `tests` (`name`, `stage`, `result` `pass`, `fail`, `skip` or `inconclusive`, `detail`, `expected`, `actual`, `at`; `resize-cycles` has `steps`, `frame-time` has `frame_ms_avg`, `frame_ms_min`, `frame_ms_max`, `frame_ms_p95` and `ms_per_frame`), `journal`, `virgl_status_after` |
| `probe_modes` | the render test in other modes, each shaped like `probe` with `mode` `scanout3`, `scanout2` or `off`; one entry per mode |
| `probe_modes_note` | why the other modes were not run, when GPUInfo decided they could not differ |
| `render_diagnosis` | what the runs say together, rebuilt on every analysis: `code`, `severity`, `text`. Codes: `SCANOUT_SUSPECTED`, `WINDOW_WRONG_WITHOUT_SCANOUT`, `RENDERING_WRONG_ALL_MODES`, `RENDERING_DIFFERS_BY_MODE`, `SCANOUT_UNVERIFIED`, `SCANOUT_NOT_USED`, `ALL_MODES_PASS`, `PRESENTATION_ON_PLANE`, `MODE_RUN_INCOMPLETE`, `FRAME_TIMES` |
| `collection` | each step with `status`, `ms` and a note |

## Sensor entries

```json
{"index": 1, "id": "Board Power", "kind": "reading", "unit": "milliwatts", "unit_code": 12,
 "value": 32539, "min": 0, "max": 195, "access": "read-only", "status": "ok"}
```

`value`, `min` and `max` are the provider's raw numbers in `unit`; GPUInfo
never rescales them. `kind` is `threshold` for the thermal points (Passive,
Critical, Hot, Shutdown, Active*). An entry that did not answer has `status`
`unavailable`. A reading above its own maximum produces the warning
`SENSOR_ABOVE_MAXIMUM` with both raw values.

## VirGL driver counters

A VirGL driver that provides them shows a telemetry object named
`virgl.hidd`, hardware name `VirGL client counters`, with raw counts since
the driver started: `Counter set`, `Driver started` (minutes since
1 January 1978), `Live contexts`, `Live resources`, `Commands`, `Submits`,
`Uploaded KB`, `Downloaded KB`, `Presents`, `Host waits over 3 s`,
`Host stops`, `Late replies`, `Open failures`, `Software fallbacks`,
`Released contexts`, `Released resources`, `Released KB`. New entries are
only added at the end. They describe what the guest sent and saw; a command
handed to the host is not work the GPU finished.

A scan-out comparison needs a readable window with scan-out confirmed off
before it can suggest a workaround. A missing state, skipped check or
inconclusive picture cannot establish that the window was correct.
A GL mismatch before presentation or during resize has stage `readback`
and takes precedence over a window mismatch.

## Comparison

`GPUInfo COMPARE=a.json WITH=b.json JSON` writes `"schema":
"gpuinfo-comparison"` with `good`, `bad`, `changes` (`group`, `subject`,
`field`, `good`, `bad`, `note`) and `notes`. Devices are paired by their IDs;
identical cards are paired only by the same address.

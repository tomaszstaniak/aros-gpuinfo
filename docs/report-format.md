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
| `pci` | `status`, `device_count`, `names_source`, `reference_source`, `display_controllers`: `address` (bus:device.function), numeric `vendor_id`, `product_id`, `subsystem_vendor_id`, `subsystem_id`, `revision`, `class_code`, names when `DEVS:pci.ids` has them (`vendor_name`, `product_name`, `subsystem_vendor_name`, `subsystem_name`), `kind` (`virtual`, `likely physical` or `unknown`, from the vendor, device and subsystem IDs; reports before 0.3.0-r3 say `physical`) with `kind_basis`, `owner`, `device_path`, `bars` (address windows, not memory: `index`, `size`, `kind`, `prefetchable`, `bus_address`, `address_64bit`), `rom_size` (the ROM is not read), `pci_express`, `pcie`, `msi`, `msix`, `intx`, `extended_config` (whether 0x100 and up can be read) with `extended_config_source` (pci.hidd's `HasExtendedConfig()` gives a 16-bit result and says no for devices whose ECAM address has its low 16 bits clear; the ABIv1 build also reads the `aHidd_PCIDevice_ExtendedConfig` attribute), `resizable_bar`, `reference`, `drivers` |
| `drivers` | graphics drivers in the hardware tree: `id`, `name`, `version` (of the resident module), `hardware_name`, `class`, `driver_name`, `windowed`, `device_path`, `memory` (measurements), `pci` with `pci_link` (`relation` or `aHW_Device`), `displays` (ABIv1, each with `modes`), `modes` (ABIv11), `screens`, `exposes` |
| `screens` | public screens: size, `depth`, `mode_id`, `mode_name`, `monitor`, `pixel_format`, `bytes_per_pixel`, `bytes_per_row`, `bitmap_width`, `bitmap_height`, `timing`, `driver`, `driver_name`, `display` |
| `monitors` | Intuition's monitor objects: `name`, `driver_name`, `manufacturer`, `memory_size` |
| `sensors` | `status` (`ok`, `unavailable`, or `no answer` with `reason` and without `objects` when the drivers did not answer within 10 seconds), `generation` (how many times the window read the sensors again; absent in a fresh report), `read_at` (local time of the reading; the window can read the sensors again later than `capture.time`), `read_duration_ms` (only for such a later reading), `association_method`, `objects`: `id`, `name`, `hardware_name`, `class`, `monitors` (what the provider says it measures), `association` (`relation` or `none`), `exposed_by`, `entries` |
| `vulkan` | see [Vulkan](#vulkan) |
| `components` | `loaded` (libraries and HIDD modules in memory with their version), `files` (graphics files on disk with size, date and `$VER`) |
| `probe` | the render test in the current settings, when it ran: `status` (`pass`, `fail`, `no_context`, `incomplete`), `mode` (`system`), `env_system`, `env_set_for_test`, `env_seen_by_mesa` (the scan-out variables in ENV:, set for the test, and as `GetVar()` returns them in the test process), `scope`, GL strings and limits of the test's own context, `scanout` and `scanout_at_end` (`query`, `gallium_library`, `active`, `buffers`, `on_plane`, `swaps`, `no_wait`, from gallium.library 26.1 or later), `tests` (`name`, `stage`, `result` `pass`, `fail`, `skip` or `inconclusive`, `detail`, `expected`, `actual`, `at`; `resize-cycles` has `steps`, `frame-time` has `frame_ms_avg`, `frame_ms_min`, `frame_ms_max`, `frame_ms_p95` and `ms_per_frame`), `journal`, `virgl_status_after` |
| `probe_modes` | the render test in other modes, each shaped like `probe` with `mode` `scanout3`, `scanout2` or `off`; one entry per mode |
| `probe_modes_note` | why the other modes were not run, when GPUInfo decided they could not differ |
| `render_diagnosis` | what the runs say together, rebuilt on every analysis: `code`, `severity`, `text`. Codes: `SCANOUT_SUSPECTED`, `WINDOW_WRONG_WITHOUT_SCANOUT`, `RENDERING_WRONG_ALL_MODES`, `RENDERING_DIFFERS_BY_MODE`, `SCANOUT_UNVERIFIED`, `SCANOUT_NOT_USED`, `ALL_MODES_PASS`, `PRESENTATION_ON_PLANE`, `MODE_RUN_INCOMPLETE`, `FRAME_TIMES` |
| `collection` | each step with `status`, `ms` and a note |

## PCI Express and interrupts

Read from the configuration space through pci.hidd; nothing is written and
the device's memory is not touched.

Status values of the configuration space structures: `ok` (decoded),
`absent` (the device has none), `unavailable` (the system gives no access,
for example to the extended space), `unreadable` (the registers read all
ones), `invalid` (the registers contradict the specification, such as a
structure that would run past the end of its space; `reason` says what,
the raw registers are kept and nothing is decoded from them). Every
structure is checked against the end of its space before it is read.

- `pcie`: `status`, `capability_offset`,
  `capability_version`, `port_type`, the raw `link_capabilities`,
  `link_status`, `link_control` and `link_capabilities2` registers, decoded
  `max_speed`, `max_width`, `current_speed`, `current_width` (speed codes
  1 to 6 are 2.5 to 64 GT/s), `max_gts`, `current_gts`, `supported_gts`,
  `aspm`, `link_training`, and `upstream`: the bridge whose secondary bus
  the device is on, with the same fields.
- `msi`: `present`, `enabled`, `vectors_capable`, `vectors_enabled`
  (reserved codes as `vectors_capable_code`, `vectors_enabled_code`),
  `address_64bit`, `configured_by_system` (pci.hidd's MSICount). `msix`:
  `present`, `enabled`, `function_masked`, `table_size`.
- `intx`: `status`, `pin` (`INTA` to `INTD` or `none`), `pin_code`,
  `line`, `disabled_by_command` (Command register bit 10), `pending`
  (Status bit 3). These say what the registers enable, not whether a
  driver handles the interrupts.
- `resizable_bar`: `status` (reports before 0.3.0-r3 say `not present` for
  `absent`) and `bars` with `index`, `size_code` (5 bits, 2^code MiB),
  `current_size`, `supported_sizes` (bytes) and the raw `capability` and
  `control`; an entry with an index above 5 has `status` `invalid`.

## Display timing

`screens[].timing` holds what graphics.library computes (`total_rows`,
`total_colorclocks`, `pixel_speed_ns` = DisplayInfo.PixelSpeed), the
driver's `sync` of the screen's mode (`pixel_clock_hz`, `hdisp`,
`hsync_start`, `hsync_end`, `htotal`, `vdisp`, `vsync_start`, `vsync_end`,
`vtotal`, `flags`, `scan`, `description`, `source`), `refresh_mhz` derived
from them (millihertz; interlaced modes count fields, double-scanned modes
half), and `measured`: frames counted by the display (VBlankCount) over
about a second, ABIv1 drivers that count frames only: `frames`,
`interval_ms`, `edge_aligned` (the interval starts and ends on a change of
the counter), `refresh_mhz`, `uncertainty_mhz`. Reports before 0.3.0-r3
counted over half a second without alignment, one frame of error. A
display shows one screen, so only the frontmost screen of each display is
measured; the others have `status` `not_shown`. `screen_shown_unknown`
marks a count taken while a private screen, not inspected, lay in front;
it is not compared with the mode. `flags` 0 is shown as "no flags set":
some drivers never set them. `modes` lists
the distinct timings the driver offers with the same fields and
`pixel_formats`.

## Vulkan

Read from files; no Vulkan library or driver is opened. Collected:

- `driver_files`: `name`, `path`, `role`, `status` (`present`, `absent`,
  `empty`, `unknown`), `size`, `date`, `version`, `in_memory`,
  `memory_version`.
- `firmware`: the 15 files of a GM204: `directory`, `files` (`name`,
  `status` `as released`, `different`, `absent`, `empty`, `cannot be
  read` or `unknown`, `sha256`), `missing`, `different`, `unreadable`,
  `status`, `compared_with`. `needed` starts with `yes`, `no` or
  `unknown` and follows `cards`.
- `driver_log`: the log of nvgfx.hidd: `path`, `date`, `this_start`,
  `written`, and what its known lines say: `nvk` (`accepted`, `rejected`,
  `could not be opened`, `wrong interface`), `nvk_error`, `chip`,
  `chip_register`, `card_refused`, `firmware_unavailable` (units; `pmu` is
  normal for this chip family). `this_start` is true only for a log in `T:`
  in RAM while nvgfx.hidd has a card; any other may be of another start.
- `imported`: the text given with `VULKANLOG`: `file`, `origin`, `probe`
  (the last VulkanProbe run), `window_test` (vkwsi), `renderers` (ANGLE
  names, at most 8; `more_renderers`), and the members of `driver_log`.

Computed again on every analysis:

- `cards`: NVIDIA cards with `ids`, `chip` and `chip_sources`.
- `screen_gpu`: the card of the default public screen.
- `application_gpu`: `status` `unknown`, `reported` or `ambiguous`,
  `device`, `api`, `pci`, `compared_with_screen`. A card is matched by
  vendor and device ID together.
- `stages`: `driver_file`, `driver_answer`, `enumeration`, `execution`,
  `presentation`, each with `status`, `source`, `shows` and, where it
  applies, `reason`, `detail` and `scope`. `logged:` and `reported:` in a
  status mark a log of an unknown start and a given text. `incomplete` and
  `contradictory` are used when lines are missing or disagree.

Warning codes: `VULKAN_DRIVER_NOT_FOUND`,
`VULKAN_DRIVER_ELSEWHERE`, `FIRMWARE_INCOMPLETE`,
`FIRMWARE_DIFFERS`, `FIRMWARE_NOT_LOADED`, `NVK_REJECTED_CARD`,
`NVGFX_REFUSED_CARD`, `CHIP_SOURCES_DIFFER`, `VULKAN_APP_SOFTWARE`,
`VULKAN_APP_OTHER_GPU`, `VULKAN_EVIDENCE_OTHER_CARD`.

## Reference data

`reference`: `fields` from `Data/gpu-specs.txt` (chip, family, memory
type and bus width, clocks, shader units), `sources`, `match` (chip or
board) and `database_version`. Reference values describe a model, not the
card in the machine.

## Warnings

`warnings` entries have `code`, `severity` (`error`, `warning`, `info`),
`message`, `subject`, and for consistency checks `values`: the reported
values the finding was computed from. Codes of the consistency checks:
`PIXEL_CLOCK_UNIT_KHZ`, `PIXEL_CLOCK_UNIT_SUSPECT`, `REFRESH_IMPLAUSIBLE`,
`REFRESH_MISMATCH`, `MODES_PIXEL_CLOCK_UNIT_KHZ`,
`MODES_REFRESH_IMPLAUSIBLE`, `PIXEL_SPEED_MISMATCH`, `PIXEL_SPEED_ZERO`,
`TIMING_INCOMPLETE`, `TIMING_NOMINAL`, `TIMING_TOTAL_BELOW_ACTIVE`,
`TIMING_SYNC_ORDER`, `SCREEN_SIZE_NOT_MODE_SIZE`, `SCREEN_ROW_TOO_SHORT`,
`SCREEN_FORMAT_BPP_MISMATCH`, `SCREEN_BITMAP_SMALLER`,
`SCREEN_DEPTH_ABOVE_FORMAT`, `POWER_LIMIT_UNIT_SUSPECT`,
`POWER_ABOVE_LIMIT`, `POWER_LIMIT_IMPLAUSIBLE`, `TEMPERATURE_UNIT_SUSPECT`,
`PCIE_LINK_DOWN`, `PCIE_LINK_UNKNOWN_CODE`, `PCIE_LINK_ABOVE_CAPABILITY`,
`PCIE_LINK_LIMITED_BY_PORT`, `PCIE_LINK_NARROWER`, `PCIE_LINK_SLOWER`,
`MSI_AND_MSIX_ENABLED`, `REBAR_SIZE_NOT_SUPPORTED`, `REBAR_SIZE_DIFFERS`,
`GFX_MEMORY_ADDRESSABLE_ABOVE_TOTAL`, `GFX_MEMORY_INCONSISTENT`,
`MEMORY_DIFFERS_FROM_REFERENCE`, `IDENTICAL_ADAPTERS`,
`MODE_NAME_REFRESH_DIFFERS`, `PCI_CONFIG_INVALID`, `IDENTICAL_SENSOR_PROVIDERS`.

## Sensor readings

`GPUInfo SENSORS` writes `"schema": "gpuinfo-sensors"`, `schema_version` 2
(1 in 0.3.0-r4, with `sensors` only): `sensors` as in the report, `drivers`
(`id`, `name`, `pci`, `exposes`) and `virgl_provider`. Ids are numbered by
that reading; the window maps its drivers onto the report's by name, PCI
devices and order and replaces the sensors, every driver's `exposes`, the
objects' `exposed_by` and `virgl.provider` together. After a clock unit
error `REFRESH_MISMATCH` compares the count with the corrected rate: the
unit can explain the scale and leave a difference. A lower link speed
or width is `info`: cards slow the link when idle, and slots limit it.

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
identical cards are paired only by the same address. Hardware changes
include the PCIe link (maximum, current, upstream port), MSI and MSI-X
state, BAR sizes, driver versions and the default screen's timing and
refresh rate. Reports without these members (0.1 and 0.2) are compared on
what they have.

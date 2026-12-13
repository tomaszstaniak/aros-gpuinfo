# Headers for the ABIv11 build

The ABIv11 2026.09 SDK (deadwood2/AROS release `ABIv11_2026.09`) ships no
headers for oop.library, the base HIDD classes, pci.hidd or telemetry.hidd.
The files in `include/` are the generated headers of the AROS mainline
nightly SDK of 2026-12-08 (source commit c2307f9d84), copied unchanged.
They are part of AROS and under the AROS Public License.

They are used for ABIv11 because the interfaces they describe are numbered
the same in ABIv11 2026.09, checked against its sources:

- `rom/oop/oop.conf`: the same functions in the same order (only the
  version differs, 43.1 against 43.3); `rom/oop/include/oop.h` is identical.
- `rom/hidds/pci/pci.conf`: the same attributes; mainline only appends
  methods (`ResizeBAR`, `SetVectorAttribs`) that GPUInfo does not call.
- `rom/hidds/hidd/hiddclass.conf`: the first twelve `hidd` attributes and
  the `hw` interface are the same. Mainline adds `DevicePath`, `Parent` and
  the relation methods (hiddclass.hidd 1.3); GPUInfo uses them only when the
  running system has hiddclass.hidd 1.3 or later, which ABIv11 2026.09 has not.
- `rom/hidds/base/telemetry/telemetry.conf`: the same interface. ABIv11 has
  no thermal and fan subclasses and no milli units; units it does not know
  are shown as raw numbers.

The graphics HIDD interfaces differ between the two, so their few
attributes are defined per ABI in `src/platform.h`, not taken from here.

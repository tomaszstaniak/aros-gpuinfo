#!/bin/sh
# Build GPUInfo and GPUInfoProbe for one target:
#   scripts/build.sh x86_64-abiv1     AROS x86_64 mainline (ABIv1)
#   scripts/build.sh x86_64-abiv11    AROS x86_64 ABIv11
#   scripts/build.sh host-tests       the portable parts, tested on this machine
# Compilers and SDKs: GPUINFO_V1_CC/GPUINFO_V1_SDK, GPUINFO_V11_CC/GPUINFO_V11_SDK
# from the environment or ../local.env (see local.env.example).
set -eu
gpuinfo_script=$0
. "$(dirname -- "$0")/env.sh"
repo=$gpuinfo_repo
target=${1:?target: x86_64-abiv1, x86_64-abiv11 or host-tests}
case "$repo" in *" "*) echo "The repository path must not contain spaces" >&2; exit 1 ;; esac

portable="json.c analysis.c view.c textreport.c compare.c hwinfo.c pciconf.c specdb.c consistency.c overview.c sensorset.c monitor.c edid.c vulkan.c"

if [ "$target" = host-tests ]; then
  out=$repo/build/host
  mkdir -p "$out"
  cc=${CC:-cc}
  # shellcheck disable=SC2086
  (cd "$repo/src" && $cc -std=gnu99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
     -I. $portable ../tests/host/test_host.c -o "$out/test_host")
  "$out/test_host" "$repo/tests/fixtures" || exit 1
  (cd "$repo/src" && $cc -std=gnu99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
     -I. monitor.c ../tests/host/test_monitor.c -o "$out/test_monitor" -lm)
  "$out/test_monitor" || exit 1
  (cd "$repo/src" && $cc -std=gnu99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
     -I. edid.c ../tests/host/test_edid.c -o "$out/test_edid" -lm)
  "$out/test_edid" || exit 1
  # shellcheck disable=SC2086
  (cd "$repo/src" && $cc -std=gnu99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
     -I. $portable ../tests/host/test_vulkan.c -o "$out/test_vulkan" -lm)
  "$out/test_vulkan" || exit 1
  python3 "$repo/scripts/specdb.py" check "$repo/packaging/Data/gpu-specs.txt" || exit 1
  "$repo/tests/packaging/test-package.sh"
  exit $?
fi

# A failed or stopped build must leave nothing that looks like a good one:
# the record of the last build goes first, the outputs are replaced only
# after everything has been built
case "$target" in x86_64-abiv1|x86_64-abiv11) rm -f "$repo/build/$target/BUILDINFO" ;; esac

case "$target" in
  x86_64-abiv1) abi=v1; cc=${GPUINFO_V1_CC:?set GPUINFO_V1_CC}; sdk=${GPUINFO_V1_SDK:?set GPUINFO_V1_SDK}
     defs=-DGI_ABI_V1; inc= ;;
  x86_64-abiv11) abi=v11; cc=${GPUINFO_V11_CC:?set GPUINFO_V11_CC}; sdk=${GPUINFO_V11_SDK:?set GPUINFO_V11_SDK}
     # ABIv11 declares CONST_STRPTR as unsigned char; the shared sources
     # (checked strictly in the ABIv1 build) pass plain strings
     defs="-DGI_ABI_V11 -Wno-pointer-sign"; inc="-I$repo/src/compat/abiv11/include" ;;
  *) echo "Unknown target $target" >&2; exit 1 ;;
esac

# The two x86_64 ABIs use the same compiler name and their binaries do not
# run on each other's system: refuse a mismatched compiler or SDK. Mainline's
# driver knows -noposixc and its SDK has libposixc; ABIv11 has neither.
if echo 'int x;' | "$cc" --sysroot="$sdk" -noposixc -x c -c -o /dev/null - 2>/dev/null; then cc_abi=v1; else cc_abi=v11; fi
if [ -e "$sdk/lib/libposixc.a" ]; then sdk_abi=v1; else sdk_abi=v11; fi
if [ "$cc_abi" != "$abi" ] || [ "$sdk_abi" != "$abi" ]; then
  echo "$target needs an ABI$abi compiler and SDK; the compiler is ABI$cc_abi, the SDK ABI$sdk_abi" >&2
  exit 1
fi

final=$repo/build/$target
out=$repo/build/$target.new
rm -rf "$out"
mkdir -p "$out"
flags="-std=gnu99 -O2 -Wall -Wextra -Werror -Werror=implicit-function-declaration -Wno-unused-parameter"
pmap="-ffile-prefix-map=$repo=gpuinfo -ffile-prefix-map=$sdk=sdk"
app="main.c collect.c collect_hw.c collect_pcie.c collect_modes.c collect_screens.c collect_components.c collect_vulkan.c fileio.c probe_run.c launch.c gui.c mon_delay.c mon_sources.c mon_engine.c mon_file.c mon_shell.c mon_gui.c helpobj.c $portable"

# shellcheck disable=SC2086
(cd "$repo/src" && "$cc" --sysroot="$sdk" $flags $pmap $defs $inc -I. $app \
   -o "$out/GPUInfo" -lmuimaster -lcybergraphics -lamiga -lm) > "$out/build.log" 2>&1 || { cat "$out/build.log"; exit 1; }
# shellcheck disable=SC2086
(cd "$repo/src" && "$cc" --sysroot="$sdk" $flags $pmap $defs $inc -I. probe/probe.c json.c \
   -o "$out/GPUInfoProbe" -lGL -lcybergraphics) >> "$out/build.log" 2>&1 || { cat "$out/build.log"; exit 1; }
# A telemetry provider for test machines; not packaged (ABIv1: relations)
if [ "$abi" = v1 ]; then
  # shellcheck disable=SC2086
  (cd "$repo/tests/sensors" && "$cc" --sysroot="$sdk" $flags $pmap testsensors.c \
     -o "$out/GPUInfoTestSensors") >> "$out/build.log" 2>&1 || { cat "$out/build.log"; exit 1; }
fi

# Makes delays of a known length; not packaged either
# shellcheck disable=SC2086
(cd "$repo/tests/stall" && "$cc" --sysroot="$sdk" $flags $pmap $defs teststall.c \
   -o "$out/GPUInfoTestStall") >> "$out/build.log" 2>&1 || { cat "$out/build.log"; exit 1; }

# Saving while a session records, linked with the program's own modules; not
# packaged. Its main replaces GPUInfo's.
# shellcheck disable=SC2086
(cd "$repo/src" && "$cc" --sysroot="$sdk" $flags $pmap $defs $inc -I. -Dmain=gpuinfo_main -c main.c -o "$out/main-test.o" &&
 "$cc" --sysroot="$sdk" $flags $pmap $defs $inc -I. "$out/main-test.o" ../tests/files/testfiles.c ${app#main.c} \
   -o "$out/GPUInfoTestFiles" -lmuimaster -lcybergraphics -lamiga -lm) >> "$out/build.log" 2>&1 || { cat "$out/build.log"; exit 1; }
rm -f "$out/main-test.o"

strip=${cc%gcc}strip
"$strip" --strip-debug "$out/GPUInfo" "$out/GPUInfoProbe"
cat "$out/build.log"
rm -rf "$final"
mv "$out" "$final"
out=$final
# What was built from what; scripts/package.sh checks it before packing
{
  echo "target=$target"
  echo "compiler=$("$cc" --version | head -1)"
  echo "sdk=$(basename "$(dirname "$sdk")")/$(basename "$sdk")"
  if [ -f "$sdk/../source.json" ]; then sed -n 's/.*"commit": *"\([0-9a-f]*\)".*/sdk_commit=\1/p' "$sdk/../source.json"; fi
  echo "source_commit=$(git -C "$repo" rev-parse HEAD 2>/dev/null || echo none)"
  echo "source_changes=$("$repo/scripts/source-state.sh" | wc -l | tr -d ' ')"
  for f in GPUInfo GPUInfoProbe; do echo "sha256 $f $(shasum -a 256 "$out/$f" | cut -d' ' -f1)"; done
} > "$out/BUILDINFO"
ls -l "$out/GPUInfo" "$out/GPUInfoProbe"

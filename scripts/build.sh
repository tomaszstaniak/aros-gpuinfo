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

portable="json.c analysis.c view.c textreport.c compare.c hwinfo.c pciconf.c specdb.c consistency.c overview.c"

if [ "$target" = host-tests ]; then
  out=$repo/build/host
  mkdir -p "$out"
  cc=${CC:-cc}
  # shellcheck disable=SC2086
  (cd "$repo/src" && $cc -std=gnu99 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
     -I. $portable ../tests/host/test_host.c -o "$out/test_host")
  "$out/test_host" "$repo/tests/fixtures" || exit 1
  python3 "$repo/scripts/specdb.py" check "$repo/packaging/Data/gpu-specs.txt"
  exit $?
fi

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

out=$repo/build/$target
mkdir -p "$out"
flags="-std=gnu99 -O2 -Wall -Wextra -Werror -Werror=implicit-function-declaration -Wno-unused-parameter"
pmap="-ffile-prefix-map=$repo=gpuinfo -ffile-prefix-map=$sdk=sdk"
app="main.c collect.c collect_hw.c collect_pcie.c collect_modes.c collect_screens.c collect_components.c fileio.c probe_run.c launch.c gui.c $portable"

# shellcheck disable=SC2086
(cd "$repo/src" && "$cc" --sysroot="$sdk" $flags $pmap $defs $inc -I. $app \
   -o "$out/GPUInfo" -lmuimaster -lcybergraphics -lamiga) > "$out/build.log" 2>&1 || { cat "$out/build.log"; exit 1; }
# shellcheck disable=SC2086
(cd "$repo/src" && "$cc" --sysroot="$sdk" $flags $pmap $defs $inc -I. probe/probe.c json.c \
   -o "$out/GPUInfoProbe" -lGL -lcybergraphics) >> "$out/build.log" 2>&1 || { cat "$out/build.log"; exit 1; }
# A telemetry provider for test machines; not packaged (ABIv1: relations)
if [ "$abi" = v1 ]; then
  # shellcheck disable=SC2086
  (cd "$repo/tests/sensors" && "$cc" --sysroot="$sdk" $flags $pmap testsensors.c \
     -o "$out/GPUInfoTestSensors") >> "$out/build.log" 2>&1 || { cat "$out/build.log"; exit 1; }
fi

strip=${cc%gcc}strip
"$strip" --strip-debug "$out/GPUInfo" "$out/GPUInfoProbe"
cat "$out/build.log"
{
  echo "target=$target"
  echo "compiler=$("$cc" --version | head -1)"
  echo "sdk=$(basename "$(dirname "$sdk")")/$(basename "$sdk")"
  [ -f "$sdk/../source.json" ] && sed -n 's/.*"commit": *"\([0-9a-f]*\)".*/sdk_commit=\1/p' "$sdk/../source.json"
  echo "source=$(git -C "$repo" rev-parse --short HEAD 2>/dev/null || echo uncommitted)$(git -C "$repo" diff --quiet 2>/dev/null || echo +changes)"
} > "$out/BUILDINFO"
ls -l "$out/GPUInfo" "$out/GPUInfoProbe"

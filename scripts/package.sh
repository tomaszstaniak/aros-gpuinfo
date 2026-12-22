#!/bin/sh
# Package a built target into dist/:
#   scripts/package.sh x86_64-abiv1 [REVISION]
#   scripts/package.sh x86_64-abiv11 [REVISION]
# Archive name: GPUInfo-<version>-r<N>-aros-x86_64-<abi>-pc.zip, a drawer
# GPUInfo with the program, its icon, the render test, ReadMe and LICENSE.
# An existing archive of the same name is never replaced.
set -eu
gpuinfo_script=$0
. "$(dirname -- "$0")/env.sh"
repo=$gpuinfo_repo
target=${1:?target: x86_64-abiv1 or x86_64-abiv11}
rev=${2:-1}
version=$(sed -n 's/^#define GI_VERSION *"\(.*\)"/\1/p' "$repo/src/gpuinfo.h")
build=$repo/build/$target
case "$target" in
  x86_64-abiv1) arch=aros-x86_64-abiv1-pc; label="AROS x86_64 ABIv1 (mainline)"
    req="AROS x86_64 ABIv1 (mainline), a nightly of 2026-11-24 or later (built and tested
with the nightly of 2026-12-14). Sensors need telemetry.hidd 50.3 or later and a
driver that offers them; tying a sensor to a card needs hiddclass.hidd 1.3
(nightlies from 2026-11-10). The window needs Zune (muimaster.library 19). The
render test needs gl.library 20 or later."
    lim="- VirGL driver counters appear with a VirGL package that provides them
  (0.2.0 revision 9 or later); older packages only leave ENV:VirGL-Status and
  ENV:VirGL-Released.
- GPUInfo sees whether scan-out is used, with how many buffers and whether
  a hardware plane shows the window. It cannot yet see frames the display
  skipped or flips that failed; the system does not report them." ;;
  x86_64-abiv11) arch=aros-x86_64-abiv11-pc; label="AROS x86_64 ABIv11 distributions"
    req="AROS x86_64 ABIv11 distributions (built for and tested on the ABIv11 2026.09
base). The window needs Zune (muimaster.library 19). The render test needs
gl.library 20 or later."
    lim="- ABIv11 2026.09 has no object relations, so its sensors cannot be tied to a
  card; they are listed as unassigned.
- In the monitoring window sensors are listed as unassigned for the same
  reason, and frames shown per second are not available.
- Display (connector) details and the measured refresh rate are read on
  ABIv1 only; here the rate is computed from the mode's figures.
- This OpenGL (Mesa 20) has no scan-out switches: the OpenGL diagnostics
  window tests the current settings only." ;;
  *) echo "Unknown target $target" >&2; exit 1 ;;
esac
# Only a complete build of exactly the committed sources goes into an
# archive: the build's record must exist (a failed build removes it), name
# HEAD in full and no change, the binaries must be the ones it recorded,
# and the files packed now (data, ReadMe, licence) must be HEAD's too
info=$build/BUILDINFO
[ -f "$info" ] || { echo "No complete build of $target: $info is missing; build $target" >&2; exit 1; }
head=$(git -C "$repo" rev-parse HEAD)
built=$(sed -n 's/^source_commit=//p' "$info")
[ "$built" = "$head" ] || { echo "$build was built from ${built:-unknown sources}, not from $head: build $target again" >&2; exit 1; }
[ "$(sed -n 's/^source_changes=//p' "$info")" = 0 ] || { echo "$build was built with uncommitted changes: commit and build again" >&2; exit 1; }
changes=$("$repo/scripts/source-state.sh")
if [ -n "$changes" ]; then
  echo "$changes" >&2
  echo "these files differ from $head: commit them (and build again) before packing" >&2
  exit 1
fi
for f in GPUInfo GPUInfoProbe; do
  [ -f "$build/$f" ] || { echo "$build/$f is missing; build $target again" >&2; exit 1; }
  want=$(sed -n "s/^sha256 $f //p" "$info")
  have=$(shasum -a 256 "$build/$f" | cut -d' ' -f1)
  [ -n "$want" ] && [ "$want" = "$have" ] || { echo "$build/$f is not the file the build recorded; build $target again" >&2; exit 1; }
done
name=GPUInfo-$version-r$rev-$arch
dist=$repo/dist
archive=$dist/$name.zip
[ -e "$archive" ] && { echo "$archive exists; raise the revision" >&2; exit 1; }
stage=$repo/build/package-$target
rm -rf "$stage"
mkdir -p "$stage/GPUInfo" "$dist"
cp "$build/GPUInfo" "$build/GPUInfoProbe" "$stage/GPUInfo/"
python3 "$repo/scripts/mkicon.py" "$repo/packaging/assets/gpuinfo.png" "$repo/packaging/assets/gpuinfo-selected.png" \
  "$stage/GPUInfo/GPUInfo.info" --stack 262144
cp "$repo/LICENSE" "$stage/GPUInfo/LICENSE"
mkdir -p "$stage/GPUInfo/Data"
cp "$repo/packaging/Data/gpu-specs.txt" "$stage/GPUInfo/Data/"
REQ="$req" LIM="$lim" python3 - "$repo/packaging/ReadMe" "$stage/GPUInfo/ReadMe" "$version" "$label" <<'EOF'
import os, sys
src, dst, version, label = sys.argv[1:5]
text = open(src).read()
text = text.replace("@VERSION@", version).replace("@TARGET@", label)
text = text.replace("@REQUIREMENTS@", os.environ["REQ"]).replace("@LIMITS@", os.environ["LIM"])
open(dst, "w", newline="\n").write(text)
EOF
# No build-machine paths in what is delivered
if grep -a -l -E "/Users/|/Volumes/|/home/[a-z]" "$stage/GPUInfo/"* >/dev/null 2>&1; then
  grep -a -l -E "/Users/|/Volumes/|/home/[a-z]" "$stage/GPUInfo/"* >&2
  echo "host paths found in the package" >&2
  exit 1
fi
(cd "$stage" && TZ=UTC zip -q -X -r "$archive" GPUInfo)
(cd "$dist" && shasum -a 256 "$name.zip" >> SHA256SUMS)
echo "$archive"

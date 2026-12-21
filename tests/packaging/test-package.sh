#!/bin/sh
# Checks that scripts/package.sh packs only a complete build of exactly the
# committed sources. Runs on a clone of HEAD in a temporary directory with a
# stand-in build (no AROS compiler needed):
#   tests/packaging/test-package.sh
set -u
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/gpuinfo-package-test.XXXXXX")
trap 'rm -rf "$tmp"' EXIT INT TERM
fails=0
check() { if [ "$1" = "$2" ]; then echo "ok    $3"; else echo "FAIL  $3"; fails=$((fails + 1)); fi; }

git clone -q "$repo" "$tmp/r" || exit 2
cd "$tmp/r" || exit 2
build=build/x86_64-abiv1
fake_build() {
  rm -rf "$build"; mkdir -p "$build"
  printf 'program\n' > "$build/GPUInfo"; printf 'probe\n' > "$build/GPUInfoProbe"
  {
    echo "target=x86_64-abiv1"
    echo "source_commit=$(git rev-parse HEAD)"
    echo "source_changes=0"
    for f in GPUInfo GPUInfoProbe; do echo "sha256 $f $(shasum -a 256 "$build/$f" | cut -d' ' -f1)"; done
  } > "$build/BUILDINFO"
}
pack() { rm -rf dist; scripts/package.sh x86_64-abiv1 9 >/dev/null 2>&1; echo $?; }

fake_build
check "$(pack)" 0 "a complete build of HEAD is packed"

fake_build
echo "# changed" >> packaging/Data/gpu-specs.txt
check "$(pack)" 1 "a changed data file is refused"
git checkout -q -- packaging/Data/gpu-specs.txt

fake_build
echo "/* staged */" >> src/gpuinfo.h; git add src/gpuinfo.h
check "$(pack)" 1 "a staged change is refused"
git reset -q --hard

fake_build
echo "x" > src/new.c
check "$(pack)" 1 "an untracked source file is refused"
rm -f src/new.c

fake_build
sed -i.bak 's/^source_commit=.*/source_commit=0000000000000000000000000000000000000000/' "$build/BUILDINFO"
check "$(pack)" 1 "a build of another commit is refused"

fake_build
sed -i.bak 's/^source_changes=.*/source_changes=3/' "$build/BUILDINFO"
check "$(pack)" 1 "a build with uncommitted changes is refused"

fake_build
printf 'other\n' > "$build/GPUInfo"
check "$(pack)" 1 "a binary changed after the build is refused"

fake_build
mkdir -p "$tmp/sdk"
GPUINFO_V1_CC=/usr/bin/false GPUINFO_V1_SDK="$tmp/sdk" scripts/build.sh x86_64-abiv1 >/dev/null 2>&1
check "$?" 1 "a build that fails returns an error"
check "$(pack)" 1 "after a failed build the old files are not packed"

echo "$fails failed"
[ "$fails" = 0 ]

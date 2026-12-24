#!/bin/sh
# GPUInfo on a QEMU q35 machine with PCI Express: two identical virtio GPUs
# behind two root ports, std VGA as the boot display. Starts the AROS x86_64
# ABIv1 system from a copy of its disk (kept unchanged: snapshot=on), runs
# GPUInfo's Shell reports in the guest and checks the JSON on the host.
#
#   tests/q35/run-q35.sh --disk SYSTEM.qcow2 --results-template EMPTY.img \
#       [--build build/x86_64-abiv1] [--out DIR] [--boot-wait 150] \
#       [--topology two|one|bridge|mixed] [--ext-source any|method|attribute]
#
# Topologies (std VGA at 00:01.0 as the boot display in all):
#   two     two identical virtio GPUs, each behind its own root port
#   one     one virtio GPU behind a root port
#   bridge  one virtio GPU behind a PCI Express switch (root port, upstream
#           and downstream switch port), a second one behind a root port
#   mixed   a virtio GPU and a bochs-display behind root ports; the
#           bochs-display carries std VGA's IDs and, there, a PCI Express link
# --ext-source: which pci.hidd path must report the extended configuration
# space: method (pci.hidd 40.14 and later), attribute (older), any.
#
# SYSTEM.qcow2   an AROS x86_64 ABIv1 system disk; never written
# EMPTY.img      an empty MBR disk with one FAT32 partition labelled RESULTS
#                (the guest mounts it as RESULTS:); copied, never written
# Needs qemu-system-x86_64, mtools and python3. Exit 0 when every check
# passes; the reports stay in DIR/results.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
repo=$(CDPATH= cd -- "$here/../.." && pwd)
disk= template= build=$repo/build/x86_64-abiv1 out= boot_wait=150 topology=two ext_source=any
while [ $# -gt 0 ]; do
  case $1 in
    --disk) disk=$2; shift 2 ;;
    --results-template) template=$2; shift 2 ;;
    --build) build=$2; shift 2 ;;
    --out) out=$2; shift 2 ;;
    --boot-wait) boot_wait=$2; shift 2 ;;
    --topology) topology=$2; shift 2 ;;
    --ext-source) ext_source=$2; shift 2 ;;
    *) echo "unknown argument $1" >&2; exit 2 ;;
  esac
done
[ -n "$disk" ] && [ -f "$disk" ] || { echo "--disk: a system disk is needed" >&2; exit 2; }
[ -n "$template" ] && [ -f "$template" ] || { echo "--results-template: an empty RESULTS disk is needed" >&2; exit 2; }
[ -x "$build/GPUInfo" ] || { echo "$build/GPUInfo is missing; build first" >&2; exit 2; }
case $topology in
  two) devs="-device pcie-root-port,id=rp1,bus=pcie.0,chassis=1,slot=1 -device virtio-gpu-pci,bus=rp1
             -device pcie-root-port,id=rp2,bus=pcie.0,chassis=2,slot=2 -device virtio-gpu-pci,bus=rp2" ;;
  one) devs="-device pcie-root-port,id=rp1,bus=pcie.0,chassis=1,slot=1 -device virtio-gpu-pci,bus=rp1" ;;
  bridge) devs="-device pcie-root-port,id=rp1,bus=pcie.0,chassis=1,slot=1 -device x3130-upstream,id=up1,bus=rp1
                -device xio3130-downstream,id=dn1,bus=up1,chassis=3,slot=0 -device virtio-gpu-pci,bus=dn1
                -device pcie-root-port,id=rp2,bus=pcie.0,chassis=2,slot=2 -device virtio-gpu-pci,bus=rp2" ;;
  mixed) devs="-device pcie-root-port,id=rp1,bus=pcie.0,chassis=1,slot=1 -device virtio-gpu-pci,bus=rp1
               -device pcie-root-port,id=rp2,bus=pcie.0,chassis=2,slot=2 -device bochs-display,bus=rp2" ;;
  *) echo "--topology: two, one, bridge or mixed" >&2; exit 2 ;;
esac
case $ext_source in any|method|attribute) ;; *) echo "--ext-source: any, method or attribute" >&2; exit 2 ;; esac
out=${out:-$(mktemp -d "${TMPDIR:-/tmp}/gpuinfo-q35.XXXXXX")}
# earlier results are never overwritten
if [ -e "$out/results" ] || [ -e "$out/work" ]; then
  echo "$out already holds a run (results or work); give another --out" >&2
  exit 2
fi
mkdir -p "$out"
work=$out/work
mkdir -p "$work"
rm -f "$work/serial.log" "$work/qmp.sock"

# Payload and results on one FAT disk: in/ is written here, out/ by the guest
cp "$template" "$work/results.img"
fat="$work/results.img@@512"
cat > "$work/run" <<'SCRIPT'
FailAt 21
MakeDir RESULTS:out
cd RESULTS:in
GPUInfo JSON QUIET REPORT=RESULTS:out/q35.json
Echo "json $RC" >RESULTS:out/rc.txt
GPUInfo QUIET REPORT=RESULTS:out/q35.txt
Echo "text $RC" >>RESULTS:out/rc.txt
GPUInfo CARD >RESULTS:out/card.txt
Echo "card $RC" >>RESULTS:out/rc.txt
GPUInfo SENSORS QUIET REPORT=RESULTS:out/sensors.json
Echo "sensors $RC" >>RESULTS:out/rc.txt
GPUInfo MONITOR DURATION=4 QUIET CSV=RESULTS:out/monitor.csv
Echo "monitor $RC" >>RESULTS:out/rc.txt
Wait 5
Echo "GPUINFO-Q35-DONE" >SER:
SCRIPT
mmd -i "$fat" ::in ::in/Data
mcopy -i "$fat" "$build/GPUInfo" "$work/run" ::in/
mcopy -i "$fat" "$repo/packaging/Data/gpu-specs.txt" ::in/Data/

qemu-system-x86_64 -name gpuinfo-q35 -machine q35,accel=tcg -cpu qemu64 -smp 2 -m 2048 \
  -drive file="$disk",if=ide,index=0,snapshot=on \
  -drive file="$work/results.img",format=raw,if=ide,index=1 \
  -vga std -global VGA.vgamem_mb=64 \
  -netdev user,id=net0 -device rtl8139,netdev=net0 \
  $devs \
  -device qemu-xhci -device usb-tablet \
  -display none -rtc base=localtime -boot c \
  -serial file:"$work/serial.log" -qmp unix:"$work/qmp.sock",server=on,wait=off \
  >"$work/qemu.log" 2>&1 &
qpid=$!
trap 'kill $qpid 2>/dev/null || true' EXIT INT TERM
q() { python3 "$here/qmp.py" "$work/qmp.sock" "$@" >/dev/null; }

echo "booting, waiting $boot_wait s"
sleep "$boot_wait"
# A Shell from Wanderer's menu (Wanderer's Execute Command can stop
# running commands, see the platform note of 2026-12-19)
q click 400 500 800 600
sleep 1
q keys meta_r-w
sleep 8
q type 'Execute RESULTS:in/run'
q keys ret

echo "running the reports"
i=0
until grep -q GPUINFO-Q35-DONE "$work/serial.log" 2>/dev/null; do
  i=$((i + 5))
  if [ $i -gt 900 ]; then
    q shot "$work/timeout.ppm" || true
    echo "no end mark on the serial port after 900 s; screen in $work/timeout.ppm" >&2
    q quit || true
    exit 1
  fi
  sleep 5
done
q shot "$work/end.ppm" || true
q quit || true
wait $qpid 2>/dev/null || true
trap - EXIT INT TERM

mkdir -p "$out/results"
mcopy -s -i "$fat" ::out/ "$out/results/"
python3 "$here/check-q35.py" "$out/results/out" "$topology" "$ext_source"

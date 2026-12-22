# Icon

`gpuinfo.png` and `gpuinfo-selected.png` are the program's icon, 64x64, normal
and selected. They are drawn for GPUInfo to sit next to Gorilla, the default
icon set of AROS, use none of its artwork, and are under the licence of this
repository.

`icon.lua` draws both with Aseprite:

    aseprite -b --script-param outdir=packaging/assets --script packaging/assets/icon.lua

`scripts/package.sh` puts them into `GPUInfo.info` with `scripts/mkicon.py`,
with a 256 KB stack and no fixed position on the desktop.

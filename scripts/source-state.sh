#!/bin/sh
# Lists every change of the files a package is made from that is not in the
# commit: staged, unstaged and untracked ones. Empty output: the package
# inputs are exactly HEAD.
repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
git -C "$repo" status --porcelain --untracked-files=all -- src packaging scripts tests/sensors LICENSE

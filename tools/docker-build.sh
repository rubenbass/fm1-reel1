#!/bin/sh
# SPDX-License-Identifier: MPL-2.0
# Build REEL-1 for the FM-1 inside one linux/amd64 container: the JieLi toolchain runs natively there (Rosetta on
# Apple silicon) and the fonts get Pillow with libraqm, with nothing to install on the Mac but a container runtime.
#   tools/docker-build.sh [--release X.Y]      -> app/build/reel.fwsc
#   JIELI_HOME  where tools/get_toolchain.sh put the toolchain (default ~/.jieli)
#   AC79_SDK    the JieLi AC79 SDK checkout (default ~/fw-AC79_AIoT_SDK)
set -e
cd "$(dirname "$0")/.."
JIELI_HOME="${JIELI_HOME:-$HOME/.jieli}"
AC79_SDK="${AC79_SDK:-$HOME/fw-AC79_AIoT_SDK}"
[ -e "$JIELI_HOME/toolchain" ] || { echo "no toolchain in $JIELI_HOME (base/tools/get_toolchain.sh)"; exit 1; }
[ -f "$AC79_SDK/cpu/wl82/tools/uboot.boot" ] || { echo "no AC79 SDK at $AC79_SDK"; exit 1; }
docker build -q --platform linux/amd64 -t reel1-build tools >/dev/null
exec docker run --rm --platform linux/amd64 \
    -v "$PWD":/work -v "$JIELI_HOME":/opt/jieli-home:ro -v "$AC79_SDK":/opt/ac79:ro -w /work \
    -e JIELI_DOCKER=0 -e JIELI_TOOLCHAIN=/opt/jieli-home/toolchain -e AC79_SDK=/opt/ac79 \
    reel1-build python3 base/tools/build.py app "$@"

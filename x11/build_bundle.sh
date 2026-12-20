#!/bin/bash
# Builds the X11 bundle every container gets at /run/pc-x11: Xwayland (ours, with glamor, DRI3 and GLX, and
# its own Mesa), xwayland-satellite, xkbcomp, the XKB data, dbus-daemon, pc-tray and pc-tray-x11 (the
# system tray), pc-notifications (Linux notifications in Android), pc-portal (the xdg-desktop-portal backend) and
# pc-screencast (its screen casts, with libpipewire's client modules and plugins), pc-a11y (the keyboard monitor for screen readers), pc-x11-kill (ends the app of a hung X11 window) and xdg-open (links and files to Android), with their libraries and their own ld.so, so they run whatever the container's distro and libc. Built in a Fedora
# container (podman): nothing is installed on the host.
#   x11/build_bundle.sh [OUT]      default OUT: <tree>/out/pc-x11
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
TOP=$(cd "$HERE/../../../.." && pwd)
OUT=${1:-$TOP/out/pc-x11}
IMAGE=registry.fedoraproject.org/fedora:43
# The image is pinned by digest in the buildkit's pins/pins.toml ([x11] digest); with no pin (or a TODO value)
# the moving tag above is used, as before. PC_X11_IMAGE overrides both.
PINS=${PC_PINS:-$HOME/android/buildkit/pins/pins.toml}
PINNED=$(sed -n '/^\[x11\]/,/^\[/s/^digest *= *"\(sha256:[0-9a-f]\{64\}\)".*/\1/p' "$PINS" 2>/dev/null | head -1)
RUN_IMAGE=${PC_X11_IMAGE:-${PINNED:+${IMAGE%:*}@$PINNED}}
RUN_IMAGE=${RUN_IMAGE:-$IMAGE}

rm -rf "$OUT.tmp"
mkdir -p "$OUT.tmp"
podman run --rm --network=host -v "$HERE:/src:ro,Z" -v "$(dirname "$HERE")/protocol:/protocol:ro,Z" \
	-v "$OUT.tmp:/out:Z" "$RUN_IMAGE" bash /src/build_in_container.sh
rm -rf "$OUT"
mv "$OUT.tmp" "$OUT"
echo "x11 bundle: $OUT ($(du -sh "$OUT" | cut -f1))"

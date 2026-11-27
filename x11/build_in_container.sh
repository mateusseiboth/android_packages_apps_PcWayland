#!/bin/bash
# Runs inside the Fedora build container (build_bundle.sh). Writes the bundle to /out.
set -euo pipefail
ROOT=/run/pc-x11
XWAYLAND_TAG=xwayland-24.1.15
OUT=/out

# Xwayland's own build dependencies, plus the programs taken as Fedora ships them.
dnf -y -q install dnf-plugins-core git meson ninja-build gcc patchelf binutils >/dev/null
dnf -y -q builddep xorg-x11-server-Xwayland >/dev/null
dnf -y -q install xwayland-satellite xkbcomp xkeyboard-config dbus-daemon >/dev/null

build_xwayland() {
	git -c advice.detachedHead=false clone -q --depth 1 -b "$XWAYLAND_TAG" https://gitlab.freedesktop.org/xorg/xserver.git /build/xserver
	# No glamor: Mesa's GPU drivers would have to match the bundle's libc. Buffers go through shared
	# memory; a distro's own Xwayland, when installed, is used instead and keeps the GPU.
	meson setup /build/xserver/out /build/xserver --prefix="$ROOT" --buildtype=release \
		-Dglamor=false -Dglx=false -Ddri3=false -Ddrm=false -Dlibdecor=false -Dxwayland_ei=false -Dxvfb=false -Dxdmcp=false \
		-Dxkb_dir="$ROOT/share/X11/xkb" -Dxkb_bin_dir="$ROOT/bin" -Dxkb_output_dir=/tmp \
		-Ddefault_font_path=built-ins -Dsecure-rpc=false -Dxselinux=false -Dlibunwind=false \
		-Ddocs=false -Ddevel-docs=false
	ninja -C /build/xserver/out | tail -3
	install -D -m 755 /build/xserver/out/hw/xwayland/Xwayland "$OUT/bin/Xwayland"
}

copy_programs() {
	install -D -m 755 /usr/bin/xwayland-satellite "$OUT/bin/xwayland-satellite"
	install -D -m 755 /usr/bin/xkbcomp "$OUT/bin/xkbcomp"
	install -D -m 755 /usr/bin/dbus-daemon "$OUT/bin/dbus-daemon"
	mkdir -p "$OUT/share/X11" "$OUT/share/dbus-1"
	cp -rL /usr/share/X11/xkb "$OUT/share/X11/xkb"
	cp -L /usr/share/dbus-1/session.conf "$OUT/share/dbus-1/session.conf"
	# The system bus: the same dbus-daemon under its own name, so pc-containerd tells it from the
	# session's, with our configuration. A copy, not a link: the image takes regular files only.
	install -D -m 755 /usr/bin/dbus-daemon "$OUT/bin/pc-system-bus"
	install -m 644 /src/system-bus.conf "$OUT/share/dbus-1/system.conf"
}

# Every library the programs load, the C library and its loader included, as plain files.
copy_libraries() {
	mkdir -p "$OUT/lib"
	for program in "$OUT"/bin/*; do
		ldd "$program" | awk '/=> \//{print $3} /^\s*\/.*ld-linux/{print $1}'
	done | sort -u | while read -r lib; do
		cp -L "$lib" "$OUT/lib/$(basename "$lib")"
	done
}

point_at_the_bundle() {
	for program in "$OUT"/bin/*; do
		patchelf --set-interpreter "$ROOT/lib/ld-linux-x86-64.so.2" --set-rpath "$ROOT/lib" "$program"
	done
	for lib in "$OUT"/lib/*.so*; do
		case "$(basename "$lib")" in ld-linux-*) continue ;; esac
		patchelf --set-rpath "$ROOT/lib" "$lib"
	done
}

build_xwayland
copy_programs
copy_libraries
point_at_the_bundle
strip --strip-unneeded "$OUT"/bin/* 2>/dev/null || true

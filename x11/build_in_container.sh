#!/bin/bash
# Runs inside the Fedora build container (build_bundle.sh), with x11 at /src and protocol at /protocol.
# Writes the bundle to /out.
set -euo pipefail
ROOT=/run/pc-x11
XWAYLAND_TAG=xwayland-24.1.15
OUT=/out

# Xwayland's own build dependencies, plus the programs taken as Fedora ships them.
dnf -y -q install dnf-plugins-core git meson ninja-build gcc patchelf binutils >/dev/null
dnf -y -q builddep xorg-x11-server-Xwayland >/dev/null
dnf -y -q install xwayland-satellite xkbcomp xkeyboard-config dbus-daemon >/dev/null
# Mesa for Xwayland's glamor (GPU drawing, DRI3, GLX): EGL through glvnd, GBM and every Gallium driver.
dnf -y -q install mesa-dri-drivers mesa-libEGL mesa-libgbm libglvnd-egl >/dev/null
# pc-tray (sd-bus and a Wayland client), pc-tray-x11 (xcb), pc-notifications and pc-portal (sd-bus).
dnf -y -q install gcc-c++ make pkgconf-pkg-config systemd-devel wayland-devel libxcb-devel >/dev/null
# pc-screencast (a PipeWire client): libpipewire, its client modules, SPA's plugins and client.conf.
dnf -y -q install pipewire-devel pipewire-libs >/dev/null

build_xwayland() {
	git -c advice.detachedHead=false clone -q --depth 1 -b "$XWAYLAND_TAG" https://gitlab.freedesktop.org/xorg/xserver.git /build/xserver
	# Everything on: glamor draws on the GPU and gives clients DRI3 and GLX, so OpenGL apps (Steam, games,
	# browsers) run accelerated with the container's own Mesa. Xwayland's own Mesa comes in the bundle.
	meson setup /build/xserver/out /build/xserver --prefix="$ROOT" --buildtype=release \
		-Dglamor=true -Dglx=true -Ddri3=true -Ddrm=true -Dlibdecor=false -Dxwayland_ei=false -Dxvfb=false -Dxdmcp=false \
		-Dxkb_dir="$ROOT/share/X11/xkb" -Dxkb_bin_dir="$ROOT/bin" -Dxkb_output_dir=/tmp \
		-Ddefault_font_path=built-ins -Dsecure-rpc=false -Dxselinux=false -Dlibunwind=false \
		-Ddocs=false -Ddevel-docs=false
	ninja -C /build/xserver/out | tail -3
	install -D -m 755 /build/xserver/out/hw/xwayland/Xwayland "$OUT/bin/Xwayland.bin"
}

# Xwayland's entry: points the bundle's Mesa at its own drivers, then runs the real Xwayland. The paths
# stay in Xwayland's environment only; the container's apps keep their distro's Mesa.
build_launcher() {
	cat > /build/launcher.c <<EOF
#include <stdlib.h>
#include <unistd.h>
int main(int argc, char **argv)
{
	(void)argc;
	setenv("LIBGL_DRIVERS_PATH", "$ROOT/lib/dri", 1);
	setenv("GBM_BACKENDS_PATH", "$ROOT/lib/gbm", 1);
	setenv("__EGL_VENDOR_LIBRARY_DIRS", "$ROOT/share/glvnd/egl_vendor.d", 1);
	execv("$ROOT/bin/Xwayland.bin", argv);
	return 127;
}
EOF
	gcc -O2 -Wall -Werror -o "$OUT/bin/Xwayland" /build/launcher.c
}

# The tray, the notifications and the portal of every container session. /src is read-only: it builds in /build.
# pc-screencast goes in apart, behind its launcher (build_screencast).
build_tray() {
	for program in pc-tray pc-tray-x11 pc-notifications pc-portal pc-a11y; do
		make -C "/src/$program" PROTOCOL_DIR=/protocol OUT="/build/$program"
		install -D -m 755 "/build/$program/$program" "$OUT/bin/$program"
	done
	# Ends the X11 app of a hung window (PcWayland's "Close app"): its pid is _NET_WM_PID.
	make -C /src/pc-x11-kill OUT=/build/pc-x11-kill
	install -D -m 755 /build/pc-x11-kill/pc-x11-kill "$OUT/bin/pc-x11-kill"
}

# The ScreenCast portal's producer (x11/pc-screencast; pc-portal starts it). Its launcher points the bundle's
# libpipewire at the bundle's modules, SPA plugins and client.conf, as Xwayland's points its Mesa at the bundle's;
# the container's own PipeWire is the server it talks to. The paths stay in pc-screencast's environment only.
build_screencast() {
	make -C /src/pc-screencast OUT=/build/pc-screencast
	install -D -m 755 /build/pc-screencast/pc-screencast "$OUT/bin/pc-screencast.bin"
	cat > /build/screencast-launcher.c <<EOF
#include <stdlib.h>
#include <unistd.h>
int main(int argc, char **argv)
{
	(void)argc;
	setenv("PIPEWIRE_MODULE_DIR", "$ROOT/lib/pipewire-0.3", 1);
	setenv("SPA_PLUGIN_DIR", "$ROOT/lib/spa-0.2", 1);
	setenv("PIPEWIRE_CONFIG_DIR", "$ROOT/share/pipewire", 1);
	execv("$ROOT/bin/pc-screencast.bin", argv);
	return 127;
}
EOF
	gcc -O2 -Wall -Werror -o "$OUT/bin/pc-screencast" /build/screencast-launcher.c
}

# Mesa as Fedora ships it: glvnd's libEGL, Mesa's EGL vendor, GBM with its DRI backend, and the Gallium
# drivers (radeonsi, iris, crocus, i915, nouveau, r600, r300, virgl, llvmpipe).
copy_mesa() {
	mkdir -p "$OUT/lib/dri" "$OUT/lib/gbm" "$OUT/share/glvnd/egl_vendor.d"
	cp -L /usr/lib64/libEGL.so.1 /usr/lib64/libEGL_mesa.so.0 /usr/lib64/libgbm.so.1 "$OUT/lib/"
	cp -L /usr/lib64/libgallium-*.so "$OUT/lib/"
	for driver in /usr/lib64/dri/*_dri.so; do cp -L "$driver" "$OUT/lib/dri/"; done
	cp -L /usr/lib64/gbm/*.so "$OUT/lib/gbm/"
	cp -L /usr/share/glvnd/egl_vendor.d/50_mesa.json "$OUT/share/glvnd/egl_vendor.d/"
}

# What a PipeWire client loads at run time, as Fedora ships it: the modules client.conf names (one it marks
# ifexists may be missing), SPA's support and converters (client.conf's context.spa-libs), and client.conf itself.
copy_pipewire() {
	local conf=/usr/share/pipewire/client.conf module plugin lib
	mkdir -p "$OUT/lib/pipewire-0.3" "$OUT/lib/spa-0.2" "$OUT/share/pipewire"
	install -m 644 "$conf" "$OUT/share/pipewire/client.conf"
	for module in $(sed -n 's/^[[:space:]]*{[[:space:]]*name = libpipewire-module-\([a-z0-9-]*\).*/\1/p' "$conf"); do
		[ -e "/usr/lib64/pipewire-0.3/libpipewire-module-$module.so" ] || continue
		cp -L "/usr/lib64/pipewire-0.3/libpipewire-module-$module.so" "$OUT/lib/pipewire-0.3/"
	done
	for plugin in support videoconvert audioconvert; do cp -rL "/usr/lib64/spa-0.2/$plugin" "$OUT/lib/spa-0.2/"; done
	for lib in /usr/lib64/spa-0.2/*.so; do
		[ -e "$lib" ] || continue
		cp -L "$lib" "$OUT/lib/spa-0.2/"
	done
	# A stream needs these three: a client.conf that names other ones is a PipeWire this script does not know.
	for module in protocol-native client-node adapter; do
		[ -e "$OUT/lib/pipewire-0.3/libpipewire-module-$module.so" ] || { echo "no libpipewire-module-$module" >&2; exit 1; }
	done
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

# Every library the programs and Mesa load, the C library and its loader included, as plain files.
copy_libraries() {
	mkdir -p "$OUT/lib"
	for object in "$OUT"/bin/* "$OUT"/lib/*.so* "$OUT"/lib/dri/*.so "$OUT"/lib/gbm/*.so "$OUT"/lib/pipewire-0.3/*.so \
		"$OUT"/lib/spa-0.2/*.so "$OUT"/lib/spa-0.2/*/*.so; do
		ldd "$object" 2>/dev/null | awk '/=> \//{print $3} /^\s*\/.*ld-linux/{print $1}'
	done | sort -u | while read -r lib; do
		[ -e "$OUT/lib/$(basename "$lib")" ] || cp -L "$lib" "$OUT/lib/$(basename "$lib")"
	done
}

point_at_the_bundle() {
	for program in "$OUT"/bin/*; do
		patchelf --set-interpreter "$ROOT/lib/ld-linux-x86-64.so.2" --set-rpath "$ROOT/lib" "$program"
	done
	for lib in "$OUT"/lib/*.so* "$OUT"/lib/dri/*.so "$OUT"/lib/gbm/*.so "$OUT"/lib/pipewire-0.3/*.so \
		"$OUT"/lib/spa-0.2/*.so "$OUT"/lib/spa-0.2/*/*.so; do
		case "$(basename "$lib")" in ld-linux-*) continue ;; esac
		patchelf --set-rpath "$ROOT/lib" "$lib"
	done
}

# The "=== x11 stage N/M" lines are what pcbuild reads for the progress bar.
STAGES=10
stage() { echo "=== x11 stage $1/$STAGES $2"; }
stage 1 xwayland; build_xwayland
stage 2 launcher; build_launcher
stage 3 tray; build_tray; build_screencast
stage 4 programs; copy_programs
stage 5 mesa; copy_mesa
stage 6 pipewire; copy_pipewire
stage 7 libraries; copy_libraries
stage 8 strip
# Before patchelf: strip rewrites the sections patchelf moved, and the loader then finds no symbol versions.
strip --strip-unneeded "$OUT"/bin/* 2>/dev/null || true
stage 9 patchelf
point_at_the_bundle
stage 10 data-and-pins
# Scripts after the ELF steps: patchelf refuses them. xdg-open sends links and files to Android.
install -m 755 /src/xdg-open "$OUT/bin/xdg-open"
# The portal's data: xdg-desktop-portal's backends and portals.conf (XDG_DESKTOP_PORTAL_DIR), pc-portal's D-Bus
# activation, and the "Android" entry that OpenURI falls back to (XDG_DATA_DIRS ends with the bundle's share).
install -D -m 644 -t "$OUT/share/xdg-desktop-portal/portals" /src/portal/capivaos.portal /src/portal/gnome-keyring.portal \
	/src/portal/capivaos-portals.conf
install -D -m 644 -t "$OUT/share/dbus-1/services" /src/portal/org.freedesktop.impl.portal.desktop.capivaos.service \
	/src/a11y/org.freedesktop.a11y.Manager.service
install -D -m 644 -t "$OUT/share/applications" /src/portal/capivaos-android.desktop
# What dnf installed in this container, for pcbuild verify (the Fedora tag moves, so the NEVRA list is the record).
rpm -qa --qf '%{NAME}-%{VERSION}-%{RELEASE}.%{ARCH}\n' | LC_ALL=C sort > "$OUT/.pins"

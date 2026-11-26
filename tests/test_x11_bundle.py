"""The X11 bundle (x11/build_bundle.sh) runs in any container, whatever its distro and libc.

Every program and library is loaded by the bundle's own ld.so and finds its libraries in the bundle, so
nothing of the container's /usr is needed. Skipped until the bundle is built (out/pc-x11 by default,
PC_X11_BUNDLE to pick another)."""

import os
import subprocess
import unittest
from pathlib import Path

ROOT = "/run/pc-x11"
BUNDLE = Path(os.environ.get("PC_X11_BUNDLE", Path(__file__).resolve().parents[4] / "out/pc-x11"))
LOADER = f"{ROOT}/lib/ld-linux-x86-64.so.2"
PROGRAMS = ("Xwayland", "xwayland-satellite", "xkbcomp", "dbus-daemon")


def read_dynamic(path):
    """(interpreter, rpath, needed) of an ELF file, or None when it is not a dynamic ELF."""
    # LC_ALL=C: readelf translates its headings, and they are what is parsed.
    out = subprocess.run(["readelf", "-d", "-l", str(path)], capture_output=True, text=True,
                         env={**os.environ, "LC_ALL": "C"}).stdout
    if "Dynamic section" not in out:
        return None
    interp = next((l.split(":", 1)[1].strip(" ]") for l in out.splitlines()
                   if "Requesting program interpreter" in l), None)
    rpath = next((l.split("[", 1)[1].rstrip("]") for l in out.splitlines() if "(RUNPATH)" in l
                  or "(RPATH)" in l), None)
    needed = [l.split("[", 1)[1].rstrip("]") for l in out.splitlines() if "(NEEDED)" in l]
    return interp, rpath, needed


@unittest.skipUnless(BUNDLE.is_dir(), "the X11 bundle is not built")
class X11BundleTest(unittest.TestCase):
    def test_has_every_program(self):
        for name in PROGRAMS:
            self.assertTrue((BUNDLE / "bin" / name).is_file(), name)

    def test_programs_use_the_bundle_loader(self):
        for name in PROGRAMS:
            interp, rpath, _ = read_dynamic(BUNDLE / "bin" / name)
            self.assertEqual(interp, LOADER, name)
            self.assertEqual(rpath, f"{ROOT}/lib", name)

    def test_every_needed_library_is_in_the_bundle(self):
        files = [p for p in (BUNDLE / "bin").iterdir()] + [p for p in (BUNDLE / "lib").iterdir() if p.is_file()]
        for path in files:
            info = read_dynamic(path)
            if info is None:
                continue
            for lib in info[2]:
                self.assertTrue((BUNDLE / "lib" / lib).exists(), f"{path.name} needs {lib}")

    def test_xwayland_has_no_gpu_libraries(self):
        # Without glamor: Mesa's drivers would have to match the bundle's libc.
        _, _, needed = read_dynamic(BUNDLE / "bin" / "Xwayland")
        for lib in ("libGL.so.1", "libgbm.so.1", "libepoxy.so.0", "libEGL.so.1"):
            self.assertNotIn(lib, needed)

    def test_keyboard_data_is_in_the_bundle(self):
        self.assertTrue((BUNDLE / "share/X11/xkb/rules/evdev").is_file())


if __name__ == "__main__":
    unittest.main()

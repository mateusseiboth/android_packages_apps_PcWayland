"""The bundle's xdg-desktop-portal backends (x11/portal) load in every distro's xdg-desktop-portal.

Before 1.17 the frontend had no portals.conf and refused a .portal file without UseIn ("Key file does not have key
UseIn"): Ubuntu 22.04 (1.14) and Debian 12 (1.16) then had no backend at all, not even Settings (#794). Newer ones
take capivaos-portals.conf and ignore UseIn."""

import configparser
import unittest
from pathlib import Path

PORTALS = Path(__file__).resolve().parents[1] / "x11/portal"
DESKTOP = "CapivaOS"


def read_portal(path):
    parser = configparser.ConfigParser(interpolation=None)
    parser.optionxform = str
    parser.read(path)
    return parser["portal"]


class PortalFilesTest(unittest.TestCase):
    def test_every_backend_is_used_in_the_session_desktop(self):
        files = sorted(PORTALS.glob("*.portal"))
        self.assertTrue(files)
        for path in files:
            use_in = [d for d in read_portal(path).get("UseIn", "").split(";") if d]
            self.assertIn(DESKTOP, use_in, path.name)

    def test_capivaos_serves_settings(self):
        interfaces = read_portal(PORTALS / "capivaos.portal")["Interfaces"].split(";")
        self.assertIn("org.freedesktop.impl.portal.Settings", interfaces)


if __name__ == "__main__":
    unittest.main()

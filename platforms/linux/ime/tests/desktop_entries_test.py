#!/usr/bin/env python3
"""Every start menu entry of an installation starts a program of that installation."""
import configparser
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

BUILD = Path(sys.argv.pop(1))


class DesktopEntries(unittest.TestCase):
    def test_entries(self):
        with tempfile.TemporaryDirectory(prefix="xsime-entries-") as directory:
            subprocess.run(["cmake", "--install", str(BUILD)], env={**os.environ, "DESTDIR": directory},
                           check=True, stdout=subprocess.DEVNULL)
            entries = sorted(Path(directory).rglob("applications/*.desktop"))
            self.assertGreaterEqual(len(entries), 4)
            names, schemes = [], []
            for path in entries:
                with self.subTest(path.name):
                    prefix = path.parents[2]
                    file = configparser.ConfigParser(interpolation=None, delimiters="=")
                    file.optionxform = str
                    file.read(path, encoding="utf-8")
                    entry = file["Desktop Entry"]
                    self.assertEqual(entry["Type"], "Application")
                    self.assertTrue(entry["Name"] and entry["Name[zh_CN]"])
                    names += [entry["Name"], entry["Name[zh_CN]"]] if entry["Name"] != entry["Name[zh_CN]"] else [entry["Name"]]
                    self.assertTrue(entry["Categories"].endswith(";"))
                    program, *words = shlex.split(entry["Exec"])
                    self.assertTrue(os.access(prefix / "bin" / program, os.X_OK), f"{program} is not installed")
                    fields = [word for word in words if "%" in word]
                    # Only the entry that takes an address is given one, and it is in no menu.
                    self.assertEqual(fields, ["%u"] if entry.get("MimeType") else [], "unknown field code")
                    self.assertTrue(entry.get("NoDisplay") == "true" or not entry.get("MimeType"))
                    schemes += entry.get("MimeType", "").split(";")
                    self.assertTrue(list(prefix.glob(f"share/icons/hicolor/*/apps/{entry['Icon']}.*")), "no icon")
                    if program == "rimes-launch":
                        usage = subprocess.run([BUILD / "runtime" / program, "--help"], stdout=subprocess.PIPE, text=True, check=True).stdout
                        self.assertTrue(all(word in usage for word in words), usage)
                    if shutil.which("desktop-file-validate"):
                        checked = subprocess.run(["desktop-file-validate", path], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
                        self.assertEqual(checked.returncode, 0, checked.stdout)
            self.assertEqual(len(names), len(set(names)), "two entries of one name")
            self.assertEqual([scheme for scheme in schemes if scheme], ["x-scheme-handler/xsime"])


if __name__ == "__main__":
    unittest.main()

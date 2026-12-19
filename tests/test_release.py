# SPDX-License-Identifier: BSD-3-Clause
"""Offline checks for tag validation and package upgrade ordering."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import check_release as release


class ReleaseTests(unittest.TestCase):
    def test_tags(self):
        for tag in ("0.0.0", "0.0.1", "1.10.99", "10.20.30"):
            self.assertTrue(release.TAG.fullmatch(tag), tag)
        for tag in ("", "0", "1.2", "1.2.3.4", "1x2x3", "01.2.3", "0.00.1", "0.1.01",
                    "v1.2.3", "1.2.3-1", "1.2.3+meta", "1.2.3\n", " 1.2.3", "1.2.３",
                    "x/1.2.3", "1.2.3;true"):
            self.assertIsNone(release.TAG.fullmatch(tag), tag)

    def test_sources(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            files = {
                "include/shizc.h": '#define SHIZC_VERSION "0.2.0"',
                "debian/changelog": "shizc (0.2.0) unstable\nshizc (0.1.9-3) unstable",
                "NOTICE": "shizc 0.2.0",
                "CHANGELOG.md": "# Changes\n\n## 0.2.0 (2026-01-01)",
                "data/shizc.xml.in": "<component><version>0.2.0</version></component>",
            }
            for name, text in files.items():
                (root / name).parent.mkdir(exist_ok=True)
                (root / name).write_text(text)
            release.check_source("0.2.0", root)
            for name, text in files.items():
                with self.subTest(name=name):
                    (root / name).write_text(text.replace("0.2.0", "0.2.1"))
                    with self.assertRaises(ValueError):
                        release.check_source("0.2.0", root)
                    (root / name).write_text(text)
            (root / "debian/changelog").write_text("shizc (0.2.0) stable\nshizc (0.2.0-1) stable")
            with self.assertRaises(ValueError):
                release.check_source("0.2.0", root)

    def test_previous(self):
        def row(version, revision="", arch="amd64", draft=False, prerelease=False):
            return dict(tag_name=version, draft=draft, prerelease=prerelease,
                        assets=[dict(name=f"shizc_{version}{revision}_{arch}.deb")])
        rows = [row("0.1.11", arch="arm64"), row("0.1.11", draft=True),
                row("0.1.11", prerelease=True), row("v0.1.10")]
        self.assertIsNone(release.previous_asset("0.1.11", rows))
        rows.extend([row("0.1.10", "-2"), row("0.1.9"), row("0.1.10", "-10")])
        self.assertEqual(release.previous_asset("0.1.11", rows)[0], "0.1.10-10")
        for tag in ("0.1.10", "0.1.9", "0.1.8"):
            with self.assertRaises(ValueError):
                release.previous_asset(tag, rows)


if __name__ == "__main__":
    unittest.main()

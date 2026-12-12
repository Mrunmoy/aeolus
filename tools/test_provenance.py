#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Mrunmoy <mrunmoy@gmail.com>

import json
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
SCRIPT = REPO_ROOT / "tools" / "generate_provenance.py"


class ProvenanceTest(unittest.TestCase):
    def test_package_provenance_roundtrip_and_tamper_detection(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            pkg_dir = Path(td) / "pkg"
            pkg_dir.mkdir()
            (pkg_dir / "libaeolus_core.a").write_bytes(b"fake-archive-bytes")
            (pkg_dir / "aeolus.hpp").write_text("// header\n", encoding="utf-8")
            manifest = pkg_dir / "PROVENANCE.json"

            subprocess.run(
                [
                    "python3",
                    str(SCRIPT),
                    "--mode",
                    "package",
                    "--repo-root",
                    str(REPO_ROOT),
                    "--version",
                    "0.1.1",
                    "--commit",
                    "a" * 40,
                    "--target",
                    "linux-x86_64",
                    "--preset",
                    "host-minsizerel",
                    "--build-type",
                    "MinSizeRel",
                    "--compiler",
                    "c++",
                    "--dir",
                    str(pkg_dir),
                    "--output",
                    str(manifest),
                ],
                check=True,
            )

            data = json.loads(manifest.read_text(encoding="utf-8"))
            self.assertEqual(data["schema_version"], "1.0")
            self.assertEqual(data["version"], "0.1.1")
            self.assertEqual(data["source"]["commit_sha"], "a" * 40)
            self.assertTrue(len(data["source"]["embedded_runtime_sha256"]) == 64)
            self.assertEqual(len(data["files"]), 2)
            self.assertIn("physical_silicon_stm32f407", data["qualification"])

            # Valid verification passes.
            res = subprocess.run(
                ["python3", str(SCRIPT), "--verify", str(manifest), "--dir", str(pkg_dir)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(res.returncode, 0, res.stderr)

            # Tampering with a file must fail verification.
            (pkg_dir / "aeolus.hpp").write_text("// tampered\n", encoding="utf-8")
            bad = subprocess.run(
                ["python3", str(SCRIPT), "--verify", str(manifest), "--dir", str(pkg_dir)],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(bad.returncode, 0)


if __name__ == "__main__":
    unittest.main()

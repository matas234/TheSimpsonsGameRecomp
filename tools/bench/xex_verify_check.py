#!/usr/bin/env python3
"""Verify launcher XEX identity checks reject truncated, corrupt, modified, and wrong-region XEXs."""

import hashlib
import importlib.util
import shutil
import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock


def build_synthetic_xex2(
    *,
    title_id: int = 0x45410809,
    image_base: int = 0x82000000,
    image_size: int = 0x00EC0000,
    entry_point: int = 0x82432280,
    total_size: int = 0x400,
) -> bytes:
    """Build a minimal structurally valid XEX2 header + payload for unit testing."""
    header_size = 0x200
    opt_headers = [
        (0x00010100, entry_point),  # ENTRY_POINT
        (0x00010201, image_base),   # IMAGE_BASE_ADDRESS
        (0x00040006, 0x100),        # EXECUTION_INFO offset
    ]
    security_offset = 0x140
    buf = bytearray(max(total_size, header_size))
    struct.pack_into(
        ">4sIIIII",
        buf,
        0,
        b"XEX2",
        1,
        header_size,
        0,
        security_offset,
        len(opt_headers),
    )
    for idx, (key, val) in enumerate(opt_headers):
        struct.pack_into(">II", buf, 24 + idx * 8, key, val)
    # Execution info: media_id(4), version(4), base_version(4), title_id(4)
    struct.pack_into(">IIII", buf, 0x100, 0, 0, 0, title_id)
    # Security info: header_size(4), image_size(4)
    struct.pack_into(">II", buf, security_offset, 0x184, image_size)
    return bytes(buf[:total_size])


class XexVerificationTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.root = tempfile.TemporaryDirectory(prefix="simpsons-xex-check-")
        launcher = Path(cls.root.name) / "launcher"
        launcher.mkdir()
        source = Path(__file__).resolve().parents[2] / "launcher" / "launcher.py"
        shutil.copyfile(source, launcher / "launcher.py")
        if str(source.parent) not in sys.path:
            sys.path.insert(0, str(source.parent))
        spec = importlib.util.spec_from_file_location("xex_check_launcher", launcher / "launcher.py")
        cls.app = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cls.app)

    @classmethod
    def tearDownClass(cls):
        cls.root.cleanup()

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(dir=self.root.name)
        self.addCleanup(self.tmp.cleanup)
        self.xex = Path(self.tmp.name) / "default.xex"

    def test_missing_xex_rejected(self):
        ok, err = self.app.verify_xex_file(self.xex)
        self.assertFalse(ok)
        self.assertIn("missing", err.lower())

    def test_garbage_non_xex_rejected(self):
        self.xex.write_bytes(b"NOT_AN_XEX_FILE" * 16)
        ok, err = self.app.verify_xex_file(self.xex)
        self.assertFalse(ok)
        self.assertIn("corrupted or truncated", err.lower())

    def test_truncated_xex2_header_rejected(self):
        # Claims header_size = 0x3000 inside a 64-byte file.
        data = build_synthetic_xex2(total_size=0x400)[:64]
        self.xex.write_bytes(data)
        ok, err = self.app.verify_xex_file(self.xex)
        self.assertFalse(ok)
        self.assertIn("corrupted or truncated", err.lower())

    def test_wrong_title_id_rejected(self):
        self.xex.write_bytes(build_synthetic_xex2(title_id=0x4D5307E6))
        ok, err = self.app.verify_xex_file(self.xex)
        self.assertFalse(ok)
        self.assertIn("not The Simpsons Game", err)
        self.assertIn("0x4D5307E6", err)

    def test_truncated_size_rejected(self):
        self.xex.write_bytes(build_synthetic_xex2(total_size=0x400))
        ok, err = self.app.verify_xex_file(self.xex)
        self.assertFalse(ok)
        self.assertIn("truncated", err.lower())

    def test_eu_region_layout_mismatch_rejected(self):
        data = build_synthetic_xex2(image_size=0x00EE0000, total_size=0x400)
        self.xex.write_bytes(data)
        with mock.patch.object(self.app, "EXPECTED_XEX_SIZE", len(data)):
            ok, err = self.app.verify_xex_file(self.xex)
        self.assertFalse(ok)
        self.assertIn("Unsupported region", err)

    def test_modified_byte_sha256_mismatch_rejected(self):
        valid = build_synthetic_xex2(total_size=0x400)
        expected_sha = hashlib.sha256(valid).hexdigest()
        modified = bytearray(valid)
        modified[-1] ^= 0x01
        self.xex.write_bytes(bytes(modified))
        with mock.patch.object(self.app, "EXPECTED_XEX_SIZE", len(valid)), \
                mock.patch.object(self.app, "EXPECTED_XEX_SHA256", expected_sha):
            ok, err = self.app.verify_xex_file(self.xex)
        self.assertFalse(ok)
        self.assertIn("SHA-256", err)

    def test_exact_match_accepted(self):
        valid = build_synthetic_xex2(total_size=0x400)
        expected_sha = hashlib.sha256(valid).hexdigest()
        self.xex.write_bytes(valid)
        with mock.patch.object(self.app, "EXPECTED_XEX_SIZE", len(valid)), \
                mock.patch.object(self.app, "EXPECTED_XEX_SHA256", expected_sha):
            ok, err = self.app.verify_xex_file(self.xex)
        self.assertTrue(ok, msg=err)
        self.assertEqual(err, "")

    def test_real_extracted_xex_if_present(self):
        real_xex = Path(__file__).resolve().parents[2] / "extracted" / "default.xex"
        if not real_xex.is_file():
            self.skipTest("extracted/default.xex not present in CI")
        ok, err = self.app.verify_xex_file(real_xex)
        self.assertTrue(ok, msg=err)


if __name__ == "__main__":
    unittest.main(verbosity=2)

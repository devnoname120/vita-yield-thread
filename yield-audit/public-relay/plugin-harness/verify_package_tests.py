#!/usr/bin/env python3
import hashlib
import struct
import tempfile
import unittest
import warnings
import zipfile
from pathlib import Path

import verify_package


def make_sfo(values: dict[str, str]) -> bytes:
    keys = bytearray()
    data = bytearray()
    entries = []
    for key, value in values.items():
        key_offset = len(keys)
        keys.extend(key.encode("ascii") + b"\0")
        encoded = value.encode("utf-8") + b"\0"
        data_offset = len(data)
        data.extend(encoded)
        while len(data) % 4:
            data.append(0)
        entries.append((key_offset, 0x0204, len(encoded), len(encoded), data_offset))
    key_table = 20 + 16 * len(entries)
    data_table = key_table + len(keys)
    return (
        struct.pack("<4sIIII", b"\0PSF", 0x101, key_table, data_table, len(entries))
        + b"".join(struct.pack("<HHIII", *entry) for entry in entries)
        + bytes(keys)
        + bytes(data)
    )


def make_vpk(path: Path, entries: list[tuple[str, bytes]]) -> None:
    with warnings.catch_warnings():
        warnings.simplefilter("ignore", UserWarning)
        with zipfile.ZipFile(path, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for name, data in entries:
                archive.writestr(name, data)


class VerifyPluginPackageTests(unittest.TestCase):
    def test_plugin_import_records_require_weak_deferred_imports(self):
        weak = b"".join(
            struct.pack("<IIII", 0x00010008, verify_package.PLUGIN_LIBRARY_NID,
                        nid, verify_package.VITA_STUB_TRAILER)
            for nid in verify_package.PLUGIN_FUNCTION_NIDS
        )
        result = verify_package.verify_plugin_import_records(weak)
        self.assertEqual(result["library_nid"], "0x27698507")
        self.assertEqual(result["weak_functions"], len(verify_package.PLUGIN_FUNCTION_NIDS))

        strong = bytearray(weak)
        struct.pack_into("<I", strong, 0, 0x00010000)
        with self.assertRaisesRegex(ValueError, "strong plugin import"):
            verify_package.verify_plugin_import_records(bytes(strong))

        with self.assertRaisesRegex(ValueError, "missing plugin imports"):
            verify_package.verify_plugin_import_records(weak[:-16])

        with self.assertRaisesRegex(ValueError, "duplicate plugin import"):
            verify_package.verify_plugin_import_records(weak + weak[:16])

    def test_deployment_marker_check_ignores_numeric_source_hashes(self):
        verify_package.verify_no_deployment_markers(
            b"ceda1872d0271109066ff8a0258d2133883ec70b16c43945f106ad15991c4356"
        )
        for marker in (b"192.168.1.146", b"ftp://vita/eboot.bin", b"curl -q -T file"):
            with self.subTest(marker=marker):
                with self.assertRaisesRegex(ValueError, "deployment marker"):
                    verify_package.verify_no_deployment_markers(marker)

    def test_velf_descriptor_preserves_weak_plugin_import(self):
        descriptor = bytearray(0x34)
        struct.pack_into("<HHHH", descriptor, 0, 0x34, 1, 0x8,
                         len(verify_package.HARNESS_PLUGIN_FUNCTION_NIDS))
        struct.pack_into("<I", descriptor, 0x10, verify_package.PLUGIN_LIBRARY_NID)
        result = verify_package.verify_velf_plugin_import_descriptor(bytes(descriptor))
        self.assertEqual(result["flags"], "0x0008")
        self.assertEqual(result["function_count"], 5)

        struct.pack_into("<H", descriptor, 4, 0)
        with self.assertRaisesRegex(ValueError, "strong VELF plugin import"):
            verify_package.verify_velf_plugin_import_descriptor(bytes(descriptor))

        struct.pack_into("<H", descriptor, 4, 0x8)
        struct.pack_into("<H", descriptor, 6, 4)
        with self.assertRaisesRegex(ValueError, "function count"):
            verify_package.verify_velf_plugin_import_descriptor(bytes(descriptor))

    def test_embedded_identity_check(self):
        plugin = "a" * 64
        harness = "b" * 64
        verify_package.verify_embedded_identities(
            f"x{plugin}y{harness}z".encode(),
            {"plugin": plugin, "harness": harness},
        )
        with self.assertRaises(ValueError):
            verify_package.verify_embedded_identities(
                harness.encode(), {"plugin": plugin, "harness": harness}
            )
        with self.assertRaises(ValueError):
            verify_package.verify_embedded_identities(
                b"not-a-hash", {"plugin": "not-a-hash"}
            )

    def test_harness_source_identity_uses_declared_order(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "plugin-harness"
            root.mkdir()
            material = bytearray()
            for relative in verify_package.RUNTIME_SOURCE_PATHS:
                path = (root / relative).resolve()
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text(relative, encoding="utf-8")
                digest = hashlib.sha256(relative.encode()).hexdigest()
                material.extend(digest.encode("ascii") + b"|")
            identity, hashes = verify_package.harness_source_identity(root)
            self.assertEqual(identity, hashlib.sha256(material).hexdigest())
            self.assertEqual(list(hashes), list(verify_package.RUNTIME_SOURCE_PATHS))

    def test_valid_archive_and_sfo(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self_bytes = b"SELF"
            sfo = make_sfo({
                "TITLE_ID": "VYRP00001",
                "TITLE": "Vita Yield Plugin Test",
                "APP_VER": "01.00",
            })
            vpk = root / "test.vpk"
            make_vpk(vpk, [("sce_sys/param.sfo", sfo), ("eboot.bin", self_bytes)])
            result = verify_package.inspect_vpk(vpk, self_bytes)
            self.assertEqual(result["entries"], ["eboot.bin", "sce_sys/param.sfo"])
            self.assertEqual(result["sfo"]["TITLE_ID"], "VYRP00001")

    def test_rejects_bad_archive_shapes(self):
        sfo = make_sfo({
            "TITLE_ID": "VYRP00001",
            "TITLE": "Vita Yield Plugin Test",
            "APP_VER": "01.00",
        })
        cases = [
            [("../escape", b"x"), ("sce_sys/param.sfo", sfo), ("eboot.bin", b"SELF")],
            [("sce_sys/param.sfo", sfo), ("eboot.bin", b"SELF"), ("eboot.bin", b"SELF")],
            [("sce_sys/param.sfo", sfo)],
            [("sce_sys/param.sfo", sfo), ("eboot.bin", b"OTHER")],
        ]
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            for index, entries in enumerate(cases):
                vpk = root / f"bad-{index}.vpk"
                make_vpk(vpk, entries)
                with self.assertRaises(ValueError):
                    verify_package.inspect_vpk(vpk, b"SELF")

    def test_rejects_bad_identity_and_sfo_bounds(self):
        with self.assertRaises(ValueError):
            verify_package.validate_identity("short")
        with self.assertRaises(ValueError):
            verify_package.validate_identity("G" * 64)
        with self.assertRaises(ValueError):
            verify_package.parse_sfo(b"\0PSF" + b"\0" * 16)


if __name__ == "__main__":
    unittest.main()

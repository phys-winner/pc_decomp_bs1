"""Static checks for the AnTuTu application-id alias. No install."""
import json
import struct
import unittest
import zipfile
from pathlib import Path

from tools.build_antutu_apk import (
    ALIAS_PACKAGE, CANONICAL_PACKAGE, CATALOG_ACTIVITY, PACKAGE_NAME_BYTES, attribute_string,
    build, decode_pool, dex_has, resource_entries, resolved_components, rewrite_manifest,
    rewrite_resource_table, table_packages, walk_start_tags,
)

ROOT = Path(__file__).resolve().parents[1]
CANDIDATE = ROOT / "build/candidates/mali-fix-20261130/bioshock.apk"
QA2 = ROOT / "build/candidates/shader-sweep-qa2-20261201/bioshock.apk"


def empty_pool():
    return struct.pack("<HHI", 0x0001, 28, 28) + struct.pack("<IIIII", 0, 0, 0, 28, 0)


def package_table(name, packages=1, trailer=b""):
    """ResTable with a fixed UTF-16 package name and empty type/key pools."""
    field = name.encode("utf-16le")
    field = field + bytes(PACKAGE_NAME_BYTES - len(field))
    pool = empty_pool()
    body = b""
    for _ in range(packages):
        type_off = 288
        key_off = type_off + len(pool)
        chunk_size = key_off + len(pool)
        chunk = struct.pack("<HHI", 0x0200, 288, chunk_size) + struct.pack("<I", 0x7F) + field
        chunk += struct.pack("<IIIII", type_off, 0, key_off, 0, 0) + pool + pool
        body += chunk
    body += trailer
    return struct.pack("<HHII", 0x0002, 12, 12 + len(body), packages) + body


class AliasManifestTests(unittest.TestCase):
    def test_relative_names_expand_and_package_changes(self):
        if not CANDIDATE.is_file():
            self.skipTest("provisional canonical APK is not in the tree")
        original = zipfile.ZipFile(CANDIDATE).read("AndroidManifest.xml")
        rewritten, report = rewrite_manifest(original, ALIAS_PACKAGE)
        package, components = resolved_components(rewritten)
        names = {item["name"] for item in components}
        self.assertEqual(package, ALIAS_PACKAGE)
        self.assertIn(CATALOG_ACTIVITY, names)
        self.assertIn("org.bioshock.port.GameWatchActivity", names)
        self.assertIn("org.bioshock.port.launcher.LauncherActivity", names)
        self.assertFalse(any(item["name"].startswith(".") for item in components))
        self.assertEqual(report["authorities_seen"], [])
        pool = decode_pool(rewritten, 8)
        self.assertNotIn("com.antutu.ABenchMark.GameActivity", pool["strings"])
        self.assertIn("org.bioshock.port.GameActivity", pool["strings"])
        # Class paths that were already fully qualified stay byte-for-byte that string.
        self.assertIn("org.bioshock.port.launcher.Probe", pool["strings"])
        touched = {note["from"] for note in report["notes"]}
        # The final canonical manifest already names its activities fully; older ones used ".GameActivity".
        self.assertIn("org.bioshock.port", touched)
        self.assertLessEqual(touched, {".GameActivity", ".GameWatchActivity", "org.bioshock.port"})
        json.dumps(report)


class ResourcePackageTests(unittest.TestCase):
    def test_only_the_fixed_utf16_name_changes(self):
        original = package_table(CANONICAL_PACKAGE)
        rewritten, report = rewrite_resource_table(original, ALIAS_PACKAGE)
        offset = report["name_offset"]
        self.assertEqual(table_packages(rewritten)[0]["name"], ALIAS_PACKAGE)
        self.assertEqual(table_packages(rewritten)[0]["id"], 0x7F)
        self.assertEqual(rewritten[:offset], original[:offset])
        self.assertEqual(rewritten[offset + PACKAGE_NAME_BYTES:], original[offset + PACKAGE_NAME_BYTES:])
        self.assertNotEqual(rewritten[offset:offset + PACKAGE_NAME_BYTES], original[offset:offset + PACKAGE_NAME_BYTES])
        again, second = rewrite_resource_table(rewritten, ALIAS_PACKAGE)
        self.assertEqual(again, rewritten)
        self.assertFalse(second["changed"])

    def test_rejects_other_packages_and_a_second_copy(self):
        with self.assertRaises(ValueError):
            rewrite_resource_table(package_table("org.other.game"), ALIAS_PACKAGE)
        with self.assertRaises(ValueError):
            rewrite_resource_table(package_table(CANONICAL_PACKAGE, packages=2), ALIAS_PACKAGE)
        needle = CANONICAL_PACKAGE.encode("utf-16le")
        extra = struct.pack("<HHI", 0x0001, 8, 8 + len(needle)) + needle
        with self.assertRaises(ValueError):
            rewrite_resource_table(package_table(CANONICAL_PACKAGE, trailer=extra), ALIAS_PACKAGE)
        for unsafe in ("com.antutu/ABenchMark", "com..antutu", "", "a" * 128, ".org.bioshock.port"):
            with self.assertRaises(ValueError):
                rewrite_resource_table(package_table(CANONICAL_PACKAGE), unsafe)

    def test_source_manifest_package_stays_canonical(self):
        text = (ROOT / "android/app/AndroidManifest.xml").read_text(encoding="utf-8")
        self.assertIn('package="org.bioshock.port"', text)
        self.assertNotIn(ALIAS_PACKAGE, text)


class Qa2AliasTests(unittest.TestCase):
    def setUp(self):
        if not QA2.is_file():
            self.skipTest("QA2 canonical APK is not in the tree")

    def test_fq_components_and_typed_resource_ids_survive(self):
        original = zipfile.ZipFile(QA2).read("AndroidManifest.xml")
        rewritten, report = rewrite_manifest(original, ALIAS_PACKAGE)
        package, components = resolved_components(rewritten)
        names = {item["name"] for item in components}
        self.assertEqual(package, ALIAS_PACKAGE)
        self.assertIn(CATALOG_ACTIVITY, names)
        self.assertIn("org.bioshock.port.GameWatchActivity", names)
        self.assertIn("org.bioshock.port.launcher.LauncherActivity", names)
        self.assertIn("org.bioshock.port.launcher.Work$WorkService", names)
        self.assertFalse(any(item["name"].startswith(".") or item["name"].startswith(ALIAS_PACKAGE + ".") for item in components))
        self.assertEqual([note["from"] for note in report["notes"]], [CANONICAL_PACKAGE])
        pool = decode_pool(rewritten, 8)
        self.assertNotIn(ALIAS_PACKAGE + ".GameActivity", pool["strings"])
        self.assertIn(CATALOG_ACTIVITY, pool["strings"])

        def typed(data):
            decoded = decode_pool(data, 8)
            values = []
            for element, attrs in walk_start_tags(data, decoded):
                for _ns, name, _raw, vtype, vdata in attrs:
                    _index, text = attribute_string(decoded, _raw, vtype, vdata)
                    if text is None:
                        values.append((element, name, vtype, vdata))
            return values

        self.assertEqual(typed(original), typed(rewritten))
        icon = [item for item in typed(rewritten) if item[0] == "application" and item[1] == "icon"]
        self.assertEqual(icon, [("application", "icon", 0x01, 0x7F020000)])

    def test_real_arsc_keeps_ic_notify_id(self):
        original = zipfile.ZipFile(QA2).read("resources.arsc")
        self.assertEqual(table_packages(original)[0]["name"], CANONICAL_PACKAGE)
        rewritten, report = rewrite_resource_table(original, ALIAS_PACKAGE)
        self.assertEqual(len(rewritten), len(original))
        offset = report["name_offset"]
        self.assertEqual(rewritten[:offset] + rewritten[offset + PACKAGE_NAME_BYTES:],
                         original[:offset] + original[offset + PACKAGE_NAME_BYTES:])
        before = resource_entries(original)
        after = resource_entries(rewritten)
        self.assertEqual(before, after)
        self.assertIn((0x7F010004, "drawable", "ic_notify"), before)
        self.assertIn((0x7F020000, "mipmap", "ic_launcher"), before)
        self.assertEqual(table_packages(rewritten)[0]["name"], ALIAS_PACKAGE)
        self.assertNotIn(CANONICAL_PACKAGE.encode("utf-16le"), rewritten)
        present, _dexes = dex_has(QA2, CATALOG_ACTIVITY)
        self.assertTrue(present)

    def test_refuses_to_overwrite_the_source(self):
        with self.assertRaises(SystemExit) as caught:
            build(QA2, QA2)
        self.assertIn("overwrite", str(caught.exception))

    def test_invalid_table_does_not_touch_the_output(self):
        import tempfile
        manifest = zipfile.ZipFile(QA2).read("AndroidManifest.xml")
        with tempfile.TemporaryDirectory() as temporary:
            folder = Path(temporary)
            source = folder / "broken.apk"
            output = folder / "alias.apk"
            output.write_bytes(b"sentinel")
            with zipfile.ZipFile(source, "w") as archive:
                archive.writestr("AndroidManifest.xml", manifest)
                archive.writestr("resources.arsc", b"not a resource table")
            with self.assertRaises(SystemExit) as caught:
                build(source, output)
            self.assertIn("refusing", str(caught.exception))
            self.assertEqual(output.read_bytes(), b"sentinel")


if __name__ == "__main__":
    unittest.main()

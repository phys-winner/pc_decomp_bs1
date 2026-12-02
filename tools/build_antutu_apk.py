"""Build a com.antutu.ABenchMark application-id alias of a signed BioShock APK.

The Java and JNI namespace stays org.bioshock.port. Relative component names in the
binary manifest are expanded against the original package, then only the manifest
package attribute becomes the alias. Class-name strings that are already fully
qualified are left as they are. The resource table's fixed UTF-16 package name is
updated to that same alias: Work$WorkService.icon looks up ic_notify by
context.getPackageName(), and Android matches that string against ResTable_package
.name. Numeric resource ids, the key pool, Java, JNI and every other entry stay
byte-identical. Shared launcher sources are not modified.

    python -X utf8 -B tools/build_antutu_apk.py --input CANONICAL.apk --output ALIAS.apk

Signing uses the same certificate and key as tools/build_apk.py. The command does
not print key material. The canonical APK is not overwritten.
"""
import argparse
import hashlib
import json
import os
import ssl
import struct
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ALIAS_PACKAGE = "com.antutu.ABenchMark"
CANONICAL_PACKAGE = "org.bioshock.port"
CATALOG_ACTIVITY = "org.bioshock.port.GameActivity"
EXPECTED_CERT_SHA256 = "a40da80a59d170caa950cf15c18c454d47a39b26989d8b640ecd745ba71bf5dc"
ANDROID_NAME = 0x01010003
ANDROID_AUTHORITIES = 0x01010018
COMPONENTS = {"activity", "activity-alias", "service", "receiver", "provider"}
SIGNATURE_SUFFIXES = (".sf", ".rsa", ".dsa", ".ec")

RES_XML = 0x0003
RES_STRING_POOL = 0x0001
RES_TABLE = 0x0002
RES_XML_START_ELEMENT = 0x0102
RES_TABLE_PACKAGE = 0x0200
RES_TABLE_TYPE = 0x0201
PACKAGE_NAME_UNITS = 128
PACKAGE_NAME_BYTES = PACKAGE_NAME_UNITS * 2


def decode_pool(data, off):
    typ, header, size = struct.unpack_from("<HHI", data, off)
    if typ != RES_STRING_POOL or header < 28 or off + size > len(data):
        raise ValueError("AndroidManifest.xml has no string pool")
    count, styles, flags, strings_start, _styles_start = struct.unpack_from("<IIIII", data, off + 8)
    if flags & 0x100:
        raise ValueError("UTF-8 manifest string pools are not produced by this port's aapt2")
    if styles:
        raise ValueError("styled manifest strings are not rewritten")
    base = off + strings_start
    offsets = list(struct.unpack_from("<" + "I" * count, data, off + header))
    strings = []
    for index, rel in enumerate(offsets):
        pos = base + rel
        length, = struct.unpack_from("<H", data, pos)
        pos += 2
        if length & 0x8000:
            low, = struct.unpack_from("<H", data, pos)
            pos += 2
            length = ((length & 0x7FFF) << 16) | low
        strings.append(data[pos:pos + length * 2].decode("utf-16le"))
        if index != count - 1 and offsets[index + 1] < rel:
            raise ValueError("string pool offsets are not increasing")
    return {"off": off, "header": header, "size": size, "flags": flags, "strings": strings}


def encode_pool(pool):
    strings = pool["strings"]
    blob = bytearray()
    offsets = []
    for text in strings:
        offsets.append(len(blob))
        encoded = text.encode("utf-16le")
        length = len(text)
        if length >= 0x8000:
            blob += struct.pack("<HH", 0x8000 | (length >> 16), length & 0xFFFF)
        else:
            blob += struct.pack("<H", length)
        blob += encoded + b"\x00\x00"
    blob += b"\x00" * ((4 - (len(blob) % 4)) % 4)
    header = pool["header"]
    strings_start = header + 4 * len(strings)
    size = strings_start + len(blob)
    out = bytearray(struct.pack("<HHI", RES_STRING_POOL, header, size))
    out += struct.pack("<IIIII", len(strings), 0, pool["flags"] & ~1, strings_start, 0)
    out += b"\x00" * (header - 28)
    out += struct.pack("<" + "I" * len(strings), *offsets)
    out += blob
    if len(out) != size:
        raise ValueError("string pool size mismatch")
    return bytes(out)


def string_at(pool, index):
    if index == 0xFFFFFFFF:
        return None
    if index >= len(pool["strings"]):
        raise ValueError(f"string index {index} is outside the pool")
    return pool["strings"][index]


def walk_start_tags(data, pool):
    """Yield (element, [(ns, name, res_id, raw_index, value_type, typed_data), ...])."""
    off = 8
    tags = []
    while off + 8 <= len(data):
        typ, header, size = struct.unpack_from("<HHI", data, off)
        if size < 8 or off + size > len(data):
            raise ValueError("broken manifest chunk")
        if typ == RES_XML_START_ELEMENT:
            _line, _comment, ns, name, astart, asize, acount, _id, _cls, _style = struct.unpack_from(
                "<IIIIHHHHHH", data, off + 8)
            element = string_at(pool, name)
            attrs = []
            for n in range(acount):
                # attributeStart is relative to the attrExt, which begins at headerSize.
                at = off + header + astart + n * asize
                ans, aname, raw, vsize, _res0, vtype, vdata = struct.unpack_from("<IIIHBBI", data, at)
                attrs.append((string_at(pool, ans), string_at(pool, aname), raw, vtype, vdata))
            tags.append((element, attrs))
        off += size
        if typ == RES_XML and off == 8:
            continue
    return tags


def attribute_string(pool, raw, vtype, vdata):
    if vtype == 0x03:
        return vdata, string_at(pool, vdata)
    if raw != 0xFFFFFFFF and vtype == 0x00:
        return raw, string_at(pool, raw)
    return None, None


def plan_replacements(pool, tags, new_package):
    """Replace only the manifest package and relative component names of this app."""
    replacements = {}
    notes = []
    authorities = []
    package_index = None
    original = None

    def assign(index, value, why):
        current = replacements.get(index)
        if current is not None and current != value:
            raise ValueError(f"string {index} would need both {current!r} and {value!r} ({why})")
        if pool["strings"][index] != value:
            replacements[index] = value
            notes.append({"index": index, "from": pool["strings"][index], "to": value, "why": why})

    for element, attrs in tags:
        for ns, name, raw, vtype, vdata in attrs:
            index, text = attribute_string(pool, raw, vtype, vdata)
            if text is None:
                continue
            if element == "manifest" and name == "package" and ns is None:
                if package_index is not None and package_index != index:
                    raise ValueError("more than one manifest package attribute")
                package_index = index
                original = text
            elif element == "provider" and name == "authorities":
                authorities.append(text)
            elif element in {"permission", "permission-tree", "permission-group"} and name == "name":
                if text == CANONICAL_PACKAGE or text.startswith(CANONICAL_PACKAGE + "."):
                    raise ValueError(f"package-scoped permission is not rewritten automatically: {text}")

    if original is None:
        raise ValueError("manifest package attribute not found")
    if original != CANONICAL_PACKAGE and original != new_package:
        raise ValueError(f"refusing to alias a package other than {CANONICAL_PACKAGE}: {original}")

    for element, attrs in tags:
        for ns, name, raw, vtype, vdata in attrs:
            index, text = attribute_string(pool, raw, vtype, vdata)
            if text is None or index is None:
                continue
            if element == "manifest" and name == "package" and ns is None:
                assign(index, new_package, "manifest package")
                continue
            android_ns = ns in (None, "android", "http://schemas.android.com/apk/res/android")
            is_name = name == "name" and android_ns
            if element in COMPONENTS and is_name:
                if text.startswith("."):
                    assign(index, original + text, f"{element} relative name")
                elif text.startswith(new_package + ".") or text.startswith(original + "."):
                    continue
                else:
                    raise ValueError(f"unexpected {element} name {text}")
            if element == "provider" and name == "authorities":
                parts = []
                changed = False
                for part in text.split(";"):
                    if part == original or part.startswith(original + ".") or part.startswith(original + ":"):
                        changed = True
                        parts.append(new_package + part[len(original):])
                    else:
                        parts.append(part)
                if changed:
                    assign(index, ";".join(parts), "provider authorities")
    if package_index is None:
        raise ValueError("manifest package was not queued")
    # The package string must not also be a class path. Relative names are separate entries.
    for element, attrs in tags:
        for ns, name, raw, vtype, vdata in attrs:
            index, text = attribute_string(pool, raw, vtype, vdata)
            if index == package_index and not (element == "manifest" and name == "package"):
                raise ValueError(f"package string is also used on {element} {name}={text}")
    return original, replacements, notes, authorities


def rewrite_manifest(data, new_package):
    if struct.unpack_from("<H", data, 0)[0] != RES_XML:
        raise ValueError("not a binary Android manifest")
    pool = decode_pool(data, 8)
    tags = walk_start_tags(data, pool)
    original, replacements, notes, authorities = plan_replacements(pool, tags, new_package)
    updated = dict(pool)
    updated["strings"] = list(pool["strings"])
    for index, value in replacements.items():
        updated["strings"][index] = value
    new_pool = encode_pool(updated)
    rest = data[pool["off"] + pool["size"]:]
    out = bytearray(data[:8]) + new_pool + rest
    struct.pack_into("<I", out, 4, len(out))
    check = decode_pool(bytes(out), 8)
    if check["strings"][list(replacements)[0]] != replacements[list(replacements)[0]]:
        raise ValueError("rewritten pool did not read back")
    return bytes(out), {"from_package": original, "notes": notes, "authorities_seen": authorities}


def resolved_components(data):
    pool = decode_pool(data, 8)
    package = None
    found = []
    for element, attrs in walk_start_tags(data, pool):
        values = {}
        for ns, name, raw, vtype, vdata in attrs:
            _index, text = attribute_string(pool, raw, vtype, vdata)
            if text is not None and name:
                values[name] = text
        if element == "manifest":
            package = values.get("package")
        if element in COMPONENTS and "name" in values:
            name = values["name"]
            if name.startswith("."):
                name = (package or "") + name
            elif "." not in name and package:
                name = package + "." + name
            found.append({"element": element, "name": name, "process": values.get("process"),
                          "exported": values.get("exported")})
    return package, found


def valid_package_name(name):
    if not isinstance(name, str) or not 1 <= len(name) <= PACKAGE_NAME_UNITS - 1:
        return False
    if ".." in name or name.startswith(".") or name.endswith("."):
        return False
    return "." in name and all(c.isascii() and (c.isalnum() or c in "._") for c in name)


def _chunk(data, off):
    if off + 8 > len(data):
        raise ValueError("resource table chunk is truncated")
    typ, header, size = struct.unpack_from("<HHI", data, off)
    if header < 8 or size < header or off + size > len(data):
        raise ValueError("resource table chunk is out of range")
    return typ, header, size


def decode_any_pool(data, off):
    """Read a UTF-16 or UTF-8 ResStringPool. Used for resource type and key names."""
    typ, header, size = _chunk(data, off)
    if typ != RES_STRING_POOL:
        raise ValueError("expected a resource string pool")
    count, styles, flags, strings_start, _styles_start = struct.unpack_from("<IIIII", data, off + 8)
    if styles:
        raise ValueError("styled resource strings are not accepted")
    if strings_start < header + 4 * count or off + strings_start > off + size:
        raise ValueError("resource string pool is truncated")
    base = off + strings_start
    offsets = list(struct.unpack_from("<" + "I" * count, data, off + header)) if count else []
    strings = []
    for rel in offsets:
        pos = base + rel
        if pos >= off + size:
            raise ValueError("resource string offset is outside the pool")
        if flags & 0x100:
            def take(p):
                n = data[p]
                p += 1
                if n & 0x80:
                    n = ((n & 0x7F) << 8) | data[p]
                    p += 1
                return n, p
            _chars, pos = take(pos)
            nbytes, pos = take(pos)
            if pos + nbytes > off + size:
                raise ValueError("utf-8 resource string is truncated")
            strings.append(data[pos:pos + nbytes].decode("utf-8"))
        else:
            length, = struct.unpack_from("<H", data, pos)
            pos += 2
            if length & 0x8000:
                low, = struct.unpack_from("<H", data, pos)
                pos += 2
                length = ((length & 0x7FFF) << 16) | low
            if pos + length * 2 > off + size:
                raise ValueError("utf-16 resource string is truncated")
            strings.append(data[pos:pos + length * 2].decode("utf-16le"))
    return strings


def table_packages(data):
    """Return the ResTable_package headers. The UTF-16 name is a fixed 128-unit field."""
    if len(data) < 12:
        raise ValueError("resource table is truncated")
    typ, header, size, count = struct.unpack_from("<HHII", data, 0)
    if typ != RES_TABLE or header < 12 or size != len(data) or count < 1:
        raise ValueError("not a single-file resources.arsc table")
    off = header
    found = []
    while off < len(data):
        kind, hdr, chunk = _chunk(data, off)
        if kind == RES_TABLE_PACKAGE:
            # ResChunk_header + uint32 id + uint16 name[128]. Later fields stay put.
            if hdr < 12 + PACKAGE_NAME_BYTES or hdr > chunk:
                raise ValueError("resource package header has no fixed UTF-16 name")
            raw = data[off + 12:off + 12 + PACKAGE_NAME_BYTES]
            chars = []
            for unit in range(0, PACKAGE_NAME_BYTES, 2):
                code = struct.unpack_from("<H", raw, unit)[0]
                if code == 0:
                    if any(raw[unit + 2:]):
                        raise ValueError("resource package name has data after the NUL")
                    break
                if code > 0x7F:
                    raise ValueError("resource package name is not ASCII")
                chars.append(chr(code))
            else:
                raise ValueError("resource package name is not NUL-terminated")
            name = "".join(chars)
            package_id = struct.unpack_from("<I", data, off + 8)[0]
            type_strings, _last_type, key_strings, _last_key = struct.unpack_from("<IIII", data, off + 12 + PACKAGE_NAME_BYTES)
            found.append({
                "off": off, "header": hdr, "size": chunk, "id": package_id, "name": name,
                "type_strings": type_strings, "key_strings": key_strings,
            })
        off += chunk
    if off != len(data) or len(found) != count:
        raise ValueError("resource table package count does not match the chunks")
    return found


def resource_entries(data):
    """(resource id, type name, entry name) for every defined entry. Ids ignore the package string."""
    packages = table_packages(data)
    if len(packages) != 1:
        raise ValueError("entry listing expects one resource package")
    pkg = packages[0]
    base = pkg["off"]
    types = decode_any_pool(data, base + pkg["type_strings"])
    keys = decode_any_pool(data, base + pkg["key_strings"])
    off = base + pkg["header"]
    end = base + pkg["size"]
    found = []
    while off < end:
        kind, hdr, chunk = _chunk(data, off)
        if kind == RES_TABLE_TYPE:
            type_id = data[off + 8]
            flags = data[off + 9]
            if flags & 0x3:
                raise ValueError("sparse or offset16 resource entries are not produced by this port")
            entry_count, entries_start = struct.unpack_from("<II", data, off + 12)
            if type_id == 0 or type_id > len(types):
                raise ValueError("resource type id is outside the type pool")
            if hdr + 4 * entry_count > chunk or entries_start > chunk:
                raise ValueError("resource type entries are out of range")
            for index in range(entry_count):
                rel, = struct.unpack_from("<I", data, off + hdr + 4 * index)
                if rel == 0xFFFFFFFF:
                    continue
                entry = off + entries_start + rel
                if entry + 8 > off + chunk:
                    raise ValueError("resource entry is outside its type chunk")
                key_index, = struct.unpack_from("<I", data, entry + 4)
                if key_index >= len(keys):
                    raise ValueError("resource entry key is outside the key pool")
                resid = (pkg["id"] << 24) | (type_id << 16) | index
                found.append((resid, types[type_id - 1], keys[key_index]))
        off += chunk
    if off != end:
        raise ValueError("resource package chunks do not fill the package")
    return found


def rewrite_resource_table(data, new_package):
    """Replace only ResTable_package.name. The file size and every other byte stay put."""
    if not valid_package_name(new_package):
        raise ValueError("refusing an unsafe resource package name")
    packages = table_packages(data)
    if len(packages) != 1:
        raise ValueError("this alias only rewrites a single application resource package")
    pkg = packages[0]
    if pkg["id"] != 0x7F:
        raise ValueError(f"resource package id is 0x{pkg['id']:02x}, not the application package 0x7f")
    if pkg["name"] == new_package:
        return data, {"from_package": new_package, "to_package": new_package, "changed": False,
                      "name_offset": pkg["off"] + 12}
    if pkg["name"] != CANONICAL_PACKAGE:
        raise ValueError(f"refusing to rename a resource package other than {CANONICAL_PACKAGE}: {pkg['name']}")
    needle = CANONICAL_PACKAGE.encode("utf-16le")
    name_at = pkg["off"] + 12
    if data.find(needle) != name_at or data.count(needle) != 1:
        raise ValueError("resource package name is not confined to the fixed UTF-16 header field")
    if CANONICAL_PACKAGE.encode() in data:
        raise ValueError("resource table also stores the package name as UTF-8")
    field = new_package.encode("utf-16le") + b"\x00\x00"
    field += bytes(PACKAGE_NAME_BYTES - len(field))
    out = bytearray(data)
    out[name_at:name_at + PACKAGE_NAME_BYTES] = field
    rewritten = bytes(out)
    if rewritten[:name_at] != data[:name_at] or rewritten[name_at + PACKAGE_NAME_BYTES:] != data[name_at + PACKAGE_NAME_BYTES:]:
        raise ValueError("resource rewrite touched bytes outside the package name")
    checked = table_packages(rewritten)
    if checked[0]["name"] != new_package or checked[0]["id"] != pkg["id"]:
        raise ValueError("rewritten resource package name did not read back")
    if resource_entries(data) != resource_entries(rewritten):
        raise ValueError("resource ids changed when only the package name should")
    entries = [(f"0x{resid:08x}", typ, key) for resid, typ, key in resource_entries(rewritten)]
    return rewritten, {
        "from_package": CANONICAL_PACKAGE,
        "to_package": new_package,
        "changed": True,
        "name_offset": name_at,
        "name_bytes": PACKAGE_NAME_BYTES,
        "entries": entries,
    }


def dex_has(apk, class_name):
    token = b"L" + class_name.replace(".", "/").encode() + b";"
    with zipfile.ZipFile(apk) as archive:
        dexes = [name for name in archive.namelist() if name.startswith("classes") and name.endswith(".dex")]
        return any(token in archive.read(name) for name in dexes), dexes


def payload_hashes(apk):
    """SHA-256 of payload entries. Manifest, signature block and resources.arsc are compared apart."""
    out = {}
    with zipfile.ZipFile(apk) as archive:
        for info in archive.infolist():
            if info.is_dir():
                continue
            if info.filename in ("AndroidManifest.xml", "resources.arsc") or info.filename.startswith("META-INF/"):
                continue
            out[info.filename] = hashlib.sha256(archive.read(info.filename)).hexdigest()
    return out


def signing_config():
    machine = json.loads((Path.home() / ".agents/skills/adapt-arm32-game/machine_config.json").read_text(encoding="utf-8"))
    signing = machine["signer"]
    certificate = Path(signing["dir"]) / signing["cert"]
    key = Path(signing["dir"]) / signing["key"]
    digest = hashlib.sha256(ssl.PEM_cert_to_DER_cert(certificate.read_text(encoding="utf-8"))).hexdigest()
    if digest != signing["expected_cert_sha256"] or digest != EXPECTED_CERT_SHA256:
        raise SystemExit("signing certificate does not match the project signer")
    sdk = Path(os.environ.get("ANDROID_SDK_ROOT", Path.home() / "AppData/Local/Android/Sdk"))
    tools = sdk / "build-tools/37.0.0"
    signer = tools / "lib/apksigner.jar"
    zipalign = tools / "zipalign.exe"
    java = Path(os.environ["JAVA_HOME"]) / "bin/java.exe"
    for path in (certificate, key, signer, zipalign, java):
        if not path.is_file():
            raise SystemExit(f"missing build tool: {path.name}")
    return java, signer, zipalign, key, certificate


def repack(source, manifest, resources, destination):
    skipped = []
    with zipfile.ZipFile(source, "r") as zin, zipfile.ZipFile(destination, "w") as zout:
        for info in zin.infolist():
            name = info.filename
            upper = name.upper()
            if upper.startswith("META-INF/") and (
                upper.endswith(tuple(item.upper() for item in SIGNATURE_SUFFIXES))
                or upper == "META-INF/MANIFEST.MF" or Path(name).name.upper().startswith("SIG-")):
                skipped.append(name)
                continue
            if name == "AndroidManifest.xml":
                data = manifest
            elif name == "resources.arsc":
                data = resources
            else:
                data = zin.read(name)
            copied = zipfile.ZipInfo(filename=name, date_time=info.date_time)
            copied.compress_type = info.compress_type
            copied.external_attr = info.external_attr
            copied.flag_bits = info.flag_bits & ~1
            zout.writestr(copied, data, compresslevel=9 if info.compress_type == zipfile.ZIP_DEFLATED else None)
    return skipped


def sign(unsigned, output):
    java, signer, zipalign, key, certificate = signing_config()
    with tempfile.TemporaryDirectory(prefix="antutu-apk-") as temporary:
        aligned = Path(temporary) / "aligned.apk"
        subprocess.run([str(zipalign), "-f", "-P", "16", "4", str(unsigned), str(aligned)], check=True)
        subprocess.run([str(java), "-jar", str(signer), "sign", "--key", str(key), "--cert", str(certificate),
                        "--v1-signing-enabled", "false", "--v2-signing-enabled", "true",
                        "--v3-signing-enabled", "true", "--out", str(output), str(aligned)],
                       check=True)
        verified = subprocess.run([str(java), "-jar", str(signer), "verify", "--verbose", "--print-certs", str(output)],
                                  check=True, capture_output=True, text=True)
    text = verified.stdout + verified.stderr
    if "v2): true" not in text.replace(" ", "") and "(v2): true" not in text:
        if "Verified using v2 scheme (APK Signature Scheme v2): true" not in text:
            raise SystemExit("apksigner did not confirm v2")
    if "Verified using v3 scheme (APK Signature Scheme v3): true" not in text:
        raise SystemExit("apksigner did not confirm v3")
    if EXPECTED_CERT_SHA256 not in text.lower() and "Signer #1 certificate SHA-256 digest:" not in text:
        raise SystemExit("apksigner did not print a certificate digest")
    digest_lines = [line.strip() for line in text.splitlines() if "SHA-256" in line or "sha-256" in line.lower()]
    if not any(EXPECTED_CERT_SHA256 in line.lower().replace(":", "") or EXPECTED_CERT_SHA256 in line.lower() for line in digest_lines):
        # apksigner prints colon-separated bytes.
        compact = text.lower().replace(":", "").replace(" ", "")
        if EXPECTED_CERT_SHA256 not in compact:
            raise SystemExit("signed certificate is not the project signer")
    return text


def catalog_activity(apk):
    with zipfile.ZipFile(apk) as archive:
        spec = json.loads(archive.read("assets/launcher/port.json"))
    return spec["distributions"][0]["activity"], spec["distributions"][0].get("id")


def check_alias(apk, source_apk):
    with zipfile.ZipFile(apk) as archive:
        manifest = archive.read("AndroidManifest.xml")
        resources = archive.read("resources.arsc")
    with zipfile.ZipFile(source_apk) as archive:
        source_resources = archive.read("resources.arsc")
    package, components = resolved_components(manifest)
    names = {item["name"] for item in components}
    activity, distribution = catalog_activity(apk)
    present, dexes = dex_has(apk, activity)
    launchers = [item for item in components if item["name"].endswith(".LauncherActivity")]
    watchers = [item for item in components if item["name"].endswith(".GameWatchActivity")]
    problems = []
    if package != ALIAS_PACKAGE:
        problems.append(f"package is {package}")
    if activity != CATALOG_ACTIVITY:
        problems.append(f"catalog activity is {activity}")
    if activity not in names:
        problems.append("catalog activity is not a manifest component")
    if not present:
        problems.append("catalog activity class is absent from dex")
    relatives = [item for item in components if item["name"].startswith(".")]
    if relatives:
        problems.append("relative component names remain")
    if not launchers:
        problems.append("launcher activity missing")
    if not watchers or watchers[0]["name"] != "org.bioshock.port.GameWatchActivity":
        problems.append("GameWatchActivity is not the canonical class")
    if "org.bioshock.port.GameActivity" not in names:
        problems.append("GameActivity is not fully qualified")
    source_hashes = payload_hashes(source_apk)
    hashes = payload_hashes(apk)
    if hashes != source_hashes:
        missing = sorted(set(source_hashes) - set(hashes))
        changed = sorted(name for name in source_hashes if hashes.get(name) != source_hashes[name])
        problems.append(f"payload drift missing={missing[:5]} changed={changed[:8]}")
    try:
        expected, _report = rewrite_resource_table(source_resources, ALIAS_PACKAGE)
    except ValueError as error:
        problems.append(f"source resource table: {error}")
        expected = None
    if expected is not None and resources != expected:
        problems.append("resources.arsc is not the source table with only the UTF-16 package name changed")
    try:
        alias_packages = table_packages(resources)
    except ValueError as error:
        problems.append(f"alias resource table: {error}")
        alias_packages = []
    if len(alias_packages) != 1 or alias_packages[0]["name"] != ALIAS_PACKAGE:
        problems.append("resource table package name is not the alias")
    elif resource_entries(source_resources) != resource_entries(resources):
        problems.append("resource ids differ from the canonical table")
    return {
        "package": package,
        "distribution": distribution,
        "catalog_activity": activity,
        "catalog_component_present": activity in names,
        "dex_has_catalog_class": present,
        "dexes": dexes,
        "launcher": [item["name"] for item in launchers],
        "game_watch": [item["name"] for item in watchers],
        "component_count": len(components),
        "resource_package": alias_packages[0]["name"] if len(alias_packages) == 1 else None,
        "problems": problems,
    }


def build(source, output, new_package=ALIAS_PACKAGE):
    source, output = Path(source), Path(output)
    if not valid_package_name(new_package):
        raise SystemExit("refusing an unsafe alias package name")
    if source.resolve() == output.resolve():
        raise SystemExit("refusing to overwrite the input APK")
    if not source.is_file():
        raise SystemExit("input APK is missing")
    try:
        with zipfile.ZipFile(source) as archive:
            manifest, report = rewrite_manifest(archive.read("AndroidManifest.xml"), new_package)
            resources, resource_report = rewrite_resource_table(archive.read("resources.arsc"), new_package)
    except (KeyError, ValueError, zipfile.BadZipFile) as error:
        raise SystemExit(f"refusing to write an alias: {error}") from None
    output.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="antutu-apk-", dir=str(output.parent)) as temporary:
        unsigned = Path(temporary) / "unsigned.apk"
        skipped = repack(source, manifest, resources, unsigned)
        try:
            verify_text = sign(unsigned, output)
        except Exception:
            if output.exists() and output.resolve() != source.resolve():
                output.unlink()
            raise
    checked = check_alias(output, source)
    if checked["problems"]:
        if output.exists() and output.resolve() != source.resolve():
            output.unlink()
        raise SystemExit("alias check failed: " + "; ".join(checked["problems"]))
    return {
        "input": str(source),
        "input_sha256": hashlib.sha256(source.read_bytes()).hexdigest(),
        "input_size": source.stat().st_size,
        "output": str(output),
        "output_sha256": hashlib.sha256(output.read_bytes()).hexdigest(),
        "output_size": output.stat().st_size,
        "alias_package": new_package,
        "canonical_package_kept_in_classes": CANONICAL_PACKAGE,
        "rewrite": report,
        "resources": resource_report,
        "stripped_signature_entries": skipped,
        "check": checked,
        "apksigner_verified_v2_v3": True,
        "certificate_sha256": EXPECTED_CERT_SHA256,
        "verify_excerpt": [line.strip() for line in verify_text.splitlines()
                           if "Verified using" in line or "certificate SHA-256" in line][:12],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--package", default=ALIAS_PACKAGE)
    parser.add_argument("--receipt", type=Path)
    args = parser.parse_args()
    if args.package != ALIAS_PACKAGE:
        parser.error("this builder only produces the AnTuTu application id")
    receipt = build(args.input, args.output, args.package)
    text = json.dumps(receipt, indent=2)
    if args.receipt:
        args.receipt.parent.mkdir(parents=True, exist_ok=True)
        args.receipt.write_text(text + "\n", encoding="utf-8")
    sys.stdout.write(text + "\n")


if __name__ == "__main__":
    main()

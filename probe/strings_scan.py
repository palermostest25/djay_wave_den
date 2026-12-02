"""Look through djay's installed files for what its OSC output is made of.

Usage: python strings_scan.py INSTALL_DIR OUT_DIR

Writes OUT_DIR/strings-osc.txt: every ASCII or UTF-16 string that mentions OSC or looks like an OSC address
("/deck/1/position", "/djay/..."), with the file it came from. Qt keeps QML and other resources compressed
inside its binaries (zstd or zlib), so those are unpacked too, and any that mention OSC are kept whole in
OUT_DIR/resources/.
"""
import os
import re
import sys
import zlib

try:
    import zstandard
except ImportError:  # the probe installs it; without it only zlib resources are unpacked
    zstandard = None

OSC = re.compile(rb"\bOSC\b|\bosc[A-Z_]|\bOsc[A-Z]|[a-z]Osc\b|open ?sound ?control|/osc\b", re.I)
ADDRESS = re.compile(rb"^/[A-Za-z][A-Za-z0-9_]*(/[A-Za-z0-9_%{}\[\]*:.-]+){1,6}$")
ASCII = re.compile(rb"[\x20-\x7e]{4,400}")
UTF16 = re.compile(rb"(?:[\x20-\x7e]\x00){4,400}")
NOISE = re.compile(rb"oscillat|mosc|Moscow|kiosc|oscope|loscale", re.I)


def strings(data):
    for m in ASCII.finditer(data):
        yield m.group()
    for m in UTF16.finditer(data):
        yield m.group().decode("utf-16-le", "replace").encode()


def interesting(s):
    if NOISE.search(s) and not re.search(rb"\bOSC\b", s):
        return False
    return bool(OSC.search(s) or ADDRESS.match(s))


def _inflate(view, i, make):
    """A stream at i, fed 64 KB at a time (most candidates fail in the first block)."""
    d = make()
    parts, size, pos = [], 0, i
    while pos < len(view) and size < (32 << 20):
        chunk = view[pos:pos + 65536]
        pos += len(chunk)
        try:
            piece = d.decompress(chunk)
        except Exception:
            return b"".join(parts) if size > 256 else None
        parts.append(piece)
        size += len(piece)
        if getattr(d, "eof", False):
            break
    return b"".join(parts)


def unpack(data, limit=300000):
    """Compressed resources inside a binary: (offset, bytes)."""
    view = memoryview(data)
    tries = 0
    if zstandard:
        i = data.find(b"\x28\xb5\x2f\xfd")
        while i != -1 and tries < limit:
            tries += 1
            out = _inflate(view, i, lambda: zstandard.ZstdDecompressor().decompressobj())
            if out and len(out) > 64:
                yield i, out
            i = data.find(b"\x28\xb5\x2f\xfd", i + 4)
    # Qt's zlib resources: 4-byte uncompressed size, then the zlib stream
    for m in re.finditer(rb"\x78[\x9c\xda\x01\x5e]", data):
        if tries >= limit:
            break
        tries += 1
        out = _inflate(view, m.start(), zlib.decompressobj)
        if out and len(out) > 64:
            yield m.start(), out


def main():
    root, out_dir = sys.argv[1], sys.argv[2]
    os.makedirs(os.path.join(out_dir, "resources"), exist_ok=True)
    seen = set()
    lines = []
    kept = 0
    for folder, _, files in os.walk(root):
        for name in files:
            path = os.path.join(folder, name)
            rel = os.path.relpath(path, root)
            try:
                if os.path.getsize(path) > 400 << 20:
                    continue
                with open(path, "rb") as f:
                    data = f.read()
            except OSError as e:
                lines.append(f"{rel}: {e}")
                continue
            for s in strings(data):
                if interesting(s) and (rel, s) not in seen:
                    seen.add((rel, s))
                    lines.append(f"{rel}: {s.decode('utf-8', 'replace')}")
            if not name.lower().endswith((".exe", ".dll", ".rcc", ".qmlc", ".bin", ".dat", ".pak")):
                continue
            for offset, blob in unpack(data):
                hits = [s for s in strings(blob) if interesting(s)]
                if not hits:
                    continue
                for s in hits:
                    if (rel, s) not in seen:
                        seen.add((rel, s))
                        lines.append(f"{rel}@{offset:#x}: {s.decode('utf-8', 'replace')}")
                if kept < 300:
                    kept += 1
                    with open(os.path.join(out_dir, "resources", f"{name}-{offset:x}.txt"), "wb") as f:
                        f.write(blob[:2 << 20])
    # Around each OSC address in djay itself, every string: the addresses built some other way show up here
    exe = os.path.join(root, "djayApp.exe")
    if os.path.exists(exe):
        with open(exe, "rb") as f:
            data = f.read()
        spans = []
        for needle in (b"/turntable/", b"/mixer/", b"OSC Playback State", b"oscTransmitter"):
            i = data.find(needle)
            while i != -1:
                spans.append((max(0, i - 6000), i + 6000))
                i = data.find(needle, i + 1)
        spans.sort()
        merged = []
        for a, b in spans:
            if merged and a <= merged[-1][1]:
                merged[-1] = (merged[-1][0], max(b, merged[-1][1]))
            else:
                merged.append((a, b))
        with open(os.path.join(out_dir, "osc-context.txt"), "w", encoding="utf-8") as f:
            for a, b in merged:
                f.write(f"--- {a:#x}..{b:#x}\n")
                for m in ASCII.finditer(data, a, b):
                    f.write(f"{m.start():#x} {m.group().decode()}\n")
    with open(os.path.join(out_dir, "strings-osc.txt"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print(f"{len(lines)} strings, {kept} resources kept")


if __name__ == "__main__":
    main()

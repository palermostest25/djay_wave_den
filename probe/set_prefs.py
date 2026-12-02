"""djay's preferences: copied out, then OSC switched on in them.

Usage: python set_prefs.py PACKAGE_STATE_DIR OUT_DIR

Every plist under the package's folder is copied to OUT_DIR (as XML, readable), its keys listed, and in the one
holding djay's settings OSCEnabled, OSCSendIPAddress and OSCSendPort are set (127.0.0.1:9000), keeping the type
of any value already there.
"""
import os
import plistlib
import shutil
import sys

WANT = {"OSCEnabled": True, "OSCSendIPAddress": "127.0.0.1", "OSCSendPort": "9000"}


SEED = {"ARDidShowOnboardingOnLaunch": True, "ARUserHasSeenOnboarding": True, "DJHasSeenAppIntroVersion": 4,
        "ARFirstOpenVersion": "6.0", "DJMainWindowIsFullScreen": False}


def seed(path):
    """A preferences file for a djay that hasn't started yet: first-run screens done, OSC on."""
    os.makedirs(os.path.dirname(path), exist_ok=True)
    data = {}
    if os.path.exists(path):
        with open(path, "rb") as f:
            data = plistlib.load(f)
    data.update(SEED)
    data.update(WANT)
    with open(path, "wb") as f:
        plistlib.dump(data, f, fmt=plistlib.FMT_XML)
    print(f"{path}: {', '.join(sorted(data))}")


def main():
    if sys.argv[1] == "--seed":
        return seed(sys.argv[2])
    root, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    plists = []
    for folder, _, files in os.walk(root):
        for name in files:
            if name.endswith(".plist"):
                plists.append(os.path.join(folder, name))
    if not plists:
        print("no plist under", root)
    for path in plists:
        rel = os.path.relpath(path, root).replace(os.sep, "_")
        shutil.copy(path, os.path.join(out, rel))
        try:
            with open(path, "rb") as f:
                data = plistlib.load(f)
        except Exception as e:
            print(f"{rel}: not readable ({e})")
            continue
        if not isinstance(data, dict):
            print(f"{rel}: {type(data).__name__}")
            continue
        with open(os.path.join(out, rel + ".xml"), "wb") as f:
            plistlib.dump(data, f, fmt=plistlib.FMT_XML, skipkeys=True)
        print(f"{rel}: {len(data)} keys")
        for key in sorted(data):
            if any(w in key.lower() for w in ("osc", "onboard", "subscri", "pro", "launch", "first")):
                print(f"  {key} = {data[key]!r}"[:200])
        if "preferences" in path.lower() or "djay" in os.path.basename(path).lower():
            for key, value in WANT.items():
                old = data.get(key)
                if isinstance(old, int) and not isinstance(old, bool) and isinstance(value, str):
                    value = int(value)
                data[key] = value
            fmt = plistlib.FMT_BINARY
            with open(path, "rb") as f:
                if f.read(6) != b"bplist":
                    fmt = plistlib.FMT_XML
            with open(path, "wb") as f:
                plistlib.dump(data, f, fmt=fmt)
            print(f"  OSC set in {rel}: {', '.join(f'{k}={data[k]!r}' for k in WANT)}")


if __name__ == "__main__":
    main()

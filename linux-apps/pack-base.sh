#!/bin/sh
# Package the open-source RGApps base files (no stock firmware or MinUI binaries)
# into build/sd-boot/rgapps-base.zip for GitHub Releases and on-device setup.
set -eu
cd "$(dirname "$0")/.."

src="${1:-build/RGApps}"
out="${2:-build/sd-boot/rgapps-base.zip}"

mkdir -p "$(dirname "$out")"

python3 - "$src" "$out" <<'PY'
import pathlib
import sys
import zipfile

src = pathlib.Path(sys.argv[1])
out = pathlib.Path(sys.argv[2])

top_files = [
    "init",
    "easyrpg-player",
    "ld-linux.so.3",
]
# Exclude libSDL-1.2.so.0 (comes from MinUI System/lib/ during on-device setup).
lib_exclude = {"libSDL-1.2.so.0"}

files = []
for name in top_files:
    p = src / name
    if not p.is_file():
        raise SystemExit(f"Missing {p}")
    files.append((p, f"RGApps/{name}"))

lib_dir = src / "lib"
if not lib_dir.is_dir():
    raise SystemExit(f"Missing {lib_dir}")
for p in sorted(lib_dir.iterdir()):
    if p.is_file() and p.name not in lib_exclude:
        files.append((p, f"RGApps/lib/{p.name}"))

if len(files) < 10:
    raise SystemExit("Unexpectedly few library files in RGApps/lib")

with zipfile.ZipFile(out, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
    for path, arc in files:
        zi = zipfile.ZipInfo(arc, date_time=(2026, 12, 25, 0, 0, 0))
        zi.compress_type = zipfile.ZIP_DEFLATED
        zf.writestr(zi, path.read_bytes(), compress_type=zipfile.ZIP_DEFLATED, compresslevel=9)

print(f"Wrote {out} ({out.stat().st_size:,} bytes, {len(files)} files)")
PY

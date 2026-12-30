#!/usr/bin/env python3
"""Packs a firmware build for the web app's Install and Update (ADR-018, device-setup.md section 5).

    python3 release.py <build dir> <out dir>

Reads <build dir>/flasher_args.json and the version ESP-IDF built into the app, copies the four regions the
browser writes into <out dir>/<version>/, and writes <out dir>/manifest.json with each file's offset, size and
SHA-256. It refuses anything that would write elsewhere: the settings and key in nvs (0x9000) are never written.
"""
# Verifies: DS-PHN-005 (device-setup) [FR-PHN-024, FR-PHN-025] (the release holds exactly the four regions the browser writes)
import hashlib
import json
import re
import shutil
import sys
from pathlib import Path

# Offsets from partitions.csv; the browser checks the same list.
REGIONS = {0x0: "bootloader", 0x8000: "partition-table", 0xF000: "otadata", 0x20000: "app"}
# Settings a release must never carry: bench commands on the console, a server check that can be skipped, or a
# server compiled in (phones get theirs at setup).
MUST_BE_OFF = ("CHALKPHONE_BENCH_COMMANDS", "CHALKPHONE_SIP_TLS_INSECURE", "CHALKPHONE_HEAP_LOG", "CHALKPHONE_TLS_SPIKE")


def main(build: Path, out: Path) -> None:
    args = json.loads((build / "flasher_args.json").read_text())
    if args["extra_esptool_args"]["chip"] != "esp32s3" or args["flash_settings"]["flash_size"] != "16MB":
        sys.exit("release.py: expected an ESP32-S3 build for 16 MB flash")
    files = {int(off, 16): build / name for off, name in args["flash_files"].items()}
    if set(files) != set(REGIONS):
        sys.exit(f"release.py: flash files at {sorted(hex(o) for o in files)}, expected {sorted(hex(o) for o in REGIONS)}")
    config = json.loads((build / "config" / "sdkconfig.json").read_text())
    on = [k for k in MUST_BE_OFF if config.get(k)]
    if on or config.get("CHALKPHONE_SIP_SERVER"):
        sys.exit(f"release.py: not a release configuration: {', '.join(on + (['CHALKPHONE_SIP_SERVER'] if config.get('CHALKPHONE_SIP_SERVER') else []))}")
    desc = json.loads((build / "project_description.json").read_text())
    version = desc["project_version"]
    if not re.fullmatch(r"[0-9A-Za-z._-]{1,40}", version) or version.endswith("-dirty"):
        sys.exit(f"release.py: unusable version {version!r}: set it (version.txt) for a release build")
    dest = out / version
    dest.mkdir(parents=True, exist_ok=True)
    entries = []
    for offset, src in sorted(files.items()):
        data = src.read_bytes()
        shutil.copyfile(src, dest / src.name)
        entries.append({"name": src.name, "offset": offset, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()})
    manifest = {"version": version, "chip": "ESP32-S3", "flash_size": "16MB", "files": entries}
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"release.py: {version}, {sum(e['size'] for e in entries)} bytes in {len(entries)} files")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(Path(sys.argv[1]), Path(sys.argv[2]))

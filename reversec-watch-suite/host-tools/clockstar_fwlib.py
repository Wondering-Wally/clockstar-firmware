#!/usr/bin/env python3
"""
clockstar_fwlib.py — Host helper CLI for managing the Clockstar 2.0
nRF52840 DFU firmware library and flashing/restoring the watch over USB.

Examples:
  # 1. Stage Nordic DFU .zip packages into a local library directory
  python3 clockstar_fwlib.py stage ./my-nrf52-zips ./staged_fwlib

  # 2. Build a 2.5MB SPIFFS partition image (requires spiffsgen.py from ESP-IDF)
  python3 clockstar_fwlib.py build-spiffs ./staged_fwlib ./fwlib.bin

  # 3. Flash ONLY the firmware library partition (0x180000) to Clockstar 2.0
  python3 clockstar_fwlib.py flash-library -p /dev/cu.usbmodem101 ./fwlib.bin

  # 4. Flash the merged Clockstar 2.0 Reversec DFU Flasher firmware
  python3 clockstar_fwlib.py flash-watch -p /dev/cu.usbmodem101 ./clockstar2-reversec-dfu.bin

  # 5. Restore your stock Clockstar 2.0 backup
  python3 clockstar_fwlib.py restore-stock -p /dev/cu.usbmodem101 ~/clockstar-fw-library/v2-esp32s3/00-stock-backup.bin
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

FWLIB_OFFSET = "0x1F0000"
FWLIB_SIZE = str(0x210000)  # 2,162,688 bytes (~2.06 MB, matches partitions.csv)


def cmd_stage(args):
    raw_out = Path(args.out_dir)
    if raw_out.is_symlink():
        sys.exit(f"Error: out_dir ({raw_out}) must not be a symlink.")
    src_dir = Path(args.zip_dir).resolve()
    out_dir = raw_out.resolve()
    if out_dir == src_dir or out_dir in src_dir.parents:
        sys.exit(f"Error: out_dir ({out_dir}) must not be the same as or a parent of zip_dir ({src_dir}).")
    if out_dir.exists() and any(out_dir.iterdir()):
        if not (out_dir / "manifest.txt").exists():
            sys.exit(
                f"Error: out_dir ({out_dir}) is non-empty and does not look like a staged fwlib "
                f"(missing manifest.txt). Choose an empty directory to avoid deleting unrelated files."
            )
    out_dir.mkdir(parents=True, exist_ok=True)
    for old_f in list(out_dir.glob("*.dat")) + list(out_dir.glob("*.bin")):
        old_f.unlink()

    manifest_lines = ["# display_name|dat_filename|bin_filename"]
    count = 0

    for zpath in sorted(src_dir.glob("*.zip")):
        with zipfile.ZipFile(zpath, "r") as zf:
            if "manifest.json" not in zf.namelist():
                print(f"[SKIP] {zpath.name}: no manifest.json (not a Nordic DFU zip)")
                continue
            mf = json.loads(zf.read("manifest.json").decode("utf-8"))["manifest"]
            image_keys = [k for k in ("application", "softdevice", "bootloader", "softdevice_bootloader") if k in mf]
            if not image_keys:
                print(f"[SKIP] {zpath.name}: no firmware entry in manifest.json")
                continue
            if len(image_keys) > 1:
                print(f"[SKIP] {zpath.name}: multi-image DFU package ({', '.join(image_keys)}) is not supported on-watch; flash a single-image package or pre-install the SoftDevice first.")
                continue
            entry = mf[image_keys[0]]

            dat_member = entry["dat_file"]
            bin_member = entry["bin_file"]

            slug = zpath.stem.replace("|", "_").replace(" ", "_")[:14]
            dat_out = f"{count:02d}_{slug}.dat"
            bin_out = f"{count:02d}_{slug}.bin"

            (out_dir / dat_out).write_bytes(zf.read(dat_member))
            (out_dir / bin_out).write_bytes(zf.read(bin_member))
            manifest_lines.append(f"{slug}|{dat_out}|{bin_out}")
            print(f"[OK]   {slug}: {bin_out} ({(out_dir / bin_out).stat().st_size} B)")
            count += 1

    (out_dir / "manifest.txt").write_text("\n".join(manifest_lines) + "\n", encoding="utf-8")
    print(f"Staged {count} Nordic DFU package(s) into {out_dir}")


def cmd_build_spiffs(args):
    idf_path = os.environ.get("IDF_PATH", str(Path.home() / "esp" / "esp-idf"))
    spiffsgen = Path(idf_path) / "components" / "spiffs" / "spiffsgen.py"
    if not spiffsgen.exists():
        sys.exit(f"spiffsgen.py not found at {spiffsgen}. Set IDF_PATH or pass --spiffsgen.")

    cmd = [
        sys.executable,
        str(spiffsgen),
        FWLIB_SIZE,
        args.staged_dir,
        args.out_bin,
        "--page-size=256",
        "--obj-name-len=64",
        "--meta-len=4",
        "--use-magic",
        "--use-magic-len",
    ]
    subprocess.run(cmd, check=True)
    print(f"Built SPIFFS library image: {args.out_bin} ({Path(args.out_bin).stat().st_size} B)")


def run_esptool(port, offset, image):
    esptool_bin = shutil.which("esptool") or shutil.which("esptool.py")
    if not esptool_bin:
        sys.exit("esptool not found in PATH. Install via `brew install esptool`.")
    cmd = [
        esptool_bin,
        "--chip", "esp32s3",
        "-p", port,
        "-b", "921600",
        "write_flash",
        offset,
        image,
    ]
    print("Running:", " ".join(cmd))
    subprocess.run(cmd, check=True)


def main():
    p = argparse.ArgumentParser(description="Clockstar 2.0 nRF52840 DFU Library CLI")
    sub = p.add_subparsers(dest="cmd", required=True)

    s_stage = sub.add_parser("stage", help="Unpack Nordic DFU .zip files into a staged SPIFFS folder")
    s_stage.add_argument("zip_dir", help="Directory containing Nordic DFU .zip files")
    s_stage.add_argument("out_dir", help="Output staged directory")
    s_stage.set_defaults(func=cmd_stage)

    s_spiffs = sub.add_parser("build-spiffs", help="Build 2.5MB SPIFFS partition image from staged folder")
    s_spiffs.add_argument("staged_dir", help="Staged folder created by `stage`")
    s_spiffs.add_argument("out_bin", help="Output fwlib.bin path")
    s_spiffs.set_defaults(func=cmd_build_spiffs)

    s_flib = sub.add_parser("flash-library", help="Flash fwlib.bin to partition 0x180000 on Clockstar 2.0")
    s_flib.add_argument("-p", "--port", required=True, help="Serial port (e.g. /dev/cu.usbmodem101)")
    s_flib.add_argument("image", help="Path to fwlib.bin")
    s_flib.set_defaults(func=lambda a: run_esptool(a.port, FWLIB_OFFSET, a.image))

    s_fwatch = sub.add_parser("flash-watch", help="Flash merged Clockstar 2.0 DFU flasher binary at 0x0")
    s_fwatch.add_argument("-p", "--port", required=True, help="Serial port (e.g. /dev/cu.usbmodem101)")
    s_fwatch.add_argument("image", help="Path to merged .bin")
    s_fwatch.set_defaults(func=lambda a: run_esptool(a.port, "0x0", a.image))

    s_rest = sub.add_parser("restore-stock", help="Restore stock 4MB Clockstar 2.0 backup at 0x0")
    s_rest.add_argument("-p", "--port", required=True, help="Serial port (e.g. /dev/cu.usbmodem101)")
    s_rest.add_argument("image", help="Path to 00-stock-backup.bin")
    s_rest.set_defaults(func=lambda a: run_esptool(a.port, "0x0", a.image))

    args = p.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Package separate ESP-IDF binaries, or verify a package, without using a port."""
import argparse
import hashlib
import json
import pathlib
import re
import shutil

ROOT = pathlib.Path(__file__).resolve().parents[1]


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def source_digest():
    paths = [ROOT / name for name in
             ("CMakeLists.txt", "sdkconfig.defaults", "partitions.csv", "dependencies.lock")]
    for folder in ("main", "components"):
        paths.extend(p for p in (ROOT / folder).rglob("*") if p.is_file())
    result = hashlib.sha256()
    for path in sorted(paths):
        result.update(path.relative_to(ROOT).as_posix().encode() + b"\0" + path.read_bytes())
    return result.hexdigest()


def verify(package):
    manifest = json.loads((package / "manifest.json").read_text())
    if manifest["chip"] != "esp32s3" or manifest["mode"] not in ("DEMO", "FIELD_TEST"):
        raise ValueError("Unexpected package target or mode")
    app = "dpf_monitor.bin" if manifest["mode"] == "FIELD_TEST" else "dpf_monitor_demo.bin"
    expected = {"bootloader/bootloader.bin", "partition_table/partition-table.bin", app, "flash_args"}
    if set(manifest["sha256"]) != expected:
        raise ValueError("Unexpected package file list")
    for relative, checksum in manifest["sha256"].items():
        if digest(package / relative) != checksum:
            raise ValueError(f"SHA256 mismatch: {relative}")
    print(f"Verified {len(expected)} files: ESP32-S3 / {manifest['mode']} / {manifest['project_version']}")


def package_build(build, output):
    config = json.loads((build / "flasher_args.json").read_text())
    description = json.loads((build / "project_description.json").read_text())
    version_source = (pathlib.Path(description["idf_path"]) / "tools/cmake/version.cmake").read_text()
    idf_version = ".".join(re.search(rf"set\(IDF_VERSION_{part} (\d+)\)", version_source).group(1)
                           for part in ("MAJOR", "MINOR", "PATCH"))
    if idf_version != "5.5.5":
        raise ValueError("Package requires the verified ESP-IDF 5.5.5 toolchain")
    if description["project_name"] not in ("dpf_monitor", "dpf_monitor_demo") or description["target"] != "esp32s3":
        raise ValueError("Build is not DPF Monitor ESP32-S3")
    app = description["project_name"] + ".bin"
    mode = "FIELD_TEST" if description["project_name"] == "dpf_monitor" else "DEMO"
    expected = {"0x0": "bootloader/bootloader.bin", "0x8000": "partition_table/partition-table.bin",
                "0x10000": app}
    if config["flash_files"] != expected:
        raise ValueError("Unexpected flash layout; refusing to include extra partitions")
    output.mkdir(parents=True, exist_ok=True)
    for relative in expected.values():
        destination = output / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(build / relative, destination)
    # Use the SDK-generated flash settings and offsets. Separate binaries avoid
    # filling the NVS gap with a merged image during subsequent flashes.
    shutil.copyfile(build / "flash_args", output / "flash_args")
    manifest = {
        "project": "DPF Monitor", "project_version": description["project_version"],
        "chip": "esp32s3", "mode": mode, "board": "Waveshare SKU 33969",
        "idf_version": idf_version, "lvgl_version": "9.3.0", "bsp_version": "2.0.1",
        "source_sha256": source_digest(),
        "sha256": {relative: digest(output / relative) for relative in [*expected.values(), "flash_args"]},
        "hardware_tested": False, "vehicle_tested": False,
    }
    (output / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    verify(output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build_or_package", type=pathlib.Path)
    parser.add_argument("output", type=pathlib.Path, nargs="?", default=ROOT / "firmware/field-v0.9.22")
    parser.add_argument("--verify", action="store_true")
    args = parser.parse_args()
    if args.verify:
        verify(args.build_or_package)
    else:
        package_build(args.build_or_package, args.output)

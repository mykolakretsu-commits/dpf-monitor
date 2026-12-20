#!/usr/bin/env python3
"""Validate/export raw regeneration USB records. No ECU status interpretation."""
import argparse
import json
import pathlib
import re


class RegenExport:
    def __init__(self):
        self.header = None
        self.rows = []
        self.complete = False

    def feed(self, line):
        if "REGEN_RAW_EXPORT_BUSY" in line or "REGEN_RAW_EXPORT_ERROR" in line:
            raise ValueError("Raw export busy or failed; no complete new capture")
        if "REGEN_RAW_END error=" in line:
            raise ValueError("Raw export was cancelled or failed")
        if "REGEN_RAW_BEGIN " in line:
            if self.header is not None:
                raise ValueError("Duplicate raw export header")
            self.header = json.loads(line.split("REGEN_RAW_BEGIN ", 1)[1])
            if self.header.get("schema") != 1 or self.header.get("mode") != "DPF_REGEN_RAW" or \
                    self.header.get("ecu_status_semantics_validated") is not False or \
                    type(self.header.get("records")) is not int or not 0 <= self.header["records"] <= 96:
                raise ValueError("Unexpected raw export schema or count")
        elif "REGEN_RAW_ROW " in line and self.header is not None:
            if self.complete:
                raise ValueError("Record after completed raw export")
            row = json.loads(line.split("REGEN_RAW_ROW ", 1)[1])
            if row.get("index") != len(self.rows) or len(self.rows) >= self.header["records"]:
                raise ValueError("Raw export has missing/duplicate/out-of-order records")
            for key in ("2609", "1ABE", "11B2", "14F5", "1ABA", "1AD4", "1AD3"):
                if not re.fullmatch(r"[0-9A-F]{" + ("2" if key == "1AD3" else "4") + r"}", str(row.get("raw_" + key, ""))):
                    raise ValueError("Invalid raw payload width")
            bounds = {"valid_mask": 255, "status_kind": 5, "level_kind": 5, "status_nrc": 255,
                      "level_nrc": 255, "status_pending": 255, "level_pending": 255,
                      "status_age_ms": 65535, "level_age_ms": 65535, "user_reference": 2,
                      "boot": 2**32-1, "link": 2**32-1, "uptime_ms": 2**64-1}
            for key, maximum in bounds.items():
                if type(row.get(key)) is not int or not 0 <= row[key] <= maximum:
                    raise ValueError("Invalid raw record field: " + key)
            self.rows.append(row)
        elif "REGEN_RAW_END records=" in line and self.header is not None:
            match = re.search(r"REGEN_RAW_END records=(\d+)", line)
            if self.complete or not match or int(match[1]) != self.header["records"] or len(self.rows) != self.header["records"]:
                raise ValueError("Truncated raw export")
            self.complete = True
        return self.complete

    def result(self):
        if not self.complete:
            raise ValueError("No complete raw export")
        return {**self.header, "record_count": len(self.rows), "records": self.rows}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=pathlib.Path)
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()
    if args.output.resolve() == args.log.resolve():
        parser.error("Output must differ from input")
    export = RegenExport()
    for line in args.log.read_text(errors="replace").splitlines():
        export.feed(line)
    data = export.result()
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(data, indent=2) + "\n")
    print(f"Validated {data['record_count']} raw records; ECU status meanings remain unverified")


if __name__ == "__main__":
    main()

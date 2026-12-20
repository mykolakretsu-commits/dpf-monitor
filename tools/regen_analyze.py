#!/usr/bin/env python3
"""Offline raw-event analysis; never derives regeneration ACTIVE/INACTIVE."""
import argparse
import json
import pathlib
from regen_export import RegenExport


def _validate(data):
    if not isinstance(data, dict) or type(data.get("schema")) is not int or data["schema"] != 1:
        raise ValueError("Unexpected capture schema")
    rows = data.get("records")
    if not isinstance(rows, list) or type(data.get("record_count")) is not int or data["record_count"] != len(rows):
        raise ValueError("Truncated or malformed capture")
    if type(data.get("overwritten")) is not int or data["overwritten"] < 0 or type(data.get("persisted")) is not bool:
        raise ValueError("Missing capture persistence/overflow metadata")
    # Reuse the wire-export validator instead of accepting edited payload widths,
    # bad enum values or a capture claiming already-validated status semantics.
    parser = RegenExport()
    parser.feed("REGEN_RAW_BEGIN " + json.dumps({**data, "records": len(rows)}))
    for index, row in enumerate(rows):
        if not isinstance(row, dict) or type(row.get("index")) is not int or row["index"] != index:
            raise ValueError("Invalid record index")
        mask = row.get("valid_mask", 0)
        if type(mask) is not int or (not mask & 128 and mask & 127) or \
                (mask & 32 and row.get("status_kind") != 1) or (mask & 64 and row.get("level_kind") != 1):
            raise ValueError("Inconsistent freshness flags")
        parser.feed("REGEN_RAW_ROW " + json.dumps(row))
    parser.feed(f"REGEN_RAW_END records={len(rows)}")
    return parser.result()


def _fresh(row, bit):
    return bool(row["valid_mask"] & 128 and row["valid_mask"] & bit)


def _signed16(raw):
    number = int(raw, 16)
    return number - 65536 if number >= 32768 else number


def _context(before, after):
    # Only the existing TEST formulas from docs/live-test.md. These are context
    # for investigation, never a new temperature/soot threshold or regen rule.
    a = _signed16(before["raw_2609"]) / 100 if _fresh(before, 1) else None
    b = _signed16(after["raw_2609"]) / 100 if _fresh(after, 1) else None
    return {"soot_before_g_candidate": a, "soot_after_g_candidate": b,
            "soot_delta_g_candidate": round(b-a, 2) if a is not None and b is not None else None,
            "temperature_c_candidate": round(int(after["raw_11B2"], 16)/10-273.1, 1) if _fresh(after, 4) else None,
            "raw_1AD4": after["raw_1AD4"] if _fresh(after, 32) and after["status_age_ms"] <= 10000 else None,
            "raw_1AD3": after["raw_1AD3"] if _fresh(after, 64) and after["level_age_ms"] <= 10000 else None,
            "formulas_validated": False}


def _event(before, after):
    return {"boot": after["boot"], "link": after["link"], "from_index": before["index"], "to_index": after["index"],
            "from_uptime_ms": before["uptime_ms"], "to_uptime_ms": after["uptime_ms"],
            "sample_interval_ms": after["uptime_ms"]-before["uptime_ms"]}


def analyze_capture(data):
    capture = _validate(data)
    transitions, decreases, soot_drops, spans = [], [], [], []
    observed = {"1AD4": set(), "1AD3": set()}
    previous = {}
    scope = None
    last_time = None
    clock_gaps = disconnected = unavailable = 0
    for row in capture["records"]:
        if not row["valid_mask"] & 128:
            previous.clear(); scope = None; last_time = None
            disconnected += 1
            continue
        current_scope = (row["boot"], row["link"])
        backwards = scope == current_scope and last_time is not None and row["uptime_ms"] < last_time
        if current_scope != scope or backwards:
            previous.clear()
            if backwards:
                clock_gaps += 1
            spans.append({"boot": row["boot"], "link": row["link"], "first_index": row["index"],
                          "last_index": row["index"], "start_uptime_ms": row["uptime_ms"], "end_uptime_ms": row["uptime_ms"]})
        scope = current_scope; last_time = row["uptime_ms"]
        spans[-1].update(last_index=row["index"], end_uptime_ms=row["uptime_ms"])
        both_fresh = True
        for did, bit, kind, age in [("1AD4", 32, "status_kind", "status_age_ms"), ("1AD3", 64, "level_kind", "level_age_ms")]:
            if not (_fresh(row, bit) and row[kind] == 1 and row[age] <= 10000):
                previous.pop(did, None); both_fresh = False
                continue
            value = row["raw_" + did]
            observed[did].add(value)
            prior = previous.get(did)
            if prior and row["uptime_ms"] > prior["uptime_ms"] and prior["raw_"+did] != value:
                transitions.append({**_event(prior, row), "did": did, "before_raw": prior["raw_"+did], "after_raw": value,
                                    "changed_bits_hex": f"{int(prior['raw_'+did],16)^int(value,16):0{len(value)}X}",
                                    "context": _context(prior, row)})
            previous[did] = row
        if not both_fresh:
            unavailable += 1
        if _fresh(row, 16):
            prior = previous.get("distance")
            if prior and row["uptime_ms"] > prior["uptime_ms"] and int(row["raw_1ABA"], 16) < int(prior["raw_1ABA"], 16):
                decreases.append({**_event(prior, row), "observation": "distance_counter_decreased",
                                  "before_raw": prior["raw_1ABA"], "after_raw": row["raw_1ABA"],
                                  "before_km_candidate": int(prior["raw_1ABA"], 16)/10,
                                  "after_km_candidate": int(row["raw_1ABA"], 16)/10,
                                  "cause": "unverified_reset_wrap_or_other", "context": _context(prior, row)})
            previous["distance"] = row
        else:
            previous.pop("distance", None)
        if _fresh(row, 1):
            prior = previous.get("soot")
            if prior and row["uptime_ms"] > prior["uptime_ms"] and _signed16(row["raw_2609"]) < _signed16(prior["raw_2609"]):
                soot_drops.append({**_event(prior, row), "context": _context(prior, row)})
            previous["soot"] = row
        else:
            previous.pop("soot", None)
    return {"schema": 1, "mode": "DPF_REGEN_OBSERVATIONS", "source_record_count": capture["record_count"],
            "manual_reference_count": sum(r["user_reference"] != 0 for r in capture["records"]),
            "ecu_status_semantics_validated": False, "regeneration_conclusion": "not_inferred",
            "source_persisted": capture["persisted"], "overwritten_records": capture["overwritten"],
            "records_without_connection": disconnected, "records_with_unavailable_raw_status": unavailable,
            "clock_discontinuities": clock_gaps, "connection_spans": spans,
            "observed_raw_values": {did: sorted(values) for did, values in observed.items()},
            "raw_transition_count": len(transitions), "raw_transitions": transitions,
            "distance_counter_decreases": decreases,
            "largest_soot_decreases": sorted(soot_drops, key=lambda e: e["context"]["soot_delta_g_candidate"])[:10]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=pathlib.Path, help="Validated JSON from regen_export.py")
    parser.add_argument("--output", type=pathlib.Path, required=True)
    args = parser.parse_args()
    if args.output.resolve() == args.capture.resolve():
        parser.error("Output must differ from input")
    result = analyze_capture(json.loads(args.capture.read_text()))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(result, indent=2) + "\n")
    print(f"Records: {result['source_record_count']}; optional USER markers: {result['manual_reference_count']}")
    print(f"Raw transitions: {result['raw_transition_count']}; sampled counter decreases: {len(result['distance_counter_decreases'])}")
    print(f"Fresh raw values: {result['observed_raw_values']}")
    print(f"Disconnected records: {result['records_without_connection']}; older records overwritten: {result['overwritten_records']}")
    print("Regeneration state remains unverified; observations do not assign ACTIVE/INACTIVE.")


if __name__ == "__main__":
    main()

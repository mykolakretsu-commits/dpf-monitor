import copy
import pathlib
import sys
import unittest
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "tools"))
from regen_analyze import analyze_capture


def row(index, time_ms, *, status="0000", level="00", soot="0960", distance="03E8", temperature="127B"):
    return {"index": index, "uptime_ms": time_ms, "boot": 1, "link": 1, "valid_mask": 255,
            "status_kind": 1, "level_kind": 1, "status_nrc": 0, "level_nrc": 0,
            "status_pending": 0, "level_pending": 0, "status_age_ms": 0, "level_age_ms": 0,
            "user_reference": 0, "raw_2609": soot, "raw_1ABE": "0000", "raw_11B2": temperature,
            "raw_14F5": "0000", "raw_1ABA": distance, "raw_1AD4": status, "raw_1AD3": level}


def capture(rows):
    return {"schema": 1, "mode": "DPF_REGEN_RAW", "record_count": len(rows), "records": rows,
            "overwritten": 0, "persisted": True, "ecu_status_semantics_validated": False}


class AnalysisTests(unittest.TestCase):
    def setUp(self):
        self.rows = [row(0, 0), row(1, 60000, status="0004", level="02", soot="07D0", distance="03F2", temperature="221B"),
                     row(2, 120000, soot="00C8", distance="0000", temperature="221B")]

    def test_unmarked_trace_reports_observations_only(self):
        result = analyze_capture(capture(self.rows))
        self.assertEqual(result.get("raw_transition_count"), 4)
        self.assertEqual(result["manual_reference_count"], 0)
        self.assertFalse(result["ecu_status_semantics_validated"])
        self.assertEqual(len(result["distance_counter_decreases"]), 1)
        event = result["distance_counter_decreases"][0]
        self.assertEqual(event["before_km_candidate"], 101)
        self.assertEqual(event["after_km_candidate"], 0)
        self.assertEqual(event["context"]["soot_delta_g_candidate"], -18)
        self.assertAlmostEqual(event["context"]["temperature_c_candidate"], 600)
        self.assertEqual(result["regeneration_conclusion"], "not_inferred")

    def test_zero_status_is_not_inactive(self):
        rows = [row(0, 100), row(1, 30100)]
        result = analyze_capture(capture(rows))
        self.assertEqual(result["raw_transition_count"], 0)
        self.assertEqual(result["observed_raw_values"], {"1AD4": ["0000"], "1AD3": ["00"]})
        self.assertEqual(result["regeneration_conclusion"], "not_inferred")

    def test_connection_or_boot_gap_breaks_comparisons(self):
        for key, value in [("boot", 2), ("link", 2)]:
            rows = copy.deepcopy(self.rows)
            rows[-1][key] = value
            result = analyze_capture(capture(rows))
            self.assertEqual(result["distance_counter_decreases"], [])
        rows = copy.deepcopy(self.rows); rows[1]["valid_mask"] = 0
        result = analyze_capture(capture(rows))
        self.assertEqual(result["distance_counter_decreases"], [])
        self.assertEqual(result["raw_transition_count"], 0)

    def test_missing_freshness_breaks_each_field_independently(self):
        rows = copy.deepcopy(self.rows); rows[1]["valid_mask"] &= ~(16 | 32 | 64)
        result = analyze_capture(capture(rows))
        self.assertEqual(result["distance_counter_decreases"], [])
        self.assertEqual(result["raw_transition_count"], 0)
        self.assertEqual(len(result["largest_soot_decreases"]), 2)

    def test_clock_rollback_is_a_gap(self):
        rows = copy.deepcopy(self.rows); rows[-1]["uptime_ms"] = 1
        result = analyze_capture(capture(rows))
        self.assertEqual(result["distance_counter_decreases"], [])
        self.assertEqual(result["clock_discontinuities"], 1)

    def test_references_are_optional_and_do_not_set_status(self):
        rows = copy.deepcopy(self.rows); rows[1]["user_reference"] = 2
        result = analyze_capture(capture(rows))
        self.assertEqual(result["manual_reference_count"], 1)
        self.assertEqual(result["regeneration_conclusion"], "not_inferred")

    def test_signed_soot_and_counter_wrap_are_not_regeneration_rules(self):
        rows = [row(0, 100, soot="FF9C", distance="FFFF"), row(1, 30100, soot="0000", distance="0000")]
        result = analyze_capture(capture(rows))
        self.assertEqual(result["largest_soot_decreases"], []) # -1 to0 is an increase.
        self.assertEqual(result["distance_counter_decreases"][0]["cause"], "unverified_reset_wrap_or_other")
        self.assertEqual(result["regeneration_conclusion"], "not_inferred")

    def test_stale_status_and_empty_capture(self):
        rows = copy.deepcopy(self.rows); rows[1]["status_age_ms"] = 10001
        result = analyze_capture(capture(rows))
        self.assertTrue(all(event["did"] != "1AD4" for event in result["raw_transitions"]))
        empty = analyze_capture(capture([]))
        self.assertEqual(empty["observed_raw_values"], {"1AD4": [], "1AD3": []})
        self.assertEqual(empty["connection_spans"], [])

    def test_malformed_or_truncated_export_rejected(self):
        for key, value in [("record_count", 2), ("ecu_status_semantics_validated", True)]:
            data = capture(copy.deepcopy(self.rows)); data[key] = value
            with self.assertRaises(ValueError): analyze_capture(data)
        rows = copy.deepcopy(self.rows); rows[0]["raw_1AD4"] = "0"
        with self.assertRaises(ValueError): analyze_capture(capture(rows))


if __name__ == "__main__":
    unittest.main()

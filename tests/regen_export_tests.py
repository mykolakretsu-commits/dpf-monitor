import copy
import json
import pathlib
import sys
import unittest
sys.path.insert(0,str(pathlib.Path(__file__).resolve().parents[1]/"tools"))
from regen_export import RegenExport


class ExportTests(unittest.TestCase):
    def setUp(self):
        self.header={"schema":1,"mode":"DPF_REGEN_RAW","records":1,"ecu_status_semantics_validated":False}
        self.row={"index":0,"uptime_ms":123,"boot":1,"link":2,"valid_mask":255,
                  "status_kind":1,"level_kind":1,"status_nrc":0,"level_nrc":0,
                  "status_pending":0,"level_pending":0,"status_age_ms":100,"level_age_ms":200,"user_reference":0}
        for key in ["2609","1ABE","11B2","14F5","1ABA","1AD4"]:self.row["raw_"+key]="0000"
        self.row["raw_1AD3"]="00"
    def header_line(self):return "regen_raw: REGEN_RAW_BEGIN "+json.dumps(self.header)
    def row_line(self,row=None):return "regen_raw: REGEN_RAW_ROW "+json.dumps(self.row if row is None else row)
    def test_complete_zero_does_not_mean_inactive(self):
        p=RegenExport();p.feed("REGEN_RAW_END records=8") # An old tail before this BEGIN.
        p.feed(self.header_line());p.feed(self.row_line());self.assertTrue(p.feed("REGEN_RAW_END records=1"))
        self.assertEqual(p.result()["records"][0]["user_reference"],0)
        self.assertFalse(p.result()["ecu_status_semantics_validated"])
    def test_busy_never_accepts_old_end(self):
        p=RegenExport()
        with self.assertRaises(ValueError):p.feed("REGEN_RAW_EXPORT_BUSY")
        with self.assertRaises(ValueError):p.result()
    def test_no_header_and_truncation(self):
        p=RegenExport();p.feed("REGEN_RAW_END records=1")
        with self.assertRaises(ValueError):p.result()
        p.feed(self.header_line())
        with self.assertRaises(ValueError):p.feed("REGEN_RAW_END records=1")
    def test_duplicate_or_wrong_width_or_enum(self):
        for key,value in [("index",1),("raw_1AD4","000000"),("status_kind",6),("user_reference",3),("boot",-1)]:
            p=RegenExport();p.feed(self.header_line());row=copy.deepcopy(self.row);row[key]=value
            with self.assertRaises(ValueError):p.feed(self.row_line(row))
        p=RegenExport();p.feed(self.header_line());p.feed(self.row_line())
        with self.assertRaises(ValueError):p.feed(self.row_line())
    def test_cancel_and_allocation(self):
        for line in ["REGEN_RAW_END error=cancelled","REGEN_RAW_EXPORT_ERROR PSRAM unavailable"]:
            with self.assertRaises(ValueError):RegenExport().feed(line)


if __name__=="__main__":unittest.main()

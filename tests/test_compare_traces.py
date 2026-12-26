import sys
import io
import contextlib
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from compare_traces import compare, neutral_under_request, read_lap
from response import intervals
from compare_traces import list_captures, ot_flags, delivery_evidence
from overtake import events, export


def trace(active):
    rows = []
    for i in range(3):
        budget = "geometry_floor" if i == 0 else "straight_budget"
        prior, scale = (1 if i == 0 else 0.3, 0.3) if active else (1, 1)
        rows.append(
            f"[loader] [adaptive-ers-trace] row={i+1} t_s={i/10} seq={i*6} gen=1 session=15 "
            f"car=12 participant=32 player=1 ai=0 lap=4 dist_m={100+i*8+active} speed_mps={80-active} "
            f"soc_pct=90 capacity_j=4000000 deploy_w={200000-100000*active} harvest_k_w=0 "
            f"gear=5 gear_known=1 throttle=1 brake=0 raw_mode=1 strategy=Race control={active} "
            f"budget={budget} prior_scale={prior} layer={'active' if active else 'native'} "
            f"applied_scale={scale} gate={'eligible' if active else 'stock'} "
            "track_m=6400 driver_id=-1 track=Test Circuit\n")
    return "".join(rows)


class TraceTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / "loader.log"

    def load(self, text, control=1):
        self.path.write_text("other message\n" + text, encoding="utf-8")
        return read_lap(self.path, 4, control)

    def test_weekend(self):
        begin = "[adaptive-ers] trace started car=12\n"
        race = trace(1).replace("gen=1", "gen=2")
        quali = trace(1).replace("session=15", "session=5")
        self.path.write_text(begin + quali + begin + trace(0) + begin + race, encoding="utf8")
        with self.assertRaises(ValueError):
            read_lap(self.path, 4, 1)
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            list_captures(self.path)
        self.assertIn("capture=3 gen=2 session=15", output.getvalue())
        stock = read_lap(self.path, 4, 0, session=15, gen=1)
        active = read_lap(self.path, 4, 1, capture=3)
        self.assertEqual(compare(stock, active)[0]["stock_capture"], 2)
        with self.assertRaises(ValueError):
            compare(stock, read_lap(self.path, 4, 1, session=5))
        with self.assertRaises(ValueError):
            read_lap(self.path, 4, 1, gen=9)
        self.path.write_text(begin + race + begin + race, encoding="utf8")
        with self.assertRaises(ValueError):
            read_lap(self.path, 4, 1, gen=2)
        self.assertEqual(len(read_lap(self.path, 4, 1, capture=2)), 3)

    def test_transition_export(self):
        event = ("[adaptive-ers-overtake] gen=12 session=15 seq=44 car=0 participant=5 driver_id=4 number=9 "
                 "player=1 ai=0 lap=1 dist_m=45.2 speed_kmh=295 soc_pct=65 raw_mode=1 control=1 "
                 "deploy_w=205000 harvest_k_w=0 ot_slot=2 ot_avail=0 ot_active=1 active_delta=1 track=Las Vegas")
        availability = event.replace("active_delta=1", "active_delta=0")
        ai = event.replace("player=1 ai=0", "player=0 ai=1").replace("205000", "140000")
        output = io.StringIO()
        groups = export([event, availability, ai], output)
        self.assertEqual(groups[("Las Vegas", 15, 12, 1, "player")], [2, 1, 205.])
        self.assertEqual(groups[("Las Vegas", 15, 12, 1, "AI")], [1, 1, 140.])
        self.assertIn("availability", output.getvalue())
        with self.assertRaises(ValueError):
            list(events([event.replace("ot_active=1", "ot_active=0")]))
        self.assertEqual(ot_flags(dict(ot="unconfirmed", ot_avail="1", ot_active="1")), (None, None))
        self.assertEqual(ot_flags(dict(ot="changed", ot_avail="0", ot_active="1")), (0, 1))

    def test_refusal_evidence(self):
        row = dict(outcome="BLOCKED_DEPLOYMENT", prior_nominal_w="350000", deploy_w=0, harvest_k_w=0,
                   deploy_left_j="50000", no_delivery_s=.5)
        self.assertEqual(delivery_evidence(row), "neutral_under_request")
        for key, value, expect in (("deploy_left_j", "nan", "allowance_unknown"),
                                   ("deploy_left_j", 0, "lap_limit"), ("harvest_k_w", 14000, "recovery_under_request"),
                                   ("prior_nominal_w", "nan", "unknown"), ("outcome", "RESERVE_HOLD", "reserve_hold")):
            self.assertEqual(delivery_evidence({**row, key: value}), expect)

    def test_nearest_eligible(self):
        active = self.load(trace(1))
        active[-1]["dist_m"] = 115
        for key, value in (("gear", 6), ("raw_mode", 3), ("brake", .5), ("epoch", 2)):
            with self.subTest(key=key):
                stock = self.load(trace(0), 0)
                stock[-1][key] = value
                result = compare(stock, active)
                self.assertEqual([(r["dist_m"], r["stock_dist_m"]) for r in result],
                                 [(109, 108), (115, 108)])

    def test_distance_boundary_and_tie(self):
        stock = self.load(trace(0), 0)
        active = self.load(trace(1))[:2]
        for at, expected in ((98, 108), (112, 108), (113, 116), (126, 116)):
            active[-1]["dist_m"] = at
            self.assertEqual(compare(stock, active)[0]["stock_dist_m"], expected)
        active[-1]["dist_m"] = 126.01
        with self.assertRaisesRegex(ValueError, "within 10 m: 0"):
            compare(stock, active)

    def test_prior_command(self):
        pairs = compare(self.load(trace(0), 0), self.load(trace(1)))
        self.assertEqual(len(pairs), 2)
        first = pairs[0]
        self.assertEqual(first["delta_kmh"], -3.6)
        self.assertEqual(first["active_deploy_kw"], 100)
        self.assertEqual(first["prior_scale"], 0.3)
        self.assertEqual(first["prior_budget"], "geometry_floor")

    def test_ai_intent_tracks_prior_command(self):
        data = trace(1).replace(" track=", " ai_intent=Attack track=", 1)
        for rows in (list(intervals(data.splitlines())), compare(self.load(trace(0), 0), self.load(data))):
            self.assertEqual(rows[0]["prior_ai_intent"], "Attack")
            self.assertIsNone(rows[1]["prior_ai_intent"])

    def test_power_alignment(self):
        stock = self.load(trace(0), 0)
        self.assertIsNone(compare(stock, self.load(trace(1)))[0]["delivered_fraction"])
        data = trace(1).replace(" track=", " max_w=350000 planner_w=350000 base_cell=0.4 applied_cell=1 track=", 1)
        data = data.replace("deploy_w=100000", "deploy_w=141400")
        first, second = compare(stock, self.load(data))
        self.assertEqual(first["prior_nominal_kw"], 350)
        self.assertAlmostEqual(first["delivered_fraction"], .404)
        self.assertIsNone(second["prior_applied_cell"])

    def test_measured_diagnostics_and_prior_plan(self):
        stock = self.load(trace(0).replace(" track=", " flow=DEPLOYING track="), 0)
        data = trace(1).replace("deploy_w=100000", "deploy_w=0").splitlines()
        fields = [
            "flow=DEPLOYING outcome=DELIVERING prior_nominal_w=150000 pre_feedback_w=300000 hold=0",
            "flow=NEUTRAL outcome=BLOCKED_DEPLOYMENT limit=NONE prior_nominal_w=210000 "
            "pre_feedback_w=5000 hold=1 mfd_index=1 no_delivery_s=0.6 step_s=0.091",
            "flow=NEUTRAL outcome=RESERVE_HOLD limit=HARVEST prior_nominal_w=0 no_delivery_s=0",
        ]
        data = "\n".join(line.replace(" track=", f" {extras} track=")
                         for line, extras in zip(data, fields))
        pairs = compare(stock, self.load(data))
        self.assertEqual(pairs[0]["stock_flow"], "DEPLOYING")
        for first, second in (pairs, list(intervals(data.splitlines()))):
            self.assertEqual(first["flow"], "NEUTRAL")
            self.assertEqual(first["outcome"], "BLOCKED_DEPLOYMENT")
            self.assertEqual(first["limit"], "NONE")
            self.assertEqual(first["no_delivery_s"], .6)
            self.assertEqual(first["step_s"], .091)
            self.assertEqual(first["mfd_index"], 1)
            self.assertEqual(first["prior_nominal_w"], 210000)
            self.assertEqual(first["prior_nominal_kw"], 210)
            self.assertEqual(first["delivered_fraction"], 0)
            self.assertEqual(first["pre_feedback_w"], 5000)
            self.assertEqual(first["prior_pre_feedback_w"], 300000)
            self.assertEqual(first["hold"], 1)
            self.assertEqual(first["prior_hold"], 0)
            self.assertEqual(second["prior_hold"], 1)
            self.assertEqual(second["outcome"], "RESERVE_HOLD")
            self.assertIsNone(second["delivered_fraction"])

    def test_explicit_unknown_and_legacy_command(self):
        data = trace(1).replace(" track=", " max_w=350000 applied_cell=1 track=")
        samples = list(intervals(data.splitlines()))
        self.assertIsNone(samples[0]["outcome"])
        self.assertEqual(samples[0]["prior_nominal_kw"], 350)
        data = data.replace(" track=", " prior_nominal_w=nan track=")
        for first in (next(intervals(data.splitlines())), compare(self.load(trace(0), 0), self.load(data))[0]):
            self.assertIsNone(first["prior_nominal_w"])
            self.assertIsNone(first["prior_nominal_kw"])
            self.assertIsNone(first["delivered_fraction"])

    def test_neutral_under_request(self):
        self.assertTrue(neutral_under_request(10, .999, 0))
        for args in [(0, 0, 0), (None, 0, 0), (350, 1, 0), (350, 0, 1), (350, -1, 0)]:
            self.assertFalse(neutral_under_request(*args))

    def test_residual_and_epoch(self):
        data = trace(1).replace(" track=", " epoch=4 max_w=350000 applied_cell=0 track=")
        samples = list(intervals(data.splitlines()))
        self.assertEqual(len(samples), 2)
        self.assertEqual(samples[-1]["prior_nominal_kw"], 0)
        self.assertEqual(samples[-1]["residual_kw"], 100)
        self.assertIsNone(samples[-1]["delivered_fraction"])
        self.assertAlmostEqual(samples[-1]["zero_command_s"], .2)
        changed = data.replace("epoch=4", "epoch=3", 1)
        self.assertEqual(len(list(intervals(changed.splitlines()))), 1)
        self.assertEqual(len(compare(self.load(trace(0), 0), self.load(changed))), 1)
        stock = list(intervals(trace(0).splitlines()))
        self.assertIsNone(stock[0]["prior_nominal_kw"])

    def test_overtake_and_rewind(self):
        data = trace(1).replace("raw_mode=1", "raw_mode=2", 1)
        samples = list(intervals(data.splitlines()))
        self.assertEqual(len(samples), 1)
        self.assertAlmostEqual(samples[0]["since_overtake_s"], .2)
        self.assertFalse(list(intervals(data.replace("dist_m=117", "dist_m=1").splitlines())))

    def test_floor(self):
        stock = self.load(trace(0), 0)
        data = trace(1).replace(" track=", " prior_floor=0.75 applied_floor=0.75 track=")
        self.assertEqual(compare(stock, self.load(data))[0]["prior_floor"], 0.75)
        with self.assertRaises(ValueError):
            self.load(trace(0).replace(" track=", " applied_floor=0.75 track="), 0)

    def test_mixed_and_corrupt(self):
        for old, new in [("gen=1", "gen=2"), ("dist_m=109", "dist_m=90"),
                         ("prior_scale=1", "prior_scale=nan"), ("control=1", "control=0"),
                         ("gate=eligible", "gate=grid"), ("row=2", "row=9")]:
            with self.subTest(field=old), self.assertRaises(ValueError):
                self.load(trace(1).replace(old, new, 1))
        with self.assertRaises(ValueError):
            self.load(trace(1) + trace(1))
        with self.assertRaises(ValueError):
            self.load(trace(0).replace("prior_scale=1", "prior_scale=0.5"), 0)

    def test_incomparable_runs(self):
        stock = self.load(trace(0), 0)
        for old, new in [("Test Circuit", "Other Circuit"), ("gear=5", "gear=4"),
                         ("brake=0", "brake=0.5"), ("raw_mode=1", "raw_mode=3"),
                         ("driver_id=-1", "driver_id=2"), ("dist_m=1", "dist_m=2")]:
            with self.subTest(field=old), self.assertRaises(ValueError):
                compare(stock, self.load(trace(1).replace(old, new)))
        # Gaps break command attribution even when the lap is otherwise usable.
        active = self.load(trace(1).replace("t_s=0.1", "t_s=0.4").replace("t_s=0.2", "t_s=0.5"))
        self.assertEqual(len(compare(stock, active)), 1)


if __name__ == "__main__":
    unittest.main()

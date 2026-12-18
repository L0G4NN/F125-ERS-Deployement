"""Exercise the ERS summary tool with synthetic 10 Hz telemetry."""
import csv
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

TOOLS = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(TOOLS))
from summary import summaries


def sample(i, **overrides):
    fields = dict(row=i + 1, t_s=i / 10, seq=i * 6, gen=1, session=15,
                  car=12, participant=32, driver_id=44, player=1, ai=0, lap=4,
                  dist_m=100 + 9 * i, speed_mps=90.28, soc_pct=23, capacity_j=4000000,
                  deploy_w=0, harvest_k_w=0, harvest_h_w=0, max_w=350000,
                  gear=8, gear_known=1, throttle=1, brake=0, steer=0, raw_mode=1,
                  strategy="Race", control=1, budget="soc_taper", prior_scale=0,
                  applied_scale=0, layer="active", gate="eligible", epoch=1, assist=1,
                  track_m=5793)
    fields.update(overrides)
    body = " ".join(f"{key}={value}" for key, value in fields.items())
    return f"[loader] [adaptive-ers-trace] {body} track=Monza Test\n"


def monza():
    # 340 kW for 2 s drains 680 kJ, or 17 percentage points of a 4 MJ store.
    for i in range(20):
        yield sample(i, soc_pct=40 - i * .85, deploy_w=340000, prior_scale=1, applied_scale=1)
    for i in range(20, 30):
        yield sample(i, prior_scale=int(i == 20))
    for i in range(30, 36):
        yield sample(i, soc_pct=23 + (i - 30) * .25, throttle=0, brake=.7,
                     harvest_k_w=100000, layer="native", gate="inputs")


class SummaryTests(unittest.TestCase):
    def test_monza_plateau_then_braking(self):
        rows = list(summaries(monza()))
        lap, = [r for r in rows if r["kind"] == "lap"]
        straight, = [r for r in rows if r["kind"] == "straight"]
        self.assertEqual(straight["end_reason"], "brake")
        self.assertAlmostEqual(straight["entry_soc_pct"], 40)
        self.assertAlmostEqual(straight["cut_soc_pct"], 23)
        self.assertAlmostEqual(straight["braking_soc_pct"], 23)
        for row in (lap, straight):
            self.assertAlmostEqual(row["neutral_s"], 1)
            self.assertAlmostEqual(row["neutral_m"], 90)
            self.assertAlmostEqual(row["deploy_kj"], 680)
        self.assertAlmostEqual(straight["duration_s"], 3)
        self.assertAlmostEqual(straight["harvest_kj"], 0)
        self.assertAlmostEqual(lap["duration_s"], 3.5)
        self.assertAlmostEqual(lap["end_soc_pct"], 24.25)
        self.assertAlmostEqual(lap["harvest_kj"], 50)
        self.assertAlmostEqual(lap["braking_harvest_kj"], 50)
        self.assertAlmostEqual(lap["full_throttle_harvest_kj"], 0)

    def test_neutral_does_not_imply_a_reserve_hold(self):
        lines = [sample(i, flow="NEUTRAL", step_s=.1, outcome=outcome,
                        deploy_left_j=400000, harvest_left_j=120000)
                 for i, outcome in enumerate(("BLOCKED_DEPLOYMENT", "BLOCKED_DEPLOYMENT",
                                              "RESERVE_HOLD", "UNKNOWN"))]
        rows = list(summaries(lines))
        self.assertEqual(len(rows), 2)
        for row in rows:
            self.assertAlmostEqual(row["neutral_s"], .3)
            self.assertAlmostEqual(row["blocked_deployment_s"], .2)
            self.assertAlmostEqual(row["blocked_deployment_m"], 18)
            self.assertAlmostEqual(row["reserve_hold_s"], .1)
            self.assertEqual(row["start_deploy_left_j"], 400000)
            self.assertEqual(row["end_harvest_left_j"], 120000)

    def test_recovery_with_speed_loss(self):
        for change, expected in (({}, 1), ({"brake": .5}, 0), ({"throttle": .8}, 0),
                                 ({"gear": 7}, 0), ({"harvest_k_w": 0}, 0)):
            with self.subTest(change=change):
                lines = []
                for i in range(6):
                    fields = dict(harvest_k_w=20000, speed_mps=90-i*.2)
                    if i == 5:
                        fields.update(change)
                    lines.append(sample(i, **fields))
                lap = list(summaries(lines))[-1]
                self.assertEqual(lap["superclipping_candidate"], expected)
                self.assertAlmostEqual(lap["recovery_speed_loss_kmh"], 3.6*expected)

    def test_irregular_intervals_and_recovery(self):
        lines = [sample(0, t_s=0, deploy_w=150000),
                 sample(1, t_s=.08, harvest_k_w=50000),
                 sample(2, t_s=.28, throttle=0, brake=.6, harvest_k_w=200000),
                 sample(3, t_s=.40, throttle=0, brake=.6, harvest_k_w=200000)]
        lap, = [r for r in summaries(lines) if r["kind"] == "lap"]
        self.assertAlmostEqual(lap["deploy_kj"], 12)
        self.assertAlmostEqual(lap["full_throttle_harvest_kj"], 10)
        self.assertAlmostEqual(lap["braking_harvest_kj"], 24)
        self.assertAlmostEqual(lap["harvest_kj"], 34)

    def test_controller_step_precedes_wall_time(self):
        # 0.2 simulator seconds over 0.3 seconds on the wall clock.
        lines = [sample(0, t_s=0, deploy_w=100000, step_s=.1),
                 sample(1, t_s=.15, deploy_w=200000, step_s=.08),
                 sample(2, t_s=.30, step_s=.12)]
        lap, = [r for r in summaries(lines) if r["kind"] == "lap"]
        self.assertAlmostEqual(lap["duration_s"], .20)
        self.assertAlmostEqual(lap["deploy_kj"], 32)

    def test_invalid_power_breaks_capture(self):
        lines = [sample(0), sample(1), sample(2, deploy_w="nan"), sample(3), sample(4)]
        before, after = [r for r in summaries(lines) if r["kind"] == "lap"]
        self.assertEqual(before["end_reason"], "gap")
        self.assertAlmostEqual(before["neutral_s"] + after["neutral_s"], .2)

    def test_discontinuities_do_not_invent_energy_or_distance(self):
        for changes in (dict(t_s=.7), dict(epoch=2), dict(gen=2), dict(car=5),
                        dict(dist_m=10), dict(row=20)):
            with self.subTest(changes=changes):
                lines = [sample(i, deploy_w=100000) for i in (0, 1)]
                for i in (2, 3):
                    update = dict(changes)
                    for field, step in (("t_s", .1), ("dist_m", 9), ("row", 1)):
                        if field in update:
                            update[field] += (i - 2) * step
                    lines.append(sample(i, deploy_w=100000, **update))
                rows = list(summaries(lines))
                for kind in ("lap", "straight"):
                    segments = [r for r in rows if r["kind"] == kind]
                    self.assertEqual(len(segments), 2)
                    for segment in segments:
                        self.assertAlmostEqual(segment["duration_s"], .1)
                        self.assertAlmostEqual(segment["distance_m"], 9)
                        self.assertAlmostEqual(segment["deploy_kj"], 10)

    def test_corner_splits_straight_but_upshift_does_not(self):
        lines = [sample(0, gear=7), sample(1), sample(2, steer=.3),
                 sample(3), sample(4)]
        rows = list(summaries(lines))
        lap, = [r for r in rows if r["kind"] == "lap"]
        first, second = [r for r in rows if r["kind"] == "straight"]
        self.assertAlmostEqual(lap["distance_m"], 36)
        self.assertAlmostEqual(first["distance_m"], 18)
        self.assertAlmostEqual(second["distance_m"], 9)
        self.assertIsNone(first["braking_soc_pct"])
        self.assertIsNone(first["cut_soc_pct"])

    def test_timing_line_splits_straight(self):
        rows = list(summaries([sample(0, dist_m=5778), sample(1, dist_m=5787),
                               sample(2, dist_m=3, lap=5), sample(3, dist_m=12, lap=5)]))
        for kind in ("lap", "straight"):
            previous, current = [r for r in rows if r["kind"] == kind]
            self.assertEqual(previous["end_reason"], "lap")
            self.assertEqual([previous["lap"], current["lap"]], [4, 5])
            self.assertAlmostEqual(previous["neutral_m"], 9)
            self.assertAlmostEqual(current["neutral_m"], 9)

    def test_cli_csv(self):
        with tempfile.TemporaryDirectory() as directory:
            log = Path(directory) / "loader.log"
            dest = Path(directory) / "summary.csv"
            log.write_text("unrelated log entry\n" + "".join(monza()), encoding="utf8")
            args = [sys.executable, "-B", str(TOOLS / "summary.py"), str(log), str(dest)]
            result = subprocess.run(args, capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stderr)
            with dest.open(encoding="utf8", newline="") as stream:
                rows = list(csv.DictReader(stream))
            self.assertCountEqual([r["kind"] for r in rows], ["lap", "straight"])
            self.assertTrue(all(r["track"] == "Monza Test" for r in rows))
            for row in rows:
                self.assertAlmostEqual(float(row["deploy_kj"]), 680)


if __name__ == "__main__":
    unittest.main()

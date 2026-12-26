"""Summarise each uninterrupted lap segment and observed straight in an ERS trace.

Power integration uses interval-start deploy and MGU-K recovery, held until
the next sample. Times use the simulation step when present, otherwise the
monotonic log clock. Never infer unobserved energy across a gap or lap line.
Straight forecasts show the first paired geometric/effective remaining time.
Legacy traces can supply a separate geometric forecast in horizon_s.
Full-throttle metrics require at least 95% throttle, and sustained neutral
time counts entire consecutive neutral runs of at least 0.5 seconds.
"""
import argparse
import csv
import math
from itertools import chain
from pathlib import Path

from compare_traces import MARKER, delivery_evidence, ot_flags
from response import read_row


FLOWS = ("neutral", "deploying", "harvesting", "mixed")
OUTCOMES = ("reserve_hold", "zero_request", "residual_deployment", "limit_reached",
            "low_delivery", "blocked_deployment", "partial_delivery", "delivering", "unknown")
STRAIGHT_COLUMNS = (
    "forecast_at_m", "forecast_at_s", "forecast_cut_s", "forecast_usable_kj",
    "neutral_start_m", "neutral_start_s", "geometric_remaining_s", "effective_remaining_s", "effective_window_pct",
    "entry_controller_elapsed_s", "last_controller_elapsed_s", "peak_controller_neutral_s",
    "entry_tactical_target_pct", "last_tactical_target_pct", "full_throttle_neutral_s",
    "sustained_neutral_s", "longest_neutral_run_s", "full_throttle_harvest_s",
    "useful_delivery_s", "useful_delivery_kj", "first_delivery_kw", "peak_delivery_kw", "last_delivery_kw",
)


def optional(row, name):
    try:
        value = float(row.get(name, "nan"))
    except (ValueError, TypeError):
        return None
    return value if math.isfinite(value) else None


def samples(lines):
    """None breaks continuity without discarding later valid parts of a run."""
    for line in lines:
        if MARKER not in line:
            if any(token in line for token in ("[adaptive-ers] track=", "[adaptive-ers] trace started",
                                               "[adaptive-ers] trace reset")):
                yield None
            continue
        try:
            row = read_row(line.split(MARKER, 1)[1])
            length = float(row["track_m"])
            if (row["gate"] == "invalid" or row["lap"] < 0 or not math.isfinite(length)
                    or length <= 0 or not 0 <= row["dist_m"] <= length
                    or not 0 <= row["soc_pct"] <= 100 or not 0 <= row["throttle"] <= 1
                    or not 0 <= row["brake"] <= 1 or min(row["deploy_w"], row["harvest_k_w"]) < 0):
                yield None
                continue
            row["dt"] = float(row["step_s"]) if "step_s" in row else None
            row["straight"] = (row["throttle"] >= .90 and row["brake"] <= .02
                               and abs(float(row.get("steer", "nan"))) <= .10)
            # The native classifier sees unrounded watts. For legacy logs only,
            # classify from the whole-watt fields using the same 1 kW threshold.
            if "flow" in row:
                row["flow"] = row["flow"].lower()
                if row["flow"] not in FLOWS:
                    yield None
                    continue
            else:
                deploying = row["deploy_w"] >= 1000
                harvesting = row["harvest_k_w"] >= 1000
                row["flow"] = ("mixed" if deploying else "harvesting") if harvesting else (
                    "deploying" if deploying else "neutral")
            row["deploying"] = row["flow"] in ("deploying", "mixed")
            for key in ("deploy_left_j", "harvest_left_j"):
                row[key] = optional(row, key)
            yield row
        except (ValueError, KeyError):
            yield None


def interval_end(prev, cur):
    if (cur is None or cur["key"] != prev["key"] or cur["row"] != prev["row"] + 1
            or cur["seq"] <= prev["seq"] or not 0 < cur["t_s"] - prev["t_s"] <= .25
            or (cur["dt"] is None) != (prev["dt"] is None)
            or (cur["dt"] is not None and not 0 < cur["dt"] <= .25)):
        return "gap"
    if cur["lap"] == prev["lap"] + 1:
        return "lap"
    if cur["lap"] != prev["lap"] or cur["dist_m"] < prev["dist_m"]:
        return "gap"
    return None


class Segment:
    def __init__(self, kind, segment, start):
        self.kind = kind
        self.segment = segment
        self.start = start
        self.cut = None
        self.recovery_start = None
        self.recovery_duration = 0.
        self.speed_loss = 0.
        self.modes = set()
        self.strategies = set()
        self.straight_metrics = dict.fromkeys(STRAIGHT_COLUMNS)
        self.neutral_run_s = 0.
        if kind == "straight":
            self.straight_metrics.update(full_throttle_neutral_s=0., sustained_neutral_s=0.,
                                         longest_neutral_run_s=0., full_throttle_harvest_s=0.,
                                         useful_delivery_s=0., useful_delivery_kj=0.)
            self.straight_metrics["entry_controller_elapsed_s"] = optional(start, "elapsed_s")
            self.straight_metrics["entry_tactical_target_pct"] = optional(start, "tactical_target_pct")
        self.totals = dict(duration_s=0., distance_m=0., deploy_kj=0., harvest_kj=0.,
                           braking_harvest_kj=0., full_throttle_harvest_kj=0.)
        self.first_block = None
        self.totals.update(ot_known_s=0., ot_active_s=0., ot_available_s=0., ot_unknown_s=0.,
                           neutral_under_request_s=0., recovery_under_request_s=0., allowance_unknown_s=0.)
        for state in FLOWS + OUTCOMES:
            self.totals[state + "_s"] = self.totals[state + "_m"] = 0.

    def add(self, prev, cur):
        dt = cur["dt"] if cur["dt"] is not None else cur["t_s"] - prev["t_s"]
        metres = cur["dist_m"] - prev["dist_m"]
        self.modes.add(prev["raw_mode"])
        self.strategies.add(prev.get("strategy", "unknown"))
        t = self.totals
        available, active = ot_flags(prev)
        if active is None:
            t["ot_unknown_s"] += dt
        else:
            t["ot_known_s"] += dt
            t["ot_active_s"] += active * dt
            t["ot_available_s"] += available * dt
        evidence = delivery_evidence(prev)
        if evidence in ("neutral_under_request", "recovery_under_request", "allowance_unknown"):
            t[evidence + "_s"] += dt
            if self.first_block is None:
                self.first_block = prev
        t["duration_s"] += dt
        t["distance_m"] += metres
        t["deploy_kj"] += prev["deploy_w"] * dt / 1000
        recovered = prev["harvest_k_w"] * dt / 1000
        t["harvest_kj"] += recovered
        if prev["brake"] > .02:
            t["braking_harvest_kj"] += recovered
        elif prev["throttle"] >= .95:
            t["full_throttle_harvest_kj"] += recovered
        if self.kind == "straight":
            self.add_straight_interval(prev, dt)
        # Flag a coincidence for review. A speed drop can also reflect drag,
        # traffic or gradient. Do not count the transition into braking.
        def recovering(point):
            return (point["straight"] and point["throttle"] >= .95 and
                    point["flow"] == "harvesting" and point["harvest_k_w"] >= 10000
                    and point["gear_known"] and 1 <= point["gear"] <= 8)
        if (recovering(prev) and recovering(cur) and prev["gear"] == cur["gear"]
                and prev["raw_mode"] == cur["raw_mode"]):
            if self.recovery_start is None:
                self.recovery_start = prev["speed_mps"]
            self.recovery_duration += dt
            if self.recovery_duration + 1e-9 >= .5:
                self.speed_loss = max(self.speed_loss, (self.recovery_start - cur["speed_mps"]) * 3.6)
        else:
            self.recovery_start = None
            self.recovery_duration = 0.
        outcome = prev.get("outcome", "unknown").lower()
        for state in (prev["flow"], outcome if outcome in OUTCOMES else "unknown"):
            t[state + "_s"] += dt
            t[state + "_m"] += metres
        if (self.cut is None and prev["straight"] and cur["straight"]
                and prev["deploying"] and not cur["deploying"]):
            self.cut = cur

    def add_straight_interval(self, prev, dt):
        metrics = self.straight_metrics
        if metrics["effective_remaining_s"] is None:
            geometric = optional(prev, "run_s")
            effective = optional(prev, "effective_s")
            if geometric is not None and geometric > 0 and effective is not None and effective > 0:
                usable = optional(prev, "usable_j")
                metrics.update(forecast_at_m=prev["dist_m"], forecast_at_s=prev["t_s"],
                               forecast_cut_s=prev["t_s"] + effective,
                               forecast_usable_kj=usable / 1000 if usable is not None else None,
                               geometric_remaining_s=geometric, effective_remaining_s=effective,
                               effective_window_pct=100 * effective / geometric)
            elif metrics["forecast_at_m"] is None:
                # Legacy run_s could already exclude refused cells.
                if "effective_s" not in prev:
                    geometric = optional(prev, "horizon_s")
                if geometric is not None and geometric > 0:
                    metrics.update(forecast_at_m=prev["dist_m"], geometric_remaining_s=geometric)
        metrics["last_controller_elapsed_s"] = optional(prev, "elapsed_s")
        metrics["last_tactical_target_pct"] = optional(prev, "tactical_target_pct")
        neutral = optional(prev, "neutral_s")
        peak = metrics["peak_controller_neutral_s"]
        if neutral is not None and (peak is None or neutral > peak):
            metrics["peak_controller_neutral_s"] = neutral

        full_throttle = prev["throttle"] >= .95
        if full_throttle and prev["flow"] == "neutral":
            previous_run = self.neutral_run_s
            if previous_run == 0:
                self.neutral_start = prev
            self.neutral_run_s += dt
            metrics["full_throttle_neutral_s"] += dt
            metrics["longest_neutral_run_s"] = max(metrics["longest_neutral_run_s"], self.neutral_run_s)
            if self.neutral_run_s + 1e-9 >= .5:
                if metrics["neutral_start_m"] is None:
                    metrics.update(neutral_start_m=self.neutral_start["dist_m"], neutral_start_s=self.neutral_start["t_s"])
                metrics["sustained_neutral_s"] += dt if previous_run + 1e-9 >= .5 else self.neutral_run_s
        else:
            self.neutral_run_s = 0.
        if full_throttle and prev["flow"] in ("harvesting", "mixed"):
            metrics["full_throttle_harvest_s"] += dt
        if full_throttle and prev["deploying"]:
            kw = prev["deploy_w"] / 1000
            metrics["useful_delivery_s"] += dt
            metrics["useful_delivery_kj"] += kw * dt
            if metrics["first_delivery_kw"] is None:
                metrics["first_delivery_kw"] = metrics["peak_delivery_kw"] = kw
            metrics["peak_delivery_kw"] = max(metrics["peak_delivery_kw"], kw)
            metrics["last_delivery_kw"] = kw

    def finish(self, end, reason):
        start = self.start
        row = dict(kind=self.kind, segment=self.segment, track=start["track"],
                   gen=start["gen"], session=start["session"], car=start["car"],
                   driver_id=start["driver_id"], player=start["player"], ai=start["ai"],
                   participant=start["participant"], lap=start["lap"], control=start["control"],
                   assist=start.get("assist"), epoch=start.get("epoch"),
                   strategy="|".join(sorted(self.strategies)),
                   raw_mode="|".join(map(str, sorted(self.modes))),
                   time_source="step_s" if start["dt"] is not None else "t_s",
                   end_reason=reason, entry_soc_pct=start["soc_pct"], end_soc_pct=end["soc_pct"],
                   cut_soc_pct=self.cut["soc_pct"] if self.cut else None,
                   recovery_speed_loss_kmh=round(self.speed_loss, 3),
                   superclipping_candidate=int(self.speed_loss >= 2),
                   cut_m=self.cut["dist_m"] if self.cut else None,
                   cut_t_s=self.cut["t_s"] if self.cut else None,
                   cut_seq=self.cut["seq"] if self.cut else None,
                   cut_outcome=self.cut.get("outcome") if self.cut else None,
                   braking_soc_pct=end["soc_pct"] if reason == "brake" else None)
        block = self.first_block
        row.update(first_block_m=block["dist_m"] if block else None,
                   first_block_kmh=round(block["speed_mps"] * 3.6, 2) if block else None,
                   first_block_soc_pct=block["soc_pct"] if block else None,
                   first_block_nominal_kw=float(block["prior_nominal_w"])/1000 if block else None,
                   first_block_deploy_kw=block["deploy_w"]/1000 if block else None,
                   first_block_harvest_kw=block["harvest_k_w"]/1000 if block else None,
                   first_block_left_j=block["deploy_left_j"] if block else None,
                   first_block_ot_active=ot_flags(block)[1] if block else None,
                   first_block_evidence=delivery_evidence(block) if block else None)
        for prefix, point in (("start_", start), ("end_", end)):
            for name in ("row", "seq", "t_s", "deploy_left_j", "harvest_left_j"):
                row[prefix + name] = point[name]
            row[prefix + "m"] = point["dist_m"]
            row[prefix + "kmh"] = round(point["speed_mps"] * 3.6, 3)
        row.update((key, round(value, 6)) for key, value in self.totals.items())
        row.update((key, None if value is None else round(value, 6))
                   for key, value in self.straight_metrics.items())
        return row


def summaries(lines):
    """Yield straight rows followed by their parent lap segment. Skip isolated samples."""
    prev = lap = straight = None
    segment = 0
    for cur in samples(lines):
        if prev is not None:
            reason = interval_end(prev, cur)
            if reason:
                if straight:
                    yield straight.finish(prev, reason)
                if lap:
                    yield lap.finish(prev, reason)
                lap = straight = None
            else:
                if lap is None:
                    segment += 1
                    lap = Segment("lap", segment, prev)
                lap.add(prev, cur)
                if prev["straight"]:
                    if straight is None:
                        straight = Segment("straight", segment, prev)
                    straight.add(prev, cur)
                    if not cur["straight"]:
                        if cur["brake"] > .02:
                            reason = "brake"
                        else:
                            reason = "lift" if cur["throttle"] < .90 else "steer"
                        yield straight.finish(cur, reason)
                        straight = None
        prev = cur
    if straight:
        yield straight.finish(prev, "eof")
    if lap:
        yield lap.finish(prev, "eof")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("csv", type=Path, help="new file for both lap and straight rows")
    args = parser.parse_args()
    laps = straights = gaps = 0
    try:
        with args.log.open(encoding="utf8", errors="replace") as stream:
            rows = summaries(stream)
            first = next(rows, None)
            if first is None:
                parser.error("no continuous trace intervals. Check trace capture and sample timing.")
            with args.csv.open("x", encoding="utf8", newline="") as dest:
                writer = csv.DictWriter(dest, fieldnames=first.keys())
                writer.writeheader()
                for record in chain([first], rows):
                    writer.writerow(record)
                    if record["kind"] == "lap":
                        laps += 1
                        gaps += record["end_reason"] == "gap"
                    else:
                        straights += 1
    except OSError as error:
        parser.error(str(error))
    print(f"{laps} lap segments, {straights} straight segments, {gaps} lap segments ended by gaps.")


if __name__ == "__main__":
    main()

"""Compare full-throttle samples from two Adaptive ERS 0.7.1 and later loader logs."""
import argparse
import csv
import math
import statistics
from bisect import bisect_left
from pathlib import Path

MARKER = "[adaptive-ers-trace] "
IDENTITY = "track track_m session car participant driver_id player ai capacity_j".split()
NUMBERS = "t_s dist_m speed_mps soc_pct deploy_w harvest_k_w throttle brake prior_scale applied_scale".split()


def read_lap(path, lap, control):
    """Read one continuous lap (or part of it). Reject ambiguous captures."""
    rows = []
    with path.open(encoding="utf-8", errors="replace") as stream:
        for number, line in enumerate(stream, 1):
            if MARKER not in line:
                continue
            text, _, track = line.split(MARKER, 1)[1].partition(" track=")
            fields = dict(pair.split("=", 1) for pair in text.split() if "=" in pair)
            if fields.get("lap") != str(lap):
                continue
            fields["track"] = track.strip()
            try:
                if not fields["track"]:
                    raise ValueError("missing track (use complete 0.7.1 and later trace lines)")
                if fields["control"] != str(control):
                    raise ValueError("unexpected Apply ERS strategies setting")
                for key in NUMBERS:
                    fields[key] = float(fields[key])
                    if not math.isfinite(fields[key]):
                        raise ValueError(f"unknown {key}")
                for key in ("row", "seq", "gen", "gear", "gear_known", "raw_mode"):
                    fields[key] = int(fields[key])
                fields["identity"] = tuple(fields[k] for k in IDENTITY)
                if not 0 <= fields["dist_m"] <= float(fields["track_m"]):
                    raise ValueError("invalid lap distance")
                if not 0 <= fields["prior_scale"] <= 1 or not 0 <= fields["applied_scale"] <= 1:
                    raise ValueError("invalid layer scale")
                for key in ("prior_floor", "applied_floor"):
                    fields[key] = float(fields.get(key, 0))
                    if not 0 <= fields[key] <= 1 or (not control and fields[key] != 0):
                        raise ValueError("invalid gear floor")
                if not control and (fields["prior_scale"] != 1 or fields["applied_scale"] != 1
                                    or fields["layer"] != "native" or fields["gate"] != "stock"):
                    raise ValueError("stock capture contains a deployment adjustment")
                if control and fields["gate"] in {"grid", "no_car_ops", "lifecycle"}:
                    raise ValueError(f"control blocked by {fields['gate']}")
                if fields["layer"] in {"cleanup_pending", "apply_failed", "identity_mismatch", "unavailable"}:
                    raise ValueError(f"unconfirmed deployment state {fields['layer']}")
                if not fields["budget"] or not fields["strategy"]:
                    raise ValueError("missing decision")
                if rows:
                    prev = rows[-1]
                    if (fields["identity"] != prev["identity"] or fields["gen"] != prev["gen"]
                            or fields["row"] != prev["row"] + 1 or fields["seq"] <= prev["seq"]
                            or fields["t_s"] < prev["t_s"] or fields["dist_m"] < prev["dist_m"]):
                        raise ValueError("ambiguous lap, identity change or rewind")
            except (KeyError, ValueError) as error:
                raise ValueError(f"{path} line {number} — {error}") from error
            rows.append(fields)
    if len(rows) < 2:
        raise ValueError(f"{path} needs at least two trace rows on lap {lap}")
    return rows


def stable(previous, current):
    # The current sample sees the prior command. Avoid shifts, gaps and mode changes.
    return (0 < current["t_s"] - previous["t_s"] <= 0.25
            and previous.get("epoch") == current.get("epoch")
            and previous.get("assist") == current.get("assist")
            and previous["gear"] == current["gear"] and current["gear"] in range(1, 9)
            and previous["raw_mode"] == current["raw_mode"] and current["raw_mode"] in (1, 3)
            and previous["strategy"] == current["strategy"]
            and previous["applied_scale"] == current["prior_scale"]
            and previous.get("applied_floor", 0) == current.get("prior_floor", 0)
            and all(p["gear_known"] and p["throttle"] >= .9 and p["brake"] <= .02
                    and p["gate"] in {"eligible", "stock", "negative_power"} for p in (previous, current)))


def power_fields(previous, current):
    # Align the verified command at t-1 with the measurement at t.
    def value(row, name):
        number = float(row.get(name, "nan"))
        return number if math.isfinite(number) else None

    maximum = value(previous, "max_w")
    planner = value(previous, "planner_w")
    cell = value(previous, "applied_cell")
    # The v0.14 tracker already aligned the nominal command to this sample.
    # Preserve an explicit unknown across interruptions, even if an old cell
    # is readable. Only reconstruct the command for legacy trace formats.
    if "prior_nominal_w" in current:
        nominal = value(current, "prior_nominal_w")
    else:
        nominal = maximum * cell if maximum and cell is not None and cell >= 0 else None
    return dict(prior_base_cell=value(previous, "base_cell"), prior_applied_cell=cell,
                prior_target_soc_pct=value(previous, "target_soc_pct"),
                prior_pre_feedback_w=value(previous, "pre_feedback_w"),
                prior_hold=value(previous, "hold"),
                prior_planner_kw=None if planner is None else planner / 1000,
                prior_nominal_kw=None if nominal is None else nominal / 1000,
                prior_nominal_w=nominal,
                residual_kw=current["deploy_w"]/1000 if nominal == 0 else None,
                slew_kw_s=(current["deploy_w"]-previous["deploy_w"])/(1000*(current["t_s"]-previous["t_s"])),
                delivered_fraction=None if not nominal else current["deploy_w"] / nominal,
                flow=current.get("flow"), outcome=current.get("outcome"), limit=current.get("limit"),
                no_delivery_s=value(current, "no_delivery_s"), step_s=value(current, "step_s"),
                pre_feedback_w=value(current, "pre_feedback_w"),
                hold=value(current, "hold"), mfd_index=value(current, "mfd_index"))


def neutral_under_request(nominal_kw, deploy_kw, harvest_k_kw):
    """Measured samples only. A neutral interval can have several causes."""
    return (nominal_kw is not None and nominal_kw >= 10
            and 0 <= deploy_kw < 1 and 0 <= harvest_k_kw < 1)


def compare(stock, active):
    if stock[0]["identity"] != active[0]["identity"]:
        raise ValueError("different track, session type, car, driver, role or battery capacity")
    # Index only stable endpoints. A closer shift or mode change must not
    # hide another compatible sample in the same 10 m window.
    groups = {}
    for prev, row in zip(stock, stock[1:]):
        if stable(prev, row):
            distances, rows = groups.setdefault((row["gear"], row["raw_mode"]), ([], []))
            distances.append(row["dist_m"])
            rows.append(row)
    pairs = []
    eligible = compatible = 0
    for previous, current in zip(active, active[1:]):
        if not stable(previous, current):
            continue
        eligible += 1
        group = groups.get((current["gear"], current["raw_mode"]))
        if not group:
            continue
        compatible += 1
        distances, rows = group
        at = current["dist_m"]
        right = bisect_left(distances, at)
        candidates = rows[max(0, right - 1):right + 1]
        reference = min(candidates, key=lambda row: abs(row["dist_m"] - at))
        if abs(reference["dist_m"] - at) > 10:
            continue
        pairs.append(dict(
            dist_m=at, stock_dist_m=reference["dist_m"], gear=current["gear"], raw_mode=current["raw_mode"],
            stock_kmh=round(reference["speed_mps"] * 3.6, 2), active_kmh=round(current["speed_mps"] * 3.6, 2),
            delta_kmh=round((current["speed_mps"] - reference["speed_mps"]) * 3.6, 2),
            stock_soc_pct=reference["soc_pct"], active_soc_pct=current["soc_pct"],
            stock_deploy_kw=reference["deploy_w"] / 1000, active_deploy_kw=current["deploy_w"] / 1000,
            stock_harvest_k_kw=reference["harvest_k_w"] / 1000, active_harvest_k_kw=current["harvest_k_w"] / 1000,
            prior_scale=current["prior_scale"], prior_floor=current.get("prior_floor", 0), prior_budget=previous["budget"], strategy=previous["strategy"],
            prior_ai_intent=previous.get("ai_intent"), stock_flow=reference.get("flow"),
            **power_fields(previous, current)))
    if not pairs:
        raise ValueError(f"0 matches. Active intervals: {len(active)-1}, stable full-throttle: {eligible}, "
                         f"with stable stock gear/mode: {compatible}, within 10 m: 0")
    return pairs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stock", type=Path)
    parser.add_argument("active", type=Path)
    parser.add_argument("--lap", required=True, type=int, help="lap number in the stock log, also used for active by default")
    parser.add_argument("--active-lap", type=int)
    parser.add_argument("--csv", type=Path, help="create a new CSV with the matched samples")
    args = parser.parse_args()
    try:
        lap = args.active_lap if args.active_lap is not None else args.lap
        pairs = compare(read_lap(args.stock, args.lap, 0), read_lap(args.active, lap, 1))
        if args.csv:
            with args.csv.open("x", encoding="utf-8", newline="") as stream:
                writer = csv.DictWriter(stream, fieldnames=list(pairs[0]))
                writer.writeheader()
                writer.writerows(pairs)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    worst = min(pairs, key=lambda p: p["delta_kmh"])
    median = statistics.median(p["delta_kmh"] for p in pairs)
    print(f"{len(pairs)} matched samples. Median speed difference (active minus stock) {median:+.2f} km/h.")
    print(f"Lowest difference {worst['delta_kmh']:+.2f} km/h at {worst['dist_m']:.1f} m, "
          f"active SOC {worst['active_soc_pct']:.1f}%, prior scale {worst['prior_scale']:.0%} "
          f"({worst['strategy']}, {worst['prior_budget']}).")
    full = [p for p in pairs if p["prior_applied_cell"] == 1 and p["prior_nominal_kw"]]
    if full:
        print(f"{len(full)} matched full-cell samples. Median nominal power "
              f"{statistics.median(p['prior_nominal_kw'] for p in full):.1f} kW, "
              f"median delivered {statistics.median(p['active_deploy_kw'] for p in full):.1f} kW.")
    neutral = sum(neutral_under_request(p["prior_nominal_kw"], p["active_deploy_kw"],
                                        p["active_harvest_k_kw"]) for p in pairs)
    print(f"{neutral} matched active samples with at least 10 kW nominal "
          "and less than 1 kW each of deployment and K recovery.")
    print("These are sample comparisons. Check traffic, Boost, tyres, fuel and entry speed before attributing a loss.")


if __name__ == "__main__":
    main()

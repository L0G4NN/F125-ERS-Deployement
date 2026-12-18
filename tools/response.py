"""Extract matched command/measurement intervals from a single stock or controlled log."""
import argparse
import csv
import math
from pathlib import Path

from compare_traces import IDENTITY, MARKER, NUMBERS, neutral_under_request, power_fields, stable


def read_row(text):
    body, sep, track = text.partition(" track=")
    if not sep or not track.strip():
        raise ValueError("incomplete trace")
    row = dict(pair.split("=", 1) for pair in body.split() if "=" in pair)
    row["track"] = track.strip()
    for field in NUMBERS + ["prior_floor", "applied_floor"]:
        row[field] = float(row.get(field, 0) if field.endswith("_floor") else row[field])
        if not math.isfinite(row[field]):
            raise ValueError("non-finite " + field)
    for field in ("row", "seq", "lap", "gear", "gear_known", "raw_mode"):
        row[field] = int(row[field])
    row["key"] = tuple(row[f] for f in IDENTITY + ["gen", "control"]) + (row.get("epoch"), row.get("assist"))
    return row


def intervals(lines):
    prev = last_overtake = zero_since = None
    for number, line in enumerate(lines, 1):
        if "[adaptive-ers] track=" in line:
            prev = None
        if MARKER not in line:
            continue
        try:
            cur = read_row(line.split(MARKER, 1)[1])
            if (not prev or cur["key"] != prev["key"] or cur["row"] != prev["row"]+1
                    or cur["seq"] <= prev["seq"] or cur["lap"] != prev["lap"]
                    or not 0 < cur["t_s"]-prev["t_s"] <= .25
                    or cur["dist_m"] < prev["dist_m"]):
                prev = last_overtake = zero_since = None
            if cur["raw_mode"] == 2:
                last_overtake = cur["t_s"]
            if cur["gate"] == "invalid" or cur["layer"] not in ("active", "native"):
                prev = last_overtake = zero_since = None
                continue
            if prev and stable(prev, cur):
                fields = power_fields(prev, cur)
                if fields["prior_nominal_kw"] == 0:
                    if zero_since is None:
                        zero_since = prev["t_s"]
                else:
                    zero_since = None
                yield dict(row=cur["row"], seq=cur["seq"], t_s=cur["t_s"], lap=cur["lap"], car=cur["car"], ai=cur["ai"],
                           track=cur["track"], gen=cur["gen"], session=cur["session"],
                           prior_ai_intent=prev.get("ai_intent"),
                           strategy=cur["strategy"], native_mode=cur["raw_mode"], gear=cur["gear"],
                           control=cur["control"], assist=cur.get("assist"), dist_m=cur["dist_m"],
                           kmh=cur["speed_mps"]*3.6, soc_pct=cur["soc_pct"],
                           deploy_kw=cur["deploy_w"]/1000, harvest_kw=cur["harvest_k_w"]/1000,
                           since_overtake_s=None if last_overtake is None else cur["t_s"]-last_overtake,
                           zero_command_s=None if zero_since is None else cur["t_s"]-zero_since,
                           **fields)
            else:
                zero_since = None
            prev = cur
        except (ValueError, KeyError) as error:
            raise ValueError(f"line {number} has invalid trace data ({error})") from error


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("csv", type=Path)
    args = parser.parse_args()
    count = residual = recovery = neutral = 0
    with args.log.open(encoding="utf8", errors="replace") as stream, args.csv.open("x", newline="") as dest:
        for row in intervals(stream):
            if not count:
                writer = csv.DictWriter(dest, fieldnames=row)
                writer.writeheader()
            writer.writerow(row)
            count += 1
            residual += row["prior_nominal_kw"] == 0 and row["deploy_kw"] >= 1
            recovery += ((row["prior_applied_cell"] or 0) >= .95 and 0 <= row["deploy_kw"] < 1
                         and row["harvest_kw"] >= 10)
            neutral += neutral_under_request(row["prior_nominal_kw"], row["deploy_kw"], row["harvest_kw"])
    print(f"{count} intervals, {residual} residual samples, {recovery} near-full recovery samples")
    print(f"{neutral} samples with at least 10 kW nominal "
          "and less than 1 kW each of deployment and K recovery.")


if __name__ == "__main__":
    main()

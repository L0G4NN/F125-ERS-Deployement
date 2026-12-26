"""Export observed Overtake flag transitions and compare driver groups at activation."""
import argparse
import csv
import math
from pathlib import Path

MARKER = "[adaptive-ers-overtake] "
FIELDS = "gen session seq car participant driver_id number player ai lap raw_mode control ot_slot ot_avail ot_active active_delta".split()


def events(stream):
    for number, line in enumerate(stream, 1):
        if MARKER not in line:
            continue
        text, _, track = line.split(MARKER, 1)[1].partition(" track=")
        raw = dict(pair.split("=", 1) for pair in text.split() if "=" in pair)
        try:
            row = {field: int(raw[field]) for field in FIELDS}
            for field in ("dist_m", "speed_kmh", "soc_pct", "deploy_w", "harvest_k_w"):
                row[field] = float(raw[field])
                if not math.isfinite(row[field]):
                    raise ValueError(field)
            delta = row["active_delta"]
            if (not track.strip() or (row["player"], row["ai"]) not in ((0, 1), (1, 0))
                    or row["control"] not in (0, 1) or not 0 <= row["ot_slot"] < 24
                    or row["ot_avail"] not in (0, 1) or row["ot_active"] not in (0, 1)
                    or row["ot_active"] - delta not in (0, 1)):
                raise ValueError("inconsistent event")
        except (KeyError, ValueError) as error:
            raise ValueError(f"invalid Overtake event on line {number}: {error}") from error
        row.update(track=track.strip(), role="player" if row["player"] else "AI",
                   change={1: "activation", -1: "deactivation", 0: "availability"}[delta])
        yield row


def export(stream, output):
    groups = {}
    writer = None
    for event in events(stream):
        if writer is None:
            writer = csv.DictWriter(output, fieldnames=event.keys())
            writer.writeheader()
        writer.writerow(event)
        key = tuple(event[k] for k in ("track", "session", "gen", "control", "role"))
        stats = groups.setdefault(key, [0, 0, 0.0])
        stats[0] += 1
        if event["change"] == "activation":
            stats[1] += 1
            stats[2] += event["deploy_w"] / 1000
    return groups


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("csv", type=Path)
    args = parser.parse_args()
    try:
        with args.log.open(encoding="utf8", errors="replace") as src, args.csv.open("x", newline="", encoding="utf8") as dst:
            groups = export(src, dst)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    if not groups:
        print("No observed flag changes. Check trace coverage, UDP 2026, driver identities and packet 16.")
        return
    for key, (changes, starts, power) in sorted(groups.items()):
        track, session, gen, control, role = key
        mean = f"{power/starts:.1f} kW" if starts else "unknown"
        print(f"{track} session={session} gen={gen} control={control} {role} | {changes} changes, "
              f"{starts} observed activations, mean deployment at activation {mean}")
    print("AI counts cover all included opponents. Missed transitions and manual Boost presses cannot be inferred.")


if __name__ == "__main__":
    main()

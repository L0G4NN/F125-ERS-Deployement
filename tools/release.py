"""Synchronise preview links and startup banner with the manifest. Run from repo root."""
import argparse
import json
import re
from pathlib import Path

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sync", action="store_true", help="update README and startup version")
    parser.add_argument("--notes", type=Path, help="write the current changelog section")
    args = parser.parse_args()
    version = json.loads(Path("swofty.json").read_text(encoding="utf8"))["version"]
    semver = r"[0-9]+\.[0-9]+\.[0-9]+"
    if not re.fullmatch(semver, version):
        raise SystemExit("Expected numeric major.minor.patch")
    history = Path("CHANGELOG.md").read_text(encoding="utf8").split("\n## ")[1:]
    if not history or history[0].splitlines()[0] != version or not history[0].partition("\n")[2].strip():
        raise SystemExit("Add release notes for " + version + " at the top of CHANGELOG.md")
    base = f"Adaptive-ERS-2026-{version}-preview"
    url = f"https://github.com/L0G4NN/F125-ERS-Deployement/releases/download/v{version}-preview/{base}"
    links = f"**[Download v{version} for Windows]({url}.swoftyaddon)** · [ZIP]({url}.zip) · [Changelog](CHANGELOG.md)"
    for name, pattern, replacement in [
        ("README.md", r"^\*\*\[Download v.*$", links),
        ("native/src/plugin.cpp", rf"v{semver} ERS Strategy", f"v{version} ERS Strategy"),
    ]:
        path = Path(name)
        old = path.read_text(encoding="utf8")
        new, count = re.subn(pattern, replacement, old, flags=re.M)
        if count != 1:
            raise SystemExit("Expected one version marker in " + name)
        if old != new:
            if not args.sync:
                raise SystemExit("Run python tools/release.py --sync and commit " + name)
            path.write_text(new, encoding="utf8")
    if args.notes:
        args.notes.write_text(history[0].partition("\n")[2].strip()+"\n", encoding="utf8")
    print(version)

if __name__ == "__main__":
    main()

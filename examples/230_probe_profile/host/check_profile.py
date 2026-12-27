#!/usr/bin/env python3
"""The host's half of 230_probe_profile: a profile taken through the printer held against the image's own measurement.

    check_profile.py TREE [TARGET] [--seconds S] [--tolerance POINTS]

Asks `kvasir_bench.py profile` (the printer's `sample`: a Kvasir probe samples DWT_PCSR by itself, a J-Link is read
read by read) and `kvasir_bench.py log` for the image's last `PROFILE|SHARE` line, and compares each spin function's
share of the samples ("-- self") with the share the image measured with its cycle clock. A sample in the clock read the
spin makes, or in a helper the compiler outlined from it, counts for another function: the profile's share may be
lower by up to --tolerance points (default 5), never higher by more than 2.

Prints `PROFILE|HOST|PASS|...` or `PROFILE|HOST|FAIL|...`; exit 0 on PASS, 1 on FAIL.
"""
import argparse
import pathlib
import re
import subprocess
import sys

BENCH = pathlib.Path(__file__).resolve(
).parents[4] / "Kvasir_SDK" / "tools" / "kvasir_bench.py"
SHARE = re.compile(
    r"PROFILE\|SHARE\|ProfileHot::spin (\d+) permille\|ProfileWarm::spin (\d+) permille")
SELF_ROW = re.compile(r"^\s*([\d.]+) %\s+(.*)$")


def bench(*args):
    return subprocess.run([sys.executable, "-B", str(BENCH), *args], capture_output=True, text=True, check=True).stdout


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tree")
    parser.add_argument("target", nargs="?",
                        default="230_probe_profile_sanitize")
    parser.add_argument("--seconds", type=float, default=5)
    parser.add_argument("--tolerance", type=float, default=5)
    parser.add_argument("--debug-probe", metavar="WHERE",
                        help="handed to kvasir_bench: the printer sits on that Kvasir probe, whatever the tree names")
    args = parser.parse_args()
    probe = ["--debug-probe", args.debug_probe] if args.debug_probe else []

    profile = bench("profile", args.tree, args.target, *probe,
                    "--seconds", str(args.seconds), "--top", "8")
    print(profile, end="")
    shares = SHARE.findall(bench("log", args.tree, args.target,
                           *probe, "--last", "50", "--grep", r"PROFILE\|SHARE"))
    if not shares:
        print("PROFILE|HOST|FAIL|no PROFILE|SHARE line in the log")
        return 1
    measured = {"ProfileHot::spin": int(
        shares[-1][0]) / 10, "ProfileWarm::spin": int(shares[-1][1]) / 10}

    sampled = {}
    section = None
    for line in profile.splitlines():
        if line.startswith("-- "):
            section = line[3:]
            continue
        row = SELF_ROW.match(line)
        if section == "self" and row:
            for name in measured:
                if name in row.group(2):
                    sampled[name] = float(row.group(1))

    failures = []
    for name, own in measured.items():
        got = sampled.get(name)
        verdict = "ok"
        if got is None:
            verdict = "not among the profile's functions"
        elif got < own - args.tolerance or got > own + 2:
            verdict = f"off by {got - own:+.1f} points"
        print(
            f"PROFILE|HOST|{name}|image {own:.1f} %|profile {got if got is not None else '-'} %|{verdict}")
        if verdict != "ok":
            failures.append(f"{name} {verdict}")
    top = next((SELF_ROW.match(line).group(2) for line in profile.split("-- self\n", 1)[-1].splitlines()
                if SELF_ROW.match(line)), "")
    if "ProfileHot::spin" not in top:
        failures.append(f"the hottest function is {top}")
    if failures:
        print("PROFILE|HOST|FAIL|" + "|".join(failures))
        return 1
    print("PROFILE|HOST|PASS|the hottest function is ProfileHot::spin, both shares as the image measured them")
    return 0


if __name__ == "__main__":
    sys.exit(main())

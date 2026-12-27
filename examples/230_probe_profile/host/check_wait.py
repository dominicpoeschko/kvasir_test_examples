#!/usr/bin/env python3
"""The host's half of 230_probe_profile's wait: two moments told by a wait on the probe, held against the image's period.

    check_wait.py TREE [TARGET] [--tolerance MS] [--debug-probe WHERE]
    check_wait.py --self-test

Asks `kvasir_bench.py peek ... ProfileReport::count --until changed` twice. The image counts the word up with every
PROFILE|SHARE line, one every 5 s; the answer to a wait has the values and the moment on the host's clock. Between the
two moments lie as many periods as the word went up by, to --tolerance ms (default 50: the image reports at the end of a
10 ms frame, and a wait goes to the probe in slices of 10 ms).

Prints `PROFILE|WAIT|PASS|...` or `PROFILE|WAIT|FAIL|...`; exit 0 on PASS, 1 on FAIL.
"""
import argparse
import pathlib
import re
import subprocess
import sys
from dataclasses import dataclass

BENCH = pathlib.Path(__file__).resolve(
).parents[4] / "Kvasir_SDK" / "tools" / "kvasir_bench.py"
WORD = "ProfileReport::count"
PERIOD_S = 5   # main.cpp reportEvery
TIMEOUT_S = 12
HIT = re.compile(re.escape(WORD) +
                 r": (\d+) -> (\d+) \(0x[0-9a-f]+\) after [\d.]+ ms, at unix ([\d.]+) s")


@dataclass
class Moment:
    first: int
    last: int
    unix_s: float


def moment(text: str) -> Moment | None:
    hit = HIT.search(text)
    return Moment(int(hit.group(1)), int(hit.group(2)), float(hit.group(3))) if hit else None


def judge(answers: list[str], tolerance_ms: float) -> tuple[bool, str]:
    """The two waits' output -> whether they fit the image's period, and the line that says so."""
    moments = [moment(text) for text in answers]
    for n, (text, at) in enumerate(zip(answers, moments), 1):
        if at is None:
            return False, f"wait {n} did not end with a value: {text.strip() or 'no answer'}"
        if at.last != at.first + 1:
            return False, f"wait {n} saw {at.first} -> {at.last}: a count was missed, or the image started again"
    one, two = moments
    periods = two.last - one.last
    if periods < 1:
        return False, f"the word went from {one.last} to {two.last}: the image started again"
    apart_ms = (two.unix_s - one.unix_s) * 1000
    off_ms = apart_ms - periods * PERIOD_S * 1000
    line = f"{one.last} -> {two.last}: {apart_ms:.1f} ms apart, {off_ms:+.1f} ms off {periods} x {PERIOD_S} s"
    return abs(off_ms) <= tolerance_ms, line


def answer(first: int, last: int, unix_s: float) -> str:
    return f"{WORD}: {first} -> {last} (0x{last:x}) after 1234.567 ms, at unix {unix_s:.6f} s (the log's recv_time clock)\n"


SELF_TEST = (
    ("one period", [answer(3, 4, 100.0), answer(
        4, 5, 105.012)], True, "+12.0 ms off 1 x 5 s"),
    ("two periods, the second wait began late", [
     answer(3, 4, 100.0), answer(5, 6, 109.99)], True, "off 2 x 5 s"),
    ("too early", [answer(3, 4, 100.0), answer(
        4, 5, 104.9)], False, "-100.0 ms off"),
    ("too late", [answer(3, 4, 100.0), answer(
        4, 5, 105.051)], False, "+51.0 ms off"),
    ("a wait that timed out", [answer(3, 4, 100.0),
                               f"TIMEOUT after 12 s: {WORD} changed never held; it was 4, is 4 (0x4)\n"],
     False, "wait 2 did not end with a value: TIMEOUT"),
    ("no answer", ["", ""], False,
     "wait 1 did not end with a value: no answer"),
    ("a count missed", [answer(3, 5, 100.0), answer(
        5, 6, 105.0)], False, "wait 1 saw 3 -> 5"),
    ("a reset within a wait", [answer(7, 0, 100.0), answer(
        0, 1, 105.0)], False, "wait 1 saw 7 -> 0"),
    ("a reset between the waits", [answer(7, 8, 100.0), answer(
        0, 1, 110.0)], False, "the image started again"),
)


def self_test() -> int:
    failures = 0
    for name, answers, want, text in SELF_TEST:
        ok, line = judge(answers, 50)
        if ok != want or text not in line:
            failures += 1
            print(
                f"check_wait self-test {name}: wanted {want} and {text!r}, got {ok}: {line}")
    print(
        f"check_wait: {'FAILED' if failures else 'ok'} (self-test, {len(SELF_TEST)} cases)")
    return 1 if failures else 0


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("tree", nargs="?")
    parser.add_argument("target", nargs="?",
                        default="230_probe_profile_sanitize")
    parser.add_argument("--tolerance", type=float, default=50, metavar="MS")
    parser.add_argument("--debug-probe", metavar="WHERE",
                        help="handed to kvasir_bench: the printer sits on that Kvasir probe, whatever the tree names")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if args.tree is None:
        parser.error("the build tree, or --self-test")
    probe = ["--debug-probe", args.debug_probe] if args.debug_probe else []

    answers = []
    for _ in range(2):
        run = subprocess.run([sys.executable, "-B", str(BENCH), "peek", args.tree, args.target, WORD, *probe,
                              "--until", "changed", "--timeout", str(TIMEOUT_S)],
                             capture_output=True, text=True)
        print(run.stdout, end="")
        answers.append(run.stdout or run.stderr)
    ok, line = judge(answers, args.tolerance)
    print(f"PROFILE|WAIT|{'PASS' if ok else 'FAIL'}|{line}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())

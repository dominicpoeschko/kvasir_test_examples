#!/usr/bin/env python3
"""The host's half of 229_probe_line_numbers: every numbered line once and in order in a printer's log files.

    check_lines.py LOG_DIR [--since ISO-TIME] [--allow-repeat-at-files] [--min-lines N]

Reads the printer's `*.rttlog` files in LOG_DIR (CSV: time, channel, file, line, function, level, ns, message, ...) in
the order of their names (the printer names them by its start time), takes the message field, and splits it into boots
at each `LINES|START|boot <b>|...`. Inside a boot the lines `LINES|<n>` must run 0, 1, 2, ... without a gap and without
a repeat; a boot may end anywhere (a reset or a flash cuts it; the lines the target wrote after the reader's last look
are gone with the reset). Lines before the first START (a boot the files do not begin with) must run on by one too,
from wherever they begin.

A gap is a failure unless the target dropped those lines itself and said so: its loss ledger (uc_log's
LossPolicy::Counted) counts every record that did not fit its RTT ring, and the printer writes each count into its
status log ("the target dropped N log records"). The lines missing in all boots together may be at most the drops the
status logs since --since report (a dropped record can also be a line without a number); such a run passes as
"accounted", and says so. --no-loss makes every gap a failure.

The one repeat that is allowed with --allow-repeat-at-files is the one the printer's place keeper states
(uc_log/probe/PlaceKeeper.hpp): a printer killed between the write of its rows and the write of its place writes those
rows again into the next printer's file - a run of lines repeated at the very start of a file, right behind the same
lines at the end of the file before it. Anything else is a failure.

Prints one line per boot and `LINES|HOST|PASS` or `LINES|HOST|FAIL|<why>`; exit 0 on PASS, 1 on FAIL.
"""
import argparse
import csv
import pathlib
import re
import sys

START = re.compile(r"^LINES\|START\|boot (\d+)\|")
DROPPED = re.compile(
    r"^(\S+) \[\w+\] channel \d+: the target dropped (\d+) log record")
LINE = re.compile(r"^LINES\|(\d+)$")


def rows(directory, since):
    """(file index, message) for every row of every rttlog file at or after `since`, in file order."""
    files = sorted(pathlib.Path(directory).glob("*.rttlog"))
    for index, file in enumerate(files):
        with file.open(newline="", errors="replace") as f:
            for row in csv.reader(f):
                if len(row) < 8:
                    continue
                if since and row[0] < since:
                    continue
                yield index, row[7]


def dropped(directory, since):
    """The records the target dropped, as the printers' status logs report them, since `since`."""
    total = 0
    for file in sorted(pathlib.Path(directory).glob("*.status.log")):
        for text in file.read_text(errors="replace").splitlines():
            m = DROPPED.match(text)
            if m and (not since or m.group(1) >= since):
                total += int(m.group(2))
    return total


def check(directory, since, allow_repeat_at_files, min_lines, no_loss):
    boots = []   # [label, first number, count, problems]
    current = None
    last_file = None
    for file_index, message in rows(directory, since):
        start = START.match(message)
        if start:
            current = {"boot": start.group(
                1), "next": 0, "first": None, "count": 0, "problems": [], "repeats": 0}
            boots.append(current)
            continue
        line = LINE.match(message)
        if not line:
            continue
        n = int(line.group(1))
        if current is None:
            current = {"boot": "?", "next": n, "first": None,
                       "count": 0, "problems": [], "repeats": 0}
            boots.append(current)
        if current["first"] is None:
            current["first"] = n
        new_file = last_file is not None and file_index != last_file
        last_file = file_index
        # the number a repeat run at a file's start goes on with
        repeat_from = current.get("repeat_from")
        current["repeat_from"] = None
        if n == current["next"]:
            current["next"] = n + 1
            current["count"] += 1
        elif n < current["next"] and allow_repeat_at_files and (new_file or repeat_from == n):
            # the place keeper's one stated repeat: rows written again at the head of the next printer's file, one
            # run, up to the last line written before
            current["repeats"] += 1
            current["repeat_from"] = n + 1 if n + 1 < current["next"] else None
        elif n < current["next"]:
            current["problems"].append(
                f"line {n} again after {current['next'] - 1}")
        else:
            current["problems"].append(
                f"lines {current['next']}..{n - 1} missing")
            current["missing"] = current.get(
                "missing", 0) + n - current["next"]
            current["next"] = n + 1
            current["count"] += 1

    failures = []
    total = 0
    missing = sum(b.get("missing", 0) for b in boots)
    drops = dropped(directory, since)
    accounted = missing > 0 and missing <= drops and not no_loss
    for b in boots:
        total += b["count"]
        state = "ok" if not b["problems"] else "; ".join(b["problems"][:5])
        print(f"LINES|HOST|boot {b['boot']}|lines {b['first']}..{b['next'] - 1}|{b['count']} once|"
              f"{b['repeats']} written again at a file's start|{state}")
        for problem in b["problems"]:
            if not (accounted and "missing" in problem):
                failures.append(f"boot {b['boot']}: {problem}")
    print(f"LINES|HOST|missing {missing}|the target dropped {drops} (status logs)|"
          + ("every missing line accounted" if accounted else "no loss" if missing == 0 else "NOT accounted"))
    if total < min_lines:
        failures.append(f"{total} lines, fewer than {min_lines}")
    if failures:
        print("LINES|HOST|FAIL|" + "|".join(failures))
        return 1
    print(f"LINES|HOST|PASS|{len(boots)} boots|{total} lines" +
          (f"|{missing} lost and counted" if missing else ""))
    return 0


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("log_dir")
    parser.add_argument("--since", default="",
                        help="ignore rows older than this ISO time (the rttlog's first field)")
    parser.add_argument("--allow-repeat-at-files", action="store_true")
    parser.add_argument("--min-lines", type=int, default=1)
    parser.add_argument("--no-loss", action="store_true",
                        help="a gap fails even when the target counted it")
    args = parser.parse_args()
    sys.exit(check(args.log_dir, args.since,
             args.allow_repeat_at_files, args.min_lines, args.no_loss))


if __name__ == "__main__":
    main()

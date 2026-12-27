#!/usr/bin/env python3
"""The example tables of README.md against the folders of examples/.

    check_examples_index.py              this tree; exit 1 and one line per mismatch
    check_examples_index.py --self-test  the check against made-up trees

The tables are written by hand. What a hand forgets is a row for a new example, or a link to one that was renamed, so
that is what is checked: every folder examples/<name>/ with a main.cpp has exactly one table row `| NN | [name](examples/
NN_name) | ...` with its own number and name and both texts filled in, every row has its folder, and every relative link
in README.md and doc/*.md names a file or folder that exists.
"""

from __future__ import annotations

import re
import sys
import tempfile
from pathlib import Path

ROW = re.compile(
    r"^\|\s*(\d+)\s*\|\s*\[([^\]]+)\]\(examples/([^)/]+)/?\)\s*\|(.*)\|\s*$")
LINK = re.compile(r"\]\(([^)\s]+)\)")
CODE = re.compile(r"^```.*?^```", re.M | re.S)


def check(root: Path) -> list[str]:
    readme = (root / "README.md").read_text(encoding="utf-8")
    folders = {f.parent.name for f in root.glob("examples/*/main.cpp")}
    out, rows = [], []
    for n, line in enumerate(readme.split("\n"), 1):
        m = ROW.match(line)
        if not m:
            continue
        number, name, folder, rest = m.groups()
        rows.append(folder)
        if folder != f"{number}_{name}":
            out.append(
                f"README.md:{n}: the row says {number} and {name}, its link {folder}")
        cells = [c.strip() for c in re.split(r"(?<!\\)\|", rest)]
        if len(cells) != 2 or not all(cells):
            out.append(
                f"README.md:{n}: {folder}: a row needs what it shows and the hardware (`none` for none)")
    out += [f"README.md: no table row for examples/{f}" for f in sorted(
        folders - set(rows))]
    out += [f"README.md: {rows.count(f)} rows for examples/{f}" for f in sorted(
        set(rows)) if rows.count(f) > 1]
    for doc in [root / "README.md", *sorted(root.glob("doc/*.md"))]:
        text = CODE.sub(lambda m: "\n" *
                        m[0].count("\n"), doc.read_text(encoding="utf-8"))
        for m in LINK.finditer(text):
            target = m[1].split("#")[0]
            if not target or "://" in target or target.startswith("mailto:"):
                continue
            if not (doc.parent / target).exists():
                line = text.count("\n", 0, m.start()) + 1
                out.append(
                    f"{doc.relative_to(root)}:{line}: the link {m[1]} leads nowhere")
    return out


def self_test() -> int:
    good = ("# x\n\n| # | Example | Shows | Hardware |\n|---|---|---|---|\n"
            "| 01 | [blink](examples/01_blink) | a pin, `a \\| b` | none |\n"
            "| 02 | [log](examples/02_log) | a log line | none |\n[doc](doc/a.md#top) [web](https://example.com/x)\n")
    cases = [
        ("a complete index", good, []),
        ("a folder without a row", good.replace("| 02 | [log](examples/02_log) | a log line | none |\n", ""),
         ["README.md: no table row for examples/02_log"]),
        ("a row without a folder", good + "| 03 | [gone](examples/03_gone) | x | none |\n",
         ["README.md:8: the link examples/03_gone leads nowhere"]),
        ("a wrong number", good.replace("| 02 |", "| 03 |"),
         ["README.md:6: the row says 03 and log, its link 02_log"]),
        ("a row twice", good + "| 02 | [log](examples/02_log) | a log line | none |\n",
         ["README.md: 2 rows for examples/02_log"]),
        ("an empty text", good.replace("| a log line |", "| |"),
         ["README.md:6: 02_log: a row needs what it shows and the hardware (`none` for none)"]),
        ("a third text column", good.replace("| a log line |", "| a log line | more |"),
         ["README.md:6: 02_log: a row needs what it shows and the hardware (`none` for none)"]),
        ("a dead link", good.replace("doc/a.md", "doc/b.md"),
         ["README.md:7: the link doc/b.md#top leads nowhere"]),
        ("a link in a code block", good + "```\n[x](nowhere)\n```\n", []),
        ("a dead link in doc/", good,
         ["doc/a.md:1: the link ../gone.md leads nowhere"], "[x](../gone.md)\n"),
    ]
    failed = 0
    for what, readme, want, *doc in cases:
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            for name in ("01_blink", "02_log"):
                (root / "examples" / name).mkdir(parents=True)
                (root / "examples" / name /
                 "main.cpp").write_text("", encoding="utf-8")
            # no main.cpp: not an example, needs no row
            (root / "examples/common").mkdir()
            (root / "examples/common/pins.hpp").write_text("", encoding="utf-8")
            (root / "doc").mkdir()
            (root / "doc/a.md").write_text(doc[0]
                                           if doc else "[up](../README.md)\n", encoding="utf-8")
            (root / "README.md").write_text(readme, encoding="utf-8")
            got = check(root)
        if got != want:
            print(f"self-test FAILED: {what}: {got}, want {want}")
            failed += 1
    print(f"self-test: {len(cases)} cases, {failed} failed")
    return 1 if failed else 0


def main() -> int:
    if sys.argv[1:] == ["--self-test"]:
        return self_test()
    if sys.argv[1:]:
        print(__doc__)
        return 2
    found = check(Path(__file__).resolve().parent.parent)
    for line in found:
        print(line)
    print(f"check_examples_index: {len(found)} mismatches")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""Every example's loop runs the main-loop entries of its Startup list (a ctest of tests/CMakeLists.txt).

    check_loops.py <test_examples dir>
    check_loops.py --self-test

An entry on Hook::MainLoop does something only if the loop asks for it, and no compiler sees a loop that does not: the
stack sentinel is then never checked, a run never becomes healthy for the boot guard, an RP image that started degraded
stays so. A loop runs them with one of

    Startup::run<Kvasir::Hook::MainLoop>();                 // every entry
    Exec::sleep(Startup::runTurn<Kvasir::Hook::MainLoop>());   // every entry, and when the loop is next needed
    Startup::runChipEntries<Kvasir::Hook::MainLoop>();      // the chip's own: beside the turns a loop calls by hand

What is refused:
  - an endless loop (`while(true)`, `while(1)`, `for(;;)`, `do ... while(true)`, with or without braces) that has none of
    them, not in a function it calls either: every one of main(), and in the functions main() reaches (an idle()) every
    one without a `break` or `return` of its own - one with a way out is a wait,
  - an image (`Startup::Start<...>`) whose source has none of them anywhere: its loop is missing,
  - a `StackProtector::turn()` by hand in a loop, or in a function that is a loop's turn, without them.
Code of core 1 (a function named core1..., and what only it calls) is left out: the chip's entries are core 0's.

A loop that is bare on purpose stands in BARE with its reason; an entry there that fits nothing any more fails too.
It reads the source text, not the program: that a call is there, not that it is reached, and not that a loop which
turns its entries by hand turns all of them. A call in a wait inside the loop counts as the loop's. Functions are told
apart by name, over all files of an example.

Exit codes: 0 nothing refused, 1 findings, 2 no examples found.
"""
import argparse
import pathlib
import re
import sys
import tempfile
from dataclasses import dataclass, field

DRIVES = re.compile(
    r"\brun<\s*(?:Kvasir::)?Hook::MainLoop|\brunTurn<|\brunChipEntries<|\bTest::Runner<")
STACK_TURN = re.compile(r"\bStackProtector::turn\(\);")
IMAGE = re.compile(r"\bStartup::Start<")
LOOP_HEAD = re.compile(r"(?:\bwhile\s*\(.*\)|\bfor\s*\(.*\)|\bdo)\s*$", re.S)
SWITCH_HEAD = re.compile(r"\bswitch\s*\(.*\)\s*$", re.S)
ALWAYS = re.compile(r"\s*(?:true|1|!\s*false|!\s*0)\s*")
FUNCTION_HEAD = re.compile(
    r"([A-Za-z_][A-Za-z0-9_:]*)\s*\([^()]*(?:\([^()]*\)[^()]*)*\)\s*(?:const\s*)?(?:noexcept\s*)?(?:->\s*[^{]*)?$", re.S)
LAMBDA_HEAD = re.compile(
    r"\](?:\s*\([^)]*\)\s*(?:mutable\s*)?(?:->[^{]*)?)?\s*$")
NO_FUNCTION = {"if", "while", "for", "switch", "catch",
               "return", "sizeof", "decltype", "alignof", "static_assert"}

HOW = "add Startup::run<Kvasir::Hook::MainLoop>(); to it"

# (example, text on the loop's line or the line above it, or the name of the function around it; "" the whole image)
# -> why it is bare
BARE = {
    ("11_watchdog", "A stuck loop"): "a hang on purpose: the watchdog must bite",
    ("72_ram_only_nuke", ""): "no main loop: main() erases the flash and leaves for BOOTSEL",
    ("97_boot_loop_guard", "never fed: a hang"): "a hang on purpose: the watchdog hang the guard counts",
    ("97_boot_loop_guard", "the same hang again"): "a hang on purpose: the second one, a watchdog boot loop",
    ("89_watchdog_check", "armAndStarve"): "a hang on purpose: writes the time since the feed until the watchdog bites",
    ("90_announced_reset", "setOff"): "a hang on purpose: the announced watchdog timeout",
    ("98_health_watchdog", "no supervisor turn"): "a hang on purpose: the watchdog's 500 ms run out",
    ("123_log_loss", "unhandledInterrupt"): "waits for the interrupt it has just pended",
    ("128_log_stress", "sysResetReq"): "waits for the system reset it has just asked for",
    ("128_log_stress", "plainSysResetReq"): "waits for the system reset it has just asked for",
    ("129_core_reset_guard", "Watchdog::arm();"): "a hang on purpose: the announced watchdog timeout",
    ("129_core_reset_guard", "sysResetReq"): "waits for the system reset it has just asked for",
    ("130_core_reset_guard_rp2350", "sysResetReq"): "waits for the system reset it has just asked for",
    ("131_health_deferred", "StopFeeding announces the reset"): "a hang on purpose: the supervisor must starve it",
    ("144_boot_guard_halt", "Health::service(); }"): "a hang on purpose: the check no longer checks in",
    ("159_stack_protector", "tour.next"): "the tour's loop: its turns are the steps' checks, not a loop pass",
    ("199_tbyb_ab_update", "installTable"): "waits for the ROM's reboot, the flash just rewritten under the image",
    ("199_tbyb_ab_update", "next"): "waits for the reboot it has just asked for",
    ("206_flash_op_record", "stepErasePrograms"): "a hang on purpose: the watchdog must still bite",
    ("211_flash_busy_boot", "stepEraseBitten"): "a hang on purpose: the watchdog must still bite",
}


def blank_comments_strings(src: str) -> str:
    """The same text with comments and the insides of literals as spaces: same length, same lines."""
    out = list(src)

    def blank(begin: int, end: int) -> None:
        for k in range(begin, end):
            if out[k] != "\n":
                out[k] = " "

    def upto(text: str, at: int, skip: int = 0) -> int:
        j = src.find(text, at)
        return len(src) if j < 0 else j + skip

    i = 0
    while i < len(src):
        c = src[i]
        if src.startswith("//", i):
            j = upto("\n", i)
            blank(i, j)
            i = j
        elif src.startswith("/*", i):
            j = upto("*/", i + 2, 2)
            blank(i, j)
            i = j
        elif (m := re.compile(r'R"([^(\s]*)\(').match(src, i)) and not (i and (src[i - 1].isalnum() or src[i - 1] == "_")):
            j = upto(f"){m.group(1)}\"", m.end(), len(m.group(1)) + 2)
            blank(i + 1, j)
            i = j
        # 1'000 is no character
        elif c == '"' or (c == "'" and not (i and src[i - 1].isalnum())):
            j = i + 1
            while j < len(src) and src[j] != c:
                j += 2 if src[j] == "\\" else 1
            blank(i + 1, min(j, len(src)))
            i = j + 1
        else:
            i += 1
    return "".join(out)


@dataclass
class Block:
    """A pair of braces, the text in front of it and the block around it."""
    open: int
    head: str
    parent: "Block | None"
    close: int = -1

    def is_loop(self) -> bool:
        return bool(LOOP_HEAD.search(self.head))

    def function(self) -> str | None:
        """Its name, "" for a lambda, None for no function."""
        if self.is_loop():
            return None
        if LAMBDA_HEAD.search(self.head):
            return ""
        m = FUNCTION_HEAD.search(self.head)
        name = m.group(1).split("::")[-1] if m else None
        return None if name in NO_FUNCTION else name

    def around(self):
        b: Block | None = self
        while b is not None:
            yield b
            b = b.parent


def blocks_of(clean: str) -> list[Block]:
    stack: list[Block] = []
    out: list[Block] = []
    begin = 0
    # how many are open, for each block around: the `;` in a for's are no end of a statement
    parens = [0]
    for i, c in enumerate(clean):
        if c == "{":
            stack.append(
                Block(i, clean[begin:i], stack[-1] if stack else None))
            out.append(stack[-1])
            parens.append(0)
        elif c == "}" and stack:
            stack.pop().close = i
            parens.pop()
        elif c in "()":
            parens[-1] += 1 if c == "(" else -1
        if c in "{}" or (c == ";" and parens[-1] <= 0):
            begin = i + 1
    return [b for b in out if b.close >= 0]


def closing(clean: str, at: int) -> int:
    """The bracket that closes the one at `at`, or the end of the text."""
    depth = 0
    for i in range(at, len(clean)):
        if clean[i] in "([{":
            depth += 1
        elif clean[i] in ")]}":
            depth -= 1
            if depth == 0:
                return i
    return len(clean)


def skip_space(clean: str, at: int) -> int:
    while at < len(clean) and clean[at].isspace():
        at += 1
    return at


def keyword(clean: str, at: int, *words: str) -> str | None:
    m = re.compile(r"[A-Za-z_]\w*").match(clean, at)
    return m.group(0) if m and m.group(0) in words else None


def statement_end(clean: str, at: int) -> int:
    """The index after the statement that starts at `at`."""
    at = skip_space(clean, at)
    if clean[at:at + 1] == "{":
        return closing(clean, at) + 1
    if word := keyword(clean, at, "if", "for", "while", "switch"):
        end = statement_end(clean, closing(
            clean, clean.find("(", at)) + 1)
        after = skip_space(clean, end)
        if word == "if" and keyword(clean, after, "else"):
            end = statement_end(clean, after + len("else"))
        return end
    if keyword(clean, at, "do"):
        # its while(...); is the rest
        at = statement_end(clean, at + len("do"))
    while at < len(clean) and clean[at] not in ";}":
        at = closing(clean, at) + 1 if clean[at] in "([{" else at + 1
    return at + 1


@dataclass
class Loop:
    """A loop with its body, the braces or the one statement."""
    at: int
    begin: int
    end: int
    endless: bool


def loops_of(clean: str) -> list[Loop]:
    out: list[Loop] = []
    ends_a_do: set[int] = set()
    for m in re.finditer(r"\b(?:do|while|for)\b", clean):
        at, word = m.start(), m.group(0)
        if at in ends_a_do:
            continue
        begin = m.end()
        condition = begin
        if word == "do":
            end = statement_end(clean, begin)
            condition = skip_space(clean, end)
            if not keyword(clean, condition, "while"):
                continue
            ends_a_do.add(condition)
        opening = clean.find("(", condition)
        if opening < 0:
            continue
        text = clean[opening + 1:closing(clean, opening)]
        if word != "do":
            begin = closing(clean, opening) + 1
            end = statement_end(clean, begin)
        if word == "for":
            parts = text.split(";")
            endless = len(parts) == 3 and (
                not parts[1].strip() or bool(ALWAYS.fullmatch(parts[1])))
        else:
            endless = bool(ALWAYS.fullmatch(text))
        out.append(Loop(at, begin, end, endless))
    return out


@dataclass
class Findings:
    lines: list[str] = field(default_factory=list)
    bare: set = field(default_factory=set)   # the BARE entries that fitted


class Source:
    """One file of an example, read."""

    def __init__(self, path: pathlib.Path):
        self.path = path
        self.src = path.read_text()
        self.clean = blank_comments_strings(self.src)
        self.blocks = blocks_of(self.clean)
        self.loops = loops_of(self.clean)

    def body(self, b: Block) -> str:
        return self.clean[b.open:b.close]

    def innermost(self, at: int) -> Block | None:
        return max((b for b in self.blocks if b.open < at < b.close), key=lambda b: b.open, default=None)

    def function_at(self, at: int) -> str:
        """The outermost named function around `at`: a lambda in main() is main()'s."""
        inner = self.innermost(at)
        return next((n for n in reversed([x.function() for x in inner.around()]) if n), "") if inner else ""

    def has_way_out(self, loop: Loop) -> bool:
        """Whether a `break` or `return` of its own ends it: not one of a loop, a switch or a lambda in it."""
        for m in re.finditer(r"\b(?:break|return)\b", self.clean[loop.begin:loop.end]):
            at = loop.begin + m.start()
            within = [b for b in self.blocks if loop.begin <=
                      b.open < at < b.close]
            if any(b.function() == "" for b in within):
                continue
            if m.group(0) == "return":
                return True
            if not any(SWITCH_HEAD.search(b.head) for b in within) and not any(
                    loop.begin <= x.at and x.begin <= at < x.end for x in self.loops):
                return True
        return False


def calls(text: str, function: str) -> bool:
    """Whether `text` calls it, by any qualification."""
    return bool(re.search(rf"\b{function}\s*(?:<[^;{{}}]*>\s*)?\(", text))


def of_core1(function: str) -> bool:
    return "core1" in function.lower()


def reached(sources: list[Source]) -> set[str]:
    """The example's functions that main() calls, and what those call, core 1's left out."""
    bodies: dict[str, list[str]] = {}
    for s in sources:
        for b in s.blocks:
            if name := b.function():
                bodies.setdefault(name, []).append(s.body(b))
    out: set[str] = set()
    todo = ["main"]
    while todo:
        name = todo.pop()
        if name in out or of_core1(name):
            continue
        out.add(name)
        todo += [f for f in bodies if f not in out and any(
            calls(text, f) for text in bodies.get(name, []))]
    return out


def check_example(example: str, sources: list[Source], found: Findings) -> None:
    from_main = reached(sources)
    # the example's functions that run the entries themselves: a loop that calls one runs them
    running = {b.function() for s in sources for b in s.blocks if b.function()
               and DRIVES.search(s.body(b))} - {"main"}
    for s in sources:
        check_source(s, example, from_main, running, found)


def check_source(s: Source, example: str, from_main: set[str], running: set[str], found: Findings) -> None:
    src, clean = s.src, s.clean

    def refuse(at: int, what: str) -> None:
        found.lines.append(f"{s.path}:{src.count(chr(10), 0, at) + 1}: {what}")

    def bare(at: int) -> bool:
        """Whether BARE names the loop at `at`: by a text on its line or the line above, or by its function."""
        begin = src.rfind("\n", 0, max(src.rfind("\n", 0, at), 0)) + 1
        end = src.find("\n", at)
        window = src[begin:end if end >= 0 else len(src)]
        around = s.function_at(at)
        keys = [k for k in BARE if k[0] == example and k[1]
                and (k[1] in window or k[1] == around)]
        found.bare.update(keys)
        return bool(keys)

    def runs_entries(text: str) -> bool:
        # an unqualified call: StackProtector::turn() is no call of a free turn()
        return bool(DRIVES.search(text)) or any(re.search(rf"(?<![:.\w>]){f}\s*\(", text) for f in running)

    refused: set[int] = set()   # where the refused bodies begin
    for m in STACK_TURN.finditer(clean):
        inner = s.innermost(m.start())
        if inner is None:
            continue
        turn = next((b for b in inner.around() if b.is_loop()), None) or next(
            (b for b in inner.around() if b.function()), None)
        if turn is None or turn.open in refused or of_core1(s.function_at(m.start())):
            continue
        if runs_entries(s.body(turn)) or bare(turn.open):
            continue
        refused.add(turn.open)
        refuse(m.start(), "StackProtector::turn() by hand without the chip's entries: add "
               "Startup::runChipEntries<Kvasir::Hook::MainLoop>(); after it")

    for loop in s.loops:
        function = s.function_at(loop.at)
        if not loop.endless or function not in from_main or skip_space(clean, loop.begin) in refused:
            continue
        if runs_entries(clean[loop.begin:loop.end]) or (function != "main" and s.has_way_out(loop)) or bare(loop.at):
            continue
        refused.add(loop.begin)
        where = "main()" if function == "main" else f"{function}(), which main() reaches,"
        refuse(
            loop.at, f"a loop of {where} that runs none of the Startup list's main-loop entries: {HOW}")

    image = IMAGE.search(clean)
    if image and not refused and not DRIVES.search(clean):
        if (example, "") in BARE:
            found.bare.add((example, ""))
        else:
            refuse(image.start(), "nothing in this image runs the main-loop entries of its Startup list: add "
                   "Startup::run<Kvasir::Hook::MainLoop>(); to its loop")


def check(root: pathlib.Path, bare_must_fit: bool = True) -> tuple[int, list[str]]:
    """How many files were read, and what is refused."""
    found = Findings()
    files = 0
    for example in sorted(p for p in (root / "examples").glob("*") if p.is_dir()):
        # not the PC's end of an example
        sources = [Source(f) for f in sorted(example.rglob("*")) if f.suffix in (".cpp", ".hpp")
                   and "host" not in f.relative_to(example).parts[:-1]]
        files += len(sources)
        check_example(example.name, sources, found)
    if bare_must_fit:
        found.lines += [f"{pathlib.Path(__file__).name}: BARE names {key}, which fits no loop any more"
                        for key in BARE if key not in found.bare]
    return files, found.lines


# (name, source, a part of the one finding it must give; "" for none), each as an example of its own
SELF_TEST = [
    ("runs",
     "int main() { while(true) { Startup::run<Kvasir::Hook::MainLoop>(); } }\n", ""),
    ("runs_unqualified",
     "int main() { for(;;) { Startup::run<Hook::MainLoop>(); } }\n", ""),
    ("sleeps",
     "int main() { while(true) { Exec::sleep(Startup::runTurn<Kvasir::Hook::MainLoop>()); } }\n", ""),
    ("by_hand", "int main() { while(true) { StackProtector::turn(); "
     "Startup::runChipEntries<Kvasir::Hook::MainLoop>(); } }\n", ""),
    ("through_a_function", "void turn() { Startup::run<Kvasir::Hook::MainLoop>(); }\nint main() { while(true) { turn(); } }\n",
     ""),
    ("an_inner_wait",
     "int main() { while(true) { Startup::run<Kvasir::Hook::MainLoop>(); while(!due()) {} } }\n", ""),
    ("core1_by_hand", "void core1Main() { while(true) { StackProtector::turn(); } }\n"
     "int main() { while(true) { Startup::run<Kvasir::Hook::MainLoop>(); } }\n", ""),
    ("only_said", "int main() {\n    while(true) { log(1'000, \"run<Hook::MainLoop>\"); }   // run<Hook::MainLoop>\n}\n",
     "main.cpp:2: a loop of main()"),
    ("nobody", "int main() { other(); }\n", "nothing in this image runs"),
    ("a_bare_idle_beside_a_wait",
     "void runFor() { while(!due()) { Startup::run<Kvasir::Hook::MainLoop>(); } }\n"
     "[[noreturn]] void idle() {\n    while(true) {}\n}\nint main() { runFor(); idle(); }\n",
     "main.cpp:3: a loop of idle()"),
    ("a_bare_idle_further_down",
     "void turn() { Startup::run<Kvasir::Hook::MainLoop>(); }\nvoid idle() { while(true) { other(); } }\n"
     "template<int N> void last() { turn(); idle(); }\nint main() { last<(3)>(); }\n", "main.cpp:2: a loop of idle()"),
    ("a_bare_idle_with_an_inner_break",
     "void turn() { Startup::run<Kvasir::Hook::MainLoop>(); }\n"
     "void idle() {\n    while(true) {\n        for(auto x : xs) { if(x) { break; } }\n"
     "        switch(y) { default: break; }\n        each([](int z) { return z; });\n    }\n}\n"
     "int main() { turn(); idle(); }\n", "main.cpp:3: a loop of idle()"),
    ("an_idle_that_runs", "void idle() { while(true) { Startup::run<Kvasir::Hook::MainLoop>(); } }\nint main() { idle(); }\n",
     ""),
    ("a_wait_with_a_way_out", "void turn() { Startup::run<Kvasir::Hook::MainLoop>(); }\n"
     "int next() { while(true) { if(auto const x = poll()) { return *x; } } }\n"
     "void wait() { for(;;) { if(due()) { break; } } }\nint main() { next(); wait(); while(true) { turn(); } }\n", ""),
    ("of_core1_only", "void spin() { while(true) {} }\nvoid core1Main() { spin(); }\n"
     "int main() { launch<&core1Main>(); while(true) { Startup::run<Kvasir::Hook::MainLoop>(); } }\n", ""),
    ("while_1", "void turn() { Startup::run<Kvasir::Hook::MainLoop>(); }\nint main() {\n    turn();\n    while(1) {}\n}\n",
     "main.cpp:4: a loop of main()"),
    ("for_ever", "void turn() { Startup::run<Kvasir::Hook::MainLoop>(); }\n"
     "int main() {\n    turn();\n    for(int i = 0;; ++i) { other(i); }\n}\n", "main.cpp:4: a loop of main()"),
    ("do_while", "void turn() { Startup::run<Kvasir::Hook::MainLoop>(); }\n"
     "int main() {\n    turn();\n    do { other(); } while(true);\n}\n", "main.cpp:4: a loop of main()"),
    ("no_braces", "void turn() { Startup::run<Kvasir::Hook::MainLoop>(); }\n"
     "int main() {\n    turn();\n    while(true) other({1, 2});\n}\n", "main.cpp:4: a loop of main()"),
    ("no_braces_runs", "void turn() { Startup::run<Kvasir::Hook::MainLoop>(); }\n"
     "int main() {\n    if(x) while(true) turn();\n    else for(;;) turn();\n    do turn(); while(true);\n}\n", ""),
    ("one_of_two", "int main() {\n    while(!done()) { Startup::run<Kvasir::Hook::MainLoop>(); }\n    while(true) {}\n}\n",
     "main.cpp:3: a loop of main()"),
    ("in_a_lambda", "int main() {\n    auto f = [&] { while(true) { Startup::run<Kvasir::Hook::MainLoop>(); } };\n"
     "    while(true) { other(); }\n}\n", "main.cpp:3: a loop of main()"),
    ("without_the_chip", "void f() { Startup::run<Kvasir::Hook::MainLoop>(); }\n"
     "int main() {\n    while(true) {\n        StackProtector::turn();\n    }\n}\n",
     "main.cpp:4: StackProtector::turn() by hand"),
    ("a_turn_without_the_chip", "void f() { Startup::run<Kvasir::Hook::MainLoop>(); }\n"
     "void turn() {\n    StackProtector::turn();\n}\nint main() { while(true) { f(); } }\n",
     "main.cpp:3: StackProtector::turn() by hand"),
]


def self_test() -> int:
    failures = 0
    for name, source, want in SELF_TEST:
        with tempfile.TemporaryDirectory() as directory:
            example = pathlib.Path(directory) / "examples" / name
            example.mkdir(parents=True)
            (example / "main.cpp").write_text(source +
                                              "template struct Kvasir::Startup::Start<Startup>;\n")
            lines = check(pathlib.Path(directory), bare_must_fit=False)[1]
        if not (len(lines) == 1 and want in lines[0] if want else not lines):
            failures += 1
            print(
                f"check_loops self-test {name}: wanted {want or 'nothing'!r}, got {lines}")
    with tempfile.TemporaryDirectory() as directory:   # a BARE entry without its loop
        (pathlib.Path(directory) / "examples").mkdir()
        lines = check(pathlib.Path(directory))[1]
        if len(lines) != len(BARE):
            failures += 1
            print(
                f"check_loops self-test stale: {len(lines)} of {len(BARE)} BARE entries reported")
    print(
        f"check_loops: {'FAILED' if failures else 'ok'} (self-test, {len(SELF_TEST) + 1} cases)")
    return 1 if failures else 0


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("root", nargs="?", type=pathlib.Path,
                        help="the test_examples checkout")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        return self_test()
    if args.root is None:
        parser.error("the test_examples checkout, or --self-test")
    files, lines = check(args.root)
    if not files:
        print(f"check_loops: no examples below {args.root}", file=sys.stderr)
        return 2
    print("\n".join(
        lines) if lines else f"check_loops: {files} files, every loop runs its main-loop entries")
    return 1 if lines else 0


if __name__ == "__main__":
    sys.exit(main())

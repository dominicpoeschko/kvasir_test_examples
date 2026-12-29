#!/usr/bin/env python3
"""Store the networks of a private file in a radio board's flash, where the examples read theirs
(common/WifiNetwork.hpp). What a radio tree's target flash_wifi_settings runs:

    cmake --build <tree> --target flash_wifi_settings            # just board=pico2w wifi-settings [FILE]

    flash_wifi_settings.py --credentials FILE --writer kvasir_devices/tools/cyw43_networks.py
                           --args-file <tree>/<image>.printer_args --jlink JLinkExe --reset-script <tree>/reset.jlink
    flash_wifi_settings.py --credentials FILE --writer ... --args-file <tree>/debug_probe.args --probe-tool <tool>
    flash_wifi_settings.py --self-test --writer kvasir_devices/tools/cyw43_networks.py

FILE is yours and mode 600; the writer's help says what stands in it. The writer checks it and makes the two sectors
as an Intel hex, in a directory only you can read; the hex goes to the board through the probe the tree's images go
through, the board is reset, and the hex is deleted - behind a failure, Ctrl-C, SIGTERM or a closed terminal too (a
SIGKILL leaves it in the temporary directory). Nothing here prints a value.

The cell is written as a whole: a network the file does not name is gone from the board. The board's other sectors
stay as they are: the image, and what the other examples stored.

Exit codes: 0 stored; the writer's when the file cannot be used (2); 128 + the signal that ended it; else the flasher's.
"""
import argparse
import json
import os
import signal
import stat
import subprocess
import sys
import tempfile
from pathlib import Path

HEX = "wifi_settings.hex"
SCRIPT = "wifi_settings.jlink"
# uc_log_probe_tool's exit code for a probe it did not get: none there, or held by another program
PROBE_TOOL_NO_PROBE = 3
# What ends this program from outside: Ctrl-C, a kill, the terminal closed. By default the last two end it on the spot,
# and the hex would stay behind.
ENDING_SIGNALS = (signal.SIGINT, signal.SIGTERM, signal.SIGHUP)


def end_by_exception():
    """Each of ENDING_SIGNALS unwinds store() as a SystemExit, so the directory with the hex goes; the next one does not
    cut that short. A signal the caller ignores (nohup) stays ignored."""
    def end(number, _frame):
        for s in ENDING_SIGNALS:
            signal.signal(s, signal.SIG_IGN)
        raise SystemExit(128 + number)

    for s in ENDING_SIGNALS:
        if signal.getsignal(s) is not signal.SIG_IGN:
            signal.signal(s, end)


def jlink_script(reset_script: str) -> str:
    """The tree's reset script (connect, the chip's connect commands, `r`, `h`, then `r`, `g`, `q`) with the
    download behind its first halt: how the SDK's flash_<target> scripts are built (cmake/jlink.cmake)."""
    lines = reset_script.splitlines()
    for i in range(len(lines) - 1):
        if lines[i].strip() == "r" and lines[i + 1].strip() == "h":
            return "\n".join([*lines[:i + 2], f"loadfile {HEX}", "r", "h", *lines[i + 2:]]) + "\n"
    raise ValueError(
        "the tree's reset script has no reset and halt to load behind")


def run_jlink(command: list, cwd: str, show: bool = True) -> int:
    """JLinkExe's exit code, or 1 where it stopped before the script's `q`: at a question it ends with 0."""
    done = subprocess.run(command, cwd=cwd, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True, errors="replace")
    if show:
        print(done.stdout, end="", flush=True)
    whole = any(line.strip() == "J-Link>q" for line in done.stdout.splitlines())
    return done.returncode if done.returncode or whole else 1


def option(args_file: str, name: str, without: str | None = None) -> str:
    """The value of `name` in a printer argument file (one argument a line); without it `without`, or an error."""
    lines = args_file.splitlines()
    try:
        return lines[lines.index(name) + 1]
    except (ValueError, IndexError):
        if without is not None:
            return without
        raise ValueError(f"no {name} in the tree's argument file") from None


def store(args) -> int:
    # mode 700: mkdtemp's
    with tempfile.TemporaryDirectory(prefix="flash_wifi_settings.") as d:
        made = subprocess.run([sys.executable, "-B", args.writer, "hex", "--wifi-credentials", args.credentials,
                               "--out", str(Path(d) / HEX)], stdout=subprocess.PIPE, text=True)
        if made.returncode:
            print("nothing written. The file: mode 600, WIFI_SSID=... and WIFI_PASSPHRASE=... on a line each "
                  "(README.md, \"The radio's network\")", file=sys.stderr)
            return made.returncode
        # the writer's line starts with the path of a file that is gone in a moment
        print("wifi settings: " + made.stdout.strip().removeprefix(str(Path(d) / HEX) + ": ")
              .partition(" (")[0], flush=True)
        if args.probe_tool:
            command = [args.probe_tool, "flash", "--args_file",
                       os.path.abspath(args.args_file), "--hex_file", HEX]
        else:
            arguments = Path(args.args_file).read_text(encoding="utf-8")
            (Path(d) / SCRIPT).write_text(jlink_script(
                Path(args.reset_script).read_text(encoding="utf-8")), encoding="utf-8")
            address, name = (option(arguments, o, "")
                             for o in ("--host", "--probe"))
            probe = ["-IP", address] if address else [
                "-USB", name] if name else []
            jlink = [args.jlink, *probe, "-If", "SWD", "-Device", option(arguments, "--device"), "-Speed",
                     option(arguments, "--speed"), "-ExitOnError", "1", "-NoGui", "1", "-CommandFile"]
            command = [*jlink, SCRIPT]
        if args.probe_tool:
            code = subprocess.run(command, cwd=d).returncode
        else:
            code = run_jlink(command, d)
    if code and not args.probe_tool:
        # the commander stopped at the failure, behind the script's halt: let the board's image run on
        reset = os.path.abspath(args.reset_script)
        again = run_jlink([*jlink, reset], os.path.dirname(reset), show=False)
        print("wifi settings: " + ("the board was reset and runs on" if again == 0
                                   else "the board could not be reset either"), flush=True)
    print("wifi settings: stored, the board starts again" if code == 0
          else f"wifi settings: NOT stored, {Path(command[0]).name} ended with {code}", flush=True)
    if args.probe_tool and code == PROBE_TOOL_NO_PROBE:
        print("if a log printer runs on the probe, it holds it: end the printer, store, start it again",
              file=sys.stderr)
    return code


# What stands in for both flashers in the self-test: it copies what it was given to where the test reads it.
# With `ends` it sends its caller that signal instead of ending: what a kill or a closed terminal does in mid-flash.
FAKE_FLASHER = """#!{python}
import json, os, shutil, sys, time
out = {out!r}
with open(os.path.join(out, "calls"), "a") as f:
    f.write(json.dumps(sys.argv[1:]) + "\\n")
if os.path.exists({hex!r}):   # not the reset behind a failure
    for name in os.listdir("."):
        shutil.copy(name, out)
    with open(os.path.join(out, "cwd"), "w") as f:
        f.write(os.getcwd() + " " + oct(os.stat(".").st_mode & 0o777))
if {ends}:
    os.kill(os.getppid(), {ends})
    time.sleep(20)   # its caller ends it long before
if not {stops}:
    print("J-Link>q")
sys.exit({code})
"""


def calls_of(out: Path):
    """The argument lists the fake flasher in `out` was called with."""
    file = out / "calls"
    return [json.loads(line) for line in file.read_text(encoding="utf-8").splitlines()] if file.exists() else []


def self_test(writer: str) -> int:
    failures = []

    def expect(ok, what):
        if not ok:
            failures.append(what)

    with tempfile.TemporaryDirectory() as d:
        root = Path(d)
        values = ("example net", "example-passphrase")
        private = root / "made_up.conf"
        private.write_text(
            f"X_WIFI_SSID={values[0]}\nX_WIFI_PASSPHRASE={values[1]}\n", encoding="utf-8")
        private.chmod(0o600)
        reset = root / "reset.jlink"
        reset.write_text(
            'connect\nw4 0x4001A004 0x01000000\nr\nh\nr\ng\nq', encoding="utf-8")
        arguments = root / "image.printer_args"
        arguments.write_text(
            "--device\nCHIP_0\n--speed\n2000\n--probe\nA Probe\n", encoding="utf-8")
        subprocess.run([sys.executable, "-B", writer, "hex", "--wifi-credentials", str(private), "--out",
                        str(root / "want.hex")], check=True, stdout=subprocess.DEVNULL)
        want = (root / "want.hex").read_bytes()

        def run(route, code=0, credentials=private, ends=0, stops=False):
            """(exit code, what the flasher was given, everything printed) of one run."""
            out = Path(tempfile.mkdtemp(dir=root))
            flasher = out / "flasher"
            flasher.write_text(FAKE_FLASHER.format(python=sys.executable, out=str(out), hex=HEX, code=code,
                                                   ends=int(ends), stops=stops), encoding="utf-8")
            flasher.chmod(flasher.stat().st_mode | stat.S_IXUSR)
            # a process of its own: what the writer says on stderr counts too. With the default signals, whatever a
            # shell in the background or nohup made of them
            done = subprocess.run([sys.executable, "-B", os.path.abspath(__file__), "--credentials", str(credentials),
                                   "--writer", writer, "--args-file", str(
                                       arguments), route, str(flasher),
                                   "--reset-script", str(reset)], capture_output=True, text=True,
                                  preexec_fn=lambda: [signal.signal(s, signal.SIG_DFL) for s in ENDING_SIGNALS])
            printed = done.stdout + done.stderr
            expect(not any(v in printed or v.encode().hex() in printed.lower() for v in values),
                   f"{route}: no value printed")
            if calls_of(out):
                where, mode = (out / "cwd").read_text(encoding="utf-8").split()
                expect(mode == "0o700" and not Path(where).exists(),
                       f"{route}, flasher's code {code}, signal {int(ends)}: the hex was in a private directory, "
                       f"which is gone")
            return done.returncode, out, printed

        code, out, printed = run("--jlink")
        expect(code == 0 and "station set, with a passphrase" in printed and ": stored," in printed,
               "J-Link: stored, and said")
        expect((out / HEX).read_bytes() == want, "J-Link: the writer's hex")
        expect((out / SCRIPT).read_text(encoding="utf-8").splitlines()
               == ["connect", "w4 0x4001A004 0x01000000", "r", "h", f"loadfile {HEX}", "r", "h",
                   "r", "g", "q"], "J-Link: the tree's connect commands, the download, a reset")
        jlink = ["-USB", "A Probe", "-If", "SWD", "-Device", "CHIP_0", "-Speed", "2000", "-ExitOnError", "1", "-NoGui", "1",
                 "-CommandFile"]
        expect(calls_of(out) == [[*jlink, SCRIPT]],
               "J-Link: once, with the tree's probe, device and speed")
        code, out, printed = run("--jlink", stops=True)
        expect(code == 1 and "NOT stored" in printed and "could not be reset either" in printed,
               "J-Link: a script that stopped half way is no success, whatever the exit code says")

        code, out, printed = run("--probe-tool")
        expect(code == 0 and calls_of(out) == [["flash", "--args_file", str(arguments), "--hex_file", HEX]]
               and (out / HEX).read_bytes() == want, "Kvasir probe: the tool with the tree's arguments and the hex")

        code, out, printed = run("--probe-tool", code=3)
        expect(code == 3 and "NOT stored" in printed and "end the printer" in printed and len(calls_of(out)) == 1,
               "a probe that is held: how to go on is said")

        code, out, printed = run("--jlink", code=1)
        expect(code == 1 and "NOT stored" in printed,
               "a flasher that fails is said, with its exit code")
        expect(calls_of(out) == [[*jlink, SCRIPT], [*jlink, str(reset)]],
               "and the board it halted is reset, by the tree's own script")

        for s in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
            code, out, printed = run("--jlink", ends=s)
            expect(code == 128 + s and "NOT stored" in printed and len(calls_of(out)) == 1,
                   f"{s.name} in mid-flash: it ends, and says so")

        code, out, printed = run("--jlink", credentials=root / "missing.conf")
        expect(code == 2 and "nothing written" in printed and not calls_of(out),
               "no file: nothing flashed, and the file described")
        private.chmod(0o640)
        code, out, printed = run("--jlink")
        expect(code == 2 and "chmod 600" in printed and not calls_of(out),
               "a file others can read: nothing flashed")

        try:
            jlink_script("connect\n")
            expect(False, "a reset script without a halt is refused")
        except ValueError:
            pass

    for f in failures:
        print(f"flash_wifi_settings: FAILED {f}")
    print(
        f"flash_wifi_settings: {'FAILED' if failures else 'ok'} (self-test)")
    return 1 if failures else 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--writer", required=True, metavar="cyw43_networks.py",
                        help="kvasir_devices' tool that makes the cell")
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--credentials", metavar="FILE",
                        help="mode 600, KEY=value lines")
    parser.add_argument("--args-file", metavar="FILE",
                        help="the tree's printer arguments: chip, speed, probe")
    route = parser.add_mutually_exclusive_group()
    route.add_argument("--jlink", metavar="JLinkExe",
                       help="the board is on a J-Link (with --reset-script)")
    route.add_argument("--probe-tool", metavar="uc_log_probe_tool",
                       help="the board is on a Kvasir probe")
    parser.add_argument("--reset-script", metavar="FILE",
                        help="the tree's reset.jlink")
    args = parser.parse_args(argv)
    if args.self_test:
        return self_test(os.path.abspath(args.writer))
    if not args.credentials or not args.args_file or not (args.probe_tool or (args.jlink and args.reset_script)):
        parser.error("--credentials, --args-file and either --jlink with --reset-script or --probe-tool "
                     "(the tree's target flash_wifi_settings gives them)")
    end_by_exception()
    try:
        return store(args)
    except (OSError, ValueError) as e:
        print(f"wifi settings: NOT stored: {e}", file=sys.stderr)
        return 1
    except SystemExit:   # said here, behind the clean-up: a closed terminal takes no line any more
        print("wifi settings: NOT stored, ended by a signal; reset the board if it stands still, and store again",
              file=sys.stderr)
        raise


if __name__ == "__main__":
    sys.exit(main())

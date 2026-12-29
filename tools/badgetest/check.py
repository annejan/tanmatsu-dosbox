#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
"""check.py <folder>

Reads what a test build (make build TEST=1) wrote to /sd/dosbox-test while it
played the scripts of this folder: record.txt, shot-*.raw and sound-*.raw,
copied to <folder>. Prints each measured number next to its limit, makes a PNG
of each picture, and ends with status 1 when something is outside its limit.
Needs only Python.
"""
import glob
import os
import re
import struct
import subprocess
import sys

PARTS = 4
# A step or a page turn in the list. The script holds a key for 60 ms and
# then looks: a page that shows in that time measures as 59 or 60 ms. A
# letter has no hold, and measures in steps of 10 ms.
PAGE_MS = 300
STILL_S = 60  # a menu that showed for longer is a stand-still test
HERE = os.path.dirname(os.path.abspath(__file__))
SHOT2PNG = os.path.join(HERE, "..", "..", "port-kit", "tools", "shot2png.py")

failed = []


def check(ok, text):
    print(("  ok     " if ok else "  FAILED ") + text)
    if not ok:
        failed.append(text)


def numbers(line):
    """The numbers of a stats line, by the word before or after each."""
    found = {}
    for key, pattern in (
        ("run", r"([\d.]+) run/s"),
        ("drawn", r"([\d.]+) drawn/s"),
        ("cycles", r"cycles (-?\d+)"),
        ("underruns", r"underruns (\d+)"),
        ("sound", r"sound (\d+) frames/s"),
        ("codec", r"codec (\d+) Hz"),
        ("secs", r": (?:frame \d+, )?([\d.]+) s,"),
        ("mips", r"([\d.]+) M instructions/s"),
        ("raised", r"timer (\d+)/s raised"),
        ("taken", r"(\d+)/s taken"),
        ("dropped", r"([\d.]+)/s dropped"),
        ("adlib", r"AdLib (\d+) writes/s"),
        ("psram", r"PSRAM free (\d+)"),
        ("internal", r"internal (\d+)"),
    ):
        m = re.search(pattern, line)
        if m:
            found[key] = float(m.group(1))
    return found


def still_tests(lines):
    """For each long menu: the last stats before it and the stats after it."""
    tests, before, after, length = [], None, None, 0.0
    for line in lines:
        closed = re.search(r"the menu closed after ([\d.]+) s", line)
        if "the menu opens" in line:
            if after is not None and length >= STILL_S:
                tests.append((length, held, after))
            held, after = before, None
        elif closed:
            length, after = float(closed.group(1)), []
        elif " stats " in line:
            n = numbers(line)
            n["engine"] = "tiny386" if "stats tiny386" in line else "dosbox"
            if after is not None:
                after.append(n)
            before = n
        elif "part " in line and " begins" in line:
            if after is not None and length >= STILL_S:
                tests.append((length, held, after))
            before = after = None
    if after is not None and length >= STILL_S:
        tests.append((length, held, after))
    return tests


def check_still(length, before, after):
    engine = before["engine"]
    print(f"\n{engine}: {length:.0f} s in the menu")
    # The first line after the menu counts from the line before it: it
    # holds the time in the menu, and only starts the count again.
    rest = after[1:]
    check(len(rest) >= 3, f"{len(rest)} measurements after the menu (at least 3)")
    for n in rest:
        when = f"over {n['secs']:.1f} s"
        if engine == "dosbox":
            check(n["run"] >= 0.9 * before["run"], f"{when}: {n['run']:.1f} frames/s of DOS, before {before['run']:.1f}")
            check(
                n["cycles"] >= 0.8 * before["cycles"],
                f"{when}: {n['cycles']:.0f} cycles/ms, before {before['cycles']:.0f}",
            )
        else:
            check(
                abs(n["taken"] - before["taken"]) <= 0.05 * before["taken"] + 1,
                f"{when}: {n['taken']:.0f} timer interrupts/s taken, before {before['taken']:.0f}"
                f" ({n['raised']:.0f} raised, {n['dropped']:.1f} dropped)",
            )
            check(
                n["adlib"] >= 0.5 * before["adlib"] and n["adlib"] <= 2 * before["adlib"] + 10,
                f"{when}: {n['adlib']:.0f} AdLib writes/s, before {before['adlib']:.0f}",
            )
            print(f"         {when}: {n['mips']:.2f} M instructions/s, before {before['mips']:.2f}")
        check(
            n["underruns"] / max(n["secs"], 0.1) <= before["underruns"] / max(before["secs"], 0.1) + 1,
            f"{when}: the sound ran empty {n['underruns']:.0f} times, before {before['underruns']:.0f}"
            f" in {before['secs']:.1f} s; {n['sound']:.0f} frames/s of {n['codec']:.0f}",
        )
    low = min(n["psram"] for n in after)
    print(f"         memory free after the menu: PSRAM {low:.0f} (before {before['psram']:.0f}),"
          f" internal {min(n['internal'] for n in after):.0f} (before {before['internal']:.0f})")
    check(low >= before["psram"] - 65536, "the menu left the PSRAM as it was (64 KB or less gone)")


def check_sound(path, line):
    m = re.search(r"(\d+) frames before the menu, (\d+) after, (\d+) while it showed, codec (\d+) Hz", line)
    if not m:
        return
    before, after, in_menu, rate = map(int, m.groups())
    data = open(path, "rb").read()
    count = len(data) // 4
    frames = struct.unpack(f"<{count * 2}h", data[: count * 4])
    mono = [(frames[i * 2] + frames[i * 2 + 1]) // 2 for i in range(count)]
    print(f"\n{os.path.basename(path)}: what the game made, {before / rate:.2f} s before the menu and"
          f" {after / rate:.2f} s after, at {rate} Hz")
    check(count == before + after and before > 0 and after > 0, f"the file has {count} frames")
    check(in_menu == 0, f"{in_menu} frames of sound made while the menu showed")
    if count != before + after or before < 2 or after < 2:
        return

    def rms(part):
        return (sum(v * v for v in part) / max(len(part), 1)) ** 0.5

    window = rate // 10
    row = [rms(mono[i : i + window]) for i in range(0, count - window + 1, window)]
    print("         level per 0.1 s: " + " ".join(f"{v:.0f}" for v in row) + f"  (the menu is after {before / window:.1f})")
    loud_before, loud_after = rms(mono[:before]), rms(mono[before:])
    check(loud_before > 30, f"the game made sound before the menu (level {loud_before:.0f})")
    check(
        loud_after >= 0.3 * loud_before and loud_after <= 3 * loud_before,
        f"the level after the menu is {loud_after:.0f}, before {loud_before:.0f}",
    )
    steps = sorted(abs(mono[i + 1] - mono[i]) for i in range(before - 1))
    usual = steps[len(steps) * 999 // 1000]
    join = abs(mono[before] - mono[before - 1])
    check(join <= max(4 * usual, 2000), f"the step where the sound joins is {join}; 99.9% of the steps before are below {usual}")
    silent = longest = 0
    for v in mono[before:]:
        silent = silent + 1 if abs(v) < 3 else 0
        longest = max(longest, silent)
    check(longest < rate // 4, f"the longest silence after the menu is {longest * 1000 / rate:.0f} ms")


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    folder = sys.argv[1]
    lines = open(os.path.join(folder, "record.txt"), errors="replace").read().splitlines()

    print("the run")
    bad = [line for line in lines if "FAILED" in line or "WATCHDOG" in line]
    check(not bad, f"{len(bad)} lines say FAILED or WATCHDOG")
    for line in bad:
        print("         " + line)
    for part in range(1, PARTS + 1):
        begins = sum(f"part {part} begins" in line for line in lines)
        played = sum(f"the script of part {part} is played" in line for line in lines)
        ends = sum(f"part {part} ends" in line for line in lines)
        check(begins == played == ends == 1, f"part {part}: began {begins}, played to its end {played}, left {ends}")
    check(any("part %d ends: the app leaves to the launcher" % PARTS in line for line in lines), "the last part leaves to the launcher")

    for line in lines:
        m = re.search(r"(t:\S+): the page shows after (\d+) ms", line)
        if m:
            check(int(m.group(2)) <= PAGE_MS, f"{m.group(1)} in the list: {m.group(2)} ms (limit {PAGE_MS})")
        m = re.search(r"the list shows: (\d+) rows(.*)", line)
        if m:
            print(f"         the list shows {m.group(1)} rows{m.group(2)}")
        if re.search(r"\bvolume \d+$", line) or "chosen: row" in line or "fill:" in line or "unfill:" in line:
            print("         " + line.split(None, 1)[1])

    for length, before, after in still_tests(lines):
        if before is None or not after:
            check(False, f"a menu of {length:.0f} s has no measurement before or after it")
        else:
            check_still(length, before, after)

    for line in lines:
        m = re.search(r"sound: \S*/(sound-\w+\.raw),", line)
        if m and os.path.exists(os.path.join(folder, m.group(1))):
            check_sound(os.path.join(folder, m.group(1)), line)
        elif m:
            check(False, f"{m.group(1)} is not in {folder}")

    print("\nthe pictures")
    wanted = [m.group(1) for m in (re.search(r"picture of .*/(shot-\w+\.raw) \(ESP_OK\)", line) for line in lines) if m]
    not_ok = [line for line in lines if "picture of" in line and "(ESP_OK)" not in line]
    check(not not_ok, f"{len(wanted)} pictures written, {len(not_ok)} not")
    for name in wanted:
        source = os.path.join(folder, name)
        if not os.path.exists(source):
            check(False, f"{name} is not in {folder}")
            continue
        made = subprocess.run([sys.executable, SHOT2PNG, source], capture_output=True, text=True)
        if made.returncode != 0:
            check(False, f"{name} is not a whole picture: {made.stderr.strip() or made.stdout.strip()}")
    stray = sorted(set(os.path.basename(p) for p in glob.glob(os.path.join(folder, "shot-*.raw"))) - set(wanted))
    if stray:
        print("         not named in the record: " + " ".join(stray))

    print(f"\n{len(failed)} outside the limits" if failed else "\nall within the limits")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()

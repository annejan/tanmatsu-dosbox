#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
"""Writes the linker options that keep in the app what the plugins use.

    plugin_externs.py --nm riscv32-esp-elf-nm --out externs.rsp libt386.a

After tanmatsu-scummvm's components/scummvm/plugin/plugin_externs.py.

The app is linked with --gc-sections: code that the app does not call
itself is dropped, even when a plugin calls it. Every symbol that a plugin
needs and does not define gets an --undefined= option, which keeps it in
the app. The options file goes in before the libraries (-Wl,@file): ld
only takes a library member for a symbol it already looks for.
"""
import argparse
import subprocess


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--nm", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("libs", nargs="+")
    a = p.parse_args()

    undefined, defined = set(), set()
    for lib in a.libs:
        out = subprocess.run([a.nm, "-g", "-P", lib], check=True, capture_output=True, text=True).stdout
        for line in out.splitlines():
            f = line.split()
            if len(f) < 2 or f[0].endswith(":") or line.endswith(":"):
                continue
            # Weak references (w, v) count as undefined: the app must keep
            # them too, or they resolve to 0 in the plugin without an error.
            (undefined if f[1] in ("U", "w", "v") else defined).add(f[0])
    # The symbols that plugin.ld defines.
    # __real_<f>: a --wrap inside the plugin, resolved there.
    names = sorted(n for n in undefined - defined if not n.startswith(("__plugin_", "__real_")))
    text = "".join(f"--undefined={n}\n" for n in names)
    try:
        if open(a.out).read() == text:
            return
    except OSError:
        pass
    open(a.out, "w").write(text)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
"""Links the tiny386 plugin against the app (see plugin.ld).

    link_plugin.py --name t386 --app application.elf --lib libt386.a
        --lds plugin.ld --out t386.plg
        --cc riscv32-esp-elf-gcc --nm ... --objcopy ... -- <flags>

After tanmatsu-scummvm's components/scummvm/plugin/link_plugin.py.

The plugin is linked to run at the app's plugin area, with the app's
symbols (--just-symbols), and every --wrap that the app was linked with.
The result is a raw image whose head carries the plugin's name and the
SHA-256 of the app's ELF file: the app refuses a plugin of another build.
"""
import argparse
import hashlib
import subprocess
import sys

PLACEHOLDER = b"t386-plugin-sha-placeholder-0123456789abcdef0123456789abcdef0123"
AREA = "t386_plugin_area"


def app_symbols(nm, app):
    out = subprocess.run([nm, "-S", "--defined-only", app], check=True, capture_output=True, text=True).stdout
    symbols = {}
    for line in out.splitlines():
        f = line.split()
        if len(f) == 4:
            symbols[f[3]] = (int(f[0], 16), int(f[1], 16))
        elif len(f) == 3:
            symbols[f[2]] = (int(f[0], 16), 0)
    return symbols


def main():
    p = argparse.ArgumentParser()
    for opt in ("name", "app", "lib", "lds", "out", "cc", "nm", "objcopy"):
        p.add_argument("--" + opt, required=True)
    p.add_argument("--extra-lib", action="append", default=[], help="a library the plugin takes members from")
    p.add_argument("flags", nargs="*")
    a = p.parse_args()

    symbols = app_symbols(a.nm, a.app)
    if AREA not in symbols:
        sys.exit(f"link_plugin: the app has no {AREA}")
    area, size = symbols[AREA]
    # Every --wrap of the app, and the plugin's own: a __wrap_<f> that
    # libt386.a defines wraps <f> inside the plugin.
    lib_out = subprocess.run([a.nm, "-g", "--defined-only", a.lib], check=True, capture_output=True, text=True).stdout
    lib_wraps = {f[2] for f in (line.split() for line in lib_out.splitlines()) if len(f) == 3 and f[2].startswith("__wrap_")}
    wraps = sorted({s[len("__wrap_"):] for s in symbols if s.startswith("__wrap_")} |
                   {s[len("__wrap_"):] for s in lib_wraps})

    elf = a.out + ".elf"
    cmd = [a.cc, *a.flags, "-nostdlib", "-nostartfiles", "-Wl,--gc-sections", "-Wl,--no-warn-rwx-segments",
           f"-Wl,--defsym=__plugin_area={area:#x}", f"-Wl,--defsym=__plugin_area_end={area + size:#x}",
           f"-Wl,-T,{a.lds}", f"-Wl,--just-symbols={a.app}", *[f"-Wl,--wrap={w}" for w in wraps],
           "-Wl,--whole-archive", a.lib, "-Wl,--no-whole-archive", *a.extra_lib, "-Wl,-Map," + a.out + ".map",
           "-o", elf]
    r = subprocess.run(cmd)
    if r.returncode:
        sys.exit(r.returncode)
    subprocess.run([a.objcopy, "-O", "binary", elf, a.out], check=True)

    image = bytearray(open(a.out, "rb").read())
    at = image.find(PLACEHOLDER)
    if at < 0 or image.find(PLACEHOLDER, at + 1) >= 0:
        sys.exit("link_plugin: no single SHA placeholder in the head")
    sha = hashlib.sha256(open(a.app, "rb").read()).hexdigest().encode()
    image[at:at + 64] = sha
    name = a.name.encode()[:14]
    image[at + 65:at + 65 + len(name)] = name  # t386_plugin_head_t.name follows the SHA

    symbols = {}
    for line in subprocess.run([a.nm, elf], check=True, capture_output=True, text=True).stdout.splitlines():
        f = line.split()
        if len(f) == 3 and f[2] in ("__plugin_file_end", "__plugin_end"):
            symbols[f[2]] = int(f[0], 16)
    # objcopy stops at the last byte of data, but the loader reads up to
    # __plugin_file_end, which is aligned past it: pad to that.
    file_end = symbols["__plugin_file_end"] - area
    if len(image) > file_end:
        sys.exit(f"link_plugin: {len(image)} bytes, more than __plugin_file_end ({file_end})")
    image += bytes(file_end - len(image))
    open(a.out, "wb").write(image)
    end = symbols["__plugin_end"] - area
    print(f"plugin {a.name}: {len(image)} bytes, {end} in memory, area {size}")


if __name__ == "__main__":
    main()

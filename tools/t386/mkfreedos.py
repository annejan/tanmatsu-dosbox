# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Makes the tiny386 engine's C: disk from FreeDOS 1.4 Lite (FD14LITE.img,
# in https://download.freedos.org/1.4/FD14-LiteUSB.zip): the installer and
# its packages go, except the mouse driver CTMOUSE, which tiny386 needs (it
# has no INT 33h of its own); FDAUTO.BAT loads it and starts at the prompt,
# and unused clusters are zeroed so that the image packs small. Writes <out>/hda.img and
# <out>/hda.img.z (zlib), which the app unpacks on the badge. Needs pyfatfs.
#
#   python -I tools/t386/mkfreedos.py FD14LITE.img out
import io, os, struct, sys, zipfile, zlib
from pyfatfs.PyFatFS import PyFatFS

SECT = 512
START = 63  # the partition's first sector

FDAUTO = '\r\n'.join([
    '@echo off',
    'SET DOSDIR=C:\\FREEDOS',
    'SET PATH=%DOSDIR%\\BIN',
    'SET DIRCMD=/P /OGN /Y',
    'SET BLASTER=A220 I5 D1 H5 T6',
    'alias reboot=fdapm warmboot',
    'alias halt=fdapm poweroff',
    'CTMOUSE',
    'IF EXIST D:\\RUN.BAT GOTO RUN',
    'IF EXIST C:\\RUN.BAT GOTO CRUN',
    'echo.',
    'echo FreeDOS 1.4 on tiny386. C:\\RUN.BAT, if there is one, runs at start.',
    'GOTO END',
    ':CRUN',
    'CALL C:\\RUN.BAT',
    'GOTO END',
    ':RUN',
    'D:',
    'CALL D:\\RUN.BAT',
    ':END',
    '']).encode('ascii')


def zero_free_clusters(part: bytearray) -> int:
    bps, spc, rsvd, nfats, rootents, tot16, fatsz = struct.unpack_from('<HBHBHHxH', part, 11)
    tot = tot16 or struct.unpack_from('<I', part, 32)[0]
    assert bps == SECT
    root_secs = (rootents * 32 + SECT - 1) // SECT
    data = rsvd + nfats * fatsz + root_secs
    clusters = (tot - data) // spc
    assert 4085 <= clusters < 65525, 'FAT16 only'
    fat = rsvd * SECT
    zeroed = 0
    for c in range(2, clusters + 2):
        if struct.unpack_from('<H', part, fat + 2 * c)[0] == 0:
            at = (data + (c - 2) * spc) * SECT
            part[at:at + spc * SECT] = bytes(spc * SECT)
            zeroed += 1
    return zeroed


def main():
    src, out = sys.argv[1], sys.argv[2]
    os.makedirs(out, exist_ok=True)
    img = open(src, 'rb').read()
    part_path = os.path.join(out, 'hda.part')
    with open(part_path, 'wb') as f:
        f.write(img[START * SECT:])
    fs = PyFatFS(part_path)
    with zipfile.ZipFile(io.BytesIO(fs.readbytes('/PACKAGES/BASE/CTMOUSE.ZIP'))) as z:
        fs.writebytes('/FREEDOS/BIN/CTMOUSE.EXE', z.read('BIN/CTMOUSE.EXE'))
    fs.removetree('/PACKAGES')
    fs.remove('/SETUP.BAT')
    with fs.open('/FDAUTO.BAT', 'wb') as f:
        f.write(FDAUTO)
    fs.close()
    part = bytearray(open(part_path, 'rb').read())
    os.remove(part_path)
    n = zero_free_clusters(part)
    hda = img[:START * SECT] + bytes(part)
    with open(os.path.join(out, 'hda.img'), 'wb') as f:
        f.write(hda)
    packed = zlib.compress(hda, 9)
    with open(os.path.join(out, 'hda.img.z'), 'wb') as f:
        f.write(packed)
    print(f'hda.img {len(hda)} bytes, {n} free clusters zeroed; hda.img.z {len(packed)} bytes')


main()

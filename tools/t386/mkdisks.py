# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Rewrites FDAUTO.BAT on hda.img so it runs D:\RUN.BAT when a second disk
# has one, and builds a small hdb.img (MBR + FAT12 partition) with RUN.BAT.
import os, struct, sys, shutil
from pyfatfs.PyFat import PyFat
from pyfatfs.PyFatFS import PyFatFS

out = sys.argv[1]
run_bat = sys.argv[2].replace('\\n', '\r\n')
SECT = 512
START = 63

def splice_edit(img, edit):
    part = img + '.part'
    with open(img, 'rb') as f:
        data = f.read()
    with open(part, 'wb') as f:
        f.write(data[START * SECT:])
    fs = PyFatFS(part)
    edit(fs)
    fs.close()
    with open(part, 'rb') as f:
        p = f.read()
    with open(img, 'wb') as f:
        f.write(data[:START * SECT] + p)
    os.remove(part)

FDAUTO = ('@echo off\r\nSET DOSDIR=C:\\FREEDOS\r\nSET PATH=%DOSDIR%\\BIN\r\n'
          'SET BLASTER=A220 I5 D1 H5 T6\r\nIF EXIST D:\\RUN.BAT GOTO RUN\r\n'
          'C:\r\ncd \\WOLF3D\r\nWOLF3D\r\nGOTO END\r\n:RUN\r\nD:\r\nCALL D:\\RUN.BAT\r\n:END\r\n')

hda = os.path.join(out, 'hda.img')
if '--hda' in sys.argv:
    def e(fs):
        with fs.open('/FDAUTO.BAT', 'w') as f:
            f.write(FDAUTO)
    splice_edit(hda, e)
    print('hda: FDAUTO.BAT rewritten')

# hdb: 16 heads x 63 sectors x 3 cylinders = 3024 sectors (1.5 MB)
total = 16 * 63 * 3
psize = total - START
part = os.path.join(out, 'hdb.part')
with open(part, 'wb') as f:
    f.truncate(psize * SECT)
pf = PyFat()
pf.mkfs(part, PyFat.FAT_TYPE_FAT12, size=psize * SECT, label='RUN')
pf.close()
with open(part, 'r+b') as f:      # geometry and hidden sectors: DOS divides by them
    f.seek(0x18); f.write(struct.pack('<HHI', 63, 16, START))   # geometry, hidden sectors
fs = PyFatFS(part)
with fs.open('/RUN.BAT', 'w') as f:
    f.write(run_bat)
fs.close()
def chs(lba):
    c, r = divmod(lba, 16 * 63); h, s = divmod(r, 63)
    return bytes([h, ((c >> 2) & 0xc0) | (s + 1), c & 0xff])
mbr = bytearray(SECT)
mbr[446:462] = bytes([0x00]) + chs(START) + bytes([0x01]) + chs(total - 1) + struct.pack('<II', START, psize)
mbr[510:512] = b'\x55\xaa'
with open(part, 'rb') as f:
    p = f.read()
with open(os.path.join(out, 'hdb.img'), 'wb') as f:
    f.write(bytes(mbr) + bytes((START - 1) * SECT) + p)
os.remove(part)
print('hdb:', os.path.getsize(os.path.join(out, 'hdb.img')), 'bytes')

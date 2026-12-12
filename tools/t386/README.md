# Tools for the tiny386 engine

`hostrun.c` runs tiny386 on the PC without a window. It takes the same ini
file, disk images and key script as the badge (`autorun.txt`, without its
first two lines), and writes screenshots as PPM files. Use it to test a disk
image or a key script before it goes to the badge. It does not use the
translator: tiny386's interpreter runs at 30 to 170 M instructions a second
on a desktop.

    T=components/t386/tiny386
    cc -O2 -w -I $T -DI386_ENABLE_FPU -DUSE_FMOPL -o hostrun tools/t386/hostrun.c \
       $T/{ini,i8259,i8254,ide,vga,vgafont,i8042,misc,adlib,ne2000,i8257,sb16,pcspk,fmopl,pc,pci,i386,fpu}.c -lm
    ./hostrun host.ini 20 keys.txt shots/

`mkdisks.py` makes the second disk, `hdb.img` (1.5 MB, FAT12), which holds
`RUN.BAT`. `--hda` also rewrites `FDAUTO.BAT` on `hda.img`, once, so that
it runs `D:\RUN.BAT` when there is one. Then a test needs only the small
disk on the card. It needs pyfatfs:

    python -I tools/t386/mkdisks.py out 'C:\ncd \WOLF3D\nWOLF3D tedlevel 0 nowait\n'

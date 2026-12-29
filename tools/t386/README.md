# Tools for the tiny386 engine

The engine itself is a plugin: the app with both engines is over the
3.2 MB AppFS limit. `components/t386` compiles tiny386 with tab5-pc's
translator into `libt386.a`; the build links all of it against the app's
symbols into `build/tanmatsu/plugins/t386.plg` (about 1.1 MB). The app
(`components/t386_loader`) loads that file into a fixed 1.5 MB area of
PSRAM and runs it from there. The head of the file holds the SHA-256 of the
app's ELF file, and the app refuses a plugin of another build: install both
together.

    make install DEVICE=tanmatsu          # the app
    make install-plugin DEVICE=tanmatsu   # its plugin, to /sd/dosbox/t386/t386.plg

The app also looks for `t386.plg` next to itself, in
`/sd/apps/com.annejan.dosbox/` and `/int/apps/com.annejan.dosbox/`.

`hostrun.c` runs tiny386 on the PC without a window. It takes the same ini
file, disk images and key script as the badge (`autorun.txt`, without its
first two lines), and writes screenshots as PPM files. Use it to test a disk
image or a key script before it goes to the badge. It does not use the
translator: tiny386's interpreter runs at 30 to 170 M instructions a second
on a desktop.

    T=components/t386/tiny386
    cc -O2 -w -I $T -DI386_ENABLE_FPU -DUSE_FMOPL -o hostrun tools/t386/hostrun.c \
       $T/{ini,i8259,i8254,ide,vga,vgafont,i8042,misc,adlib,ne2000,i8257,sb16,pcspk,fmopl,pc,pci,i386,fpu}.c -lm \
       -Wl,--wrap=adlib_write -Wl,--wrap=i8259_set_irq
    ./hostrun host.ini 20 keys.txt shots/
    T386_WAV=out.wav ./hostrun host.ini 40 keys.txt shots/   # the sound too

`mkdisks.py` makes the second disk, `hdb.img` (1.5 MB, FAT12), which holds
`RUN.BAT`. `--hda` also rewrites `FDAUTO.BAT` on `hda.img`, once, so that
it runs `D:\RUN.BAT` when there is one. Then a test needs only the small
disk on the card. It needs pyfatfs:

    python -I tools/t386/mkdisks.py out 'C:\ncd \WOLF3D\nWOLF3D tedlevel 0 nowait\n'

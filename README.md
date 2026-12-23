# Apple IIe emulator for testing assembly code

Edit a source file, run it in about a second, then write it to a real floppy with ADTPro.

    ./a2 run    examples/hello.s     # assemble, run, print the screen in the terminal
    ./a2 window examples/bars.s      # run in a window; reloads each time you save the file
    ./a2 test                        # run the automated tests
    ./a2 disk   examples/hello.s     # make a bootable ProDOS disk image
    ./a2 mame   examples/hello.s     # boot that disk image in MAME

Sources can be **ca65** or **Merlin 8** syntax; it is detected automatically.

## 1. Emulate a program

1. Write a source file. Use `ORG $6000` (Merlin) or `.org $6000` (ca65). ca65 files
   without `.org` load at `$0803`.
2. Run it:

       ./a2 run myprog.s

   This prints the text screen, why the program stopped, the registers, and any bytes sent
   out the serial card. If it crashed, you also get the last 12 instructions with your labels.
3. Useful options:

   | Option | What it does |
   |---|---|
   | `--keys 'HELLO{RETURN}'` | type keys; also `{LEFT}` `{ESC}` `{^C}` |
   | `--png shot.png` | save a screenshot (for graphics) |
   | `--trace 50` | show the last 50 instructions |
   | `-b LABEL` | stop at a label or `'$6010'` |
   | `--seconds 60` | emulated time limit (default 10) |
   | `--cpu 65c02` | Enhanced IIe; the default is the original IIe's 6502 |
   | `--org 0x2000` | override the load address |

4. To try it by hand, use `./a2 window myprog.s` and leave it open while you edit.
   Left/Right Alt are Open/Solid Apple, F12 is Ctrl-Reset, F5 restarts, F2 takes a
   screenshot, and your mouse is the AppleMouse.

### Automated tests

Copy `tests/test_serialmouse.py` as a starting point; it tests the real
`../apple2_serial_mouse/serialmouse2.s`. The basics:

    m = Apple2.program("myprog.s")
    m.type("A{RETURN}")
    m.run()                        # "exit", "running", "brk", "hang", ...
    m.screen(); m.peek("LABEL"); m.serial_out()
    cycles = m.call("MYSUB", a=5)  # call one routine and time it
    m.mouse(5, -3, button=1); m.apples(open=True); m.serial_in(b"hi")

### What is emulated

6502/65C02 with cycle counts, 128K with language card, all IIe text and graphics modes,
keyboard, paddles, speaker sound (`m.record("x.wav", seconds)` in tests), Super Serial Card in slot 1, AppleMouse in slot 4.

Not emulated: **ProDOS/DOS calls and disk drives** (use `./a2 mame`), interrupts,
Super Serial Card firmware (`PR#1`; direct 6551 access works), undocumented 6502
opcodes. Merlin macros, `PUT`/`USE` and `LUP` are not translated. Hi-res colours and the
text font are approximate.

## 2. Check it as a real disk (MAME)

    ./a2 mame myprog.s

This builds `build/MYPROG.PO` (ProDOS + BASIC.SYSTEM + your program) and boots it. The
program is stored twice: under its own name, and as `STARTUP`, which runs at boot. Use
`./a2 disk --no-autorun` to leave `STARTUP` out and type `BRUN MYPROG` yourself.

MAME has no mouse card here (its microcontroller ROM is missing), so test mouse code with
`run`, `window` or `test`.

## 3. Write it to a real floppy with ADTPro

### One-time setup

1. **Cable:** connect the Super Serial Card to the Pi's USB serial adapter. With a
   straight-through cable the card's jumper block points to *Terminal*; with a null-modem
   cable it points to *Modem*. Card switches: SW1 `1001111`, SW2 `1101100` (1 = on).
2. **ADTPro disk:** you need a floppy that boots the ADTPro client. If you have one, skip
   this step. Otherwise, start your Apple and press Ctrl-Reset before it reads a disk, then
   start the server (step 3 below) and choose *Bootstrapping > ProDOS > Speediboot*. On the
   Apple type what the dialog shows. With the card in slot 1 that is:

       IN#1
       <Ctrl-A>14B            (then Return)

   Click OK. When the client appears, press `F` to format a blank disk, then `R` to receive
   `ADTPRO-2.1.0.DSK` onto it. That floppy now boots ADTPro.

### Each time

1. On the Pi, build the image and copy it to ADTPro's `disks` folder:

       ./a2 disk --adt myprog.s

2. Free the serial port if the keyboard/mouse service is using it:

       sudo systemctl stop a2input

3. Start the server in serial mode (port `/dev/ttyUSB0`, speed 115200):

       ~/Downloads/ADTPro-2.1.0/adtpro.sh serial

4. On the Apple, boot the ADTPro floppy and choose the serial version. In its
   configuration screen (`G`) select the Super Serial Card in **slot 1** at **115200**.
5. Press `D` then Return. If the Pi's file list appears, the connection works.
6. Put in a disk **you don't mind erasing**. If it is brand new, press `F` to format it.
7. Press `R`, type the name printed in step 1 (e.g. `DEV.MYPROG.PO`), or press Return to
   pick it from a list. Choose the floppy drive (280 blocks, usually slot 6 drive 1).
8. Wait for *Complete*. An `X` in the progress bar means a bad block: try another disk.
9. Reboot from the new disk. Your program starts by itself.
10. Restart the keyboard/mouse service if you use it: `sudo systemctl start a2input`

### If it doesn't work

- **No directory listing:** check that the slot and speed match on both ends, then the
  jumper block. `ls /dev/ttyUSB*` should show the adapter.
- **Garbled data or timeouts:** set both ends to 19200, and suspect the cable.
- **Port busy:** the `a2input` service or a terminal program still has it open.

## ROMs and other files

- `roms/`: Apple IIe firmware from the Asimov archive (`emulators/rom_images`), for use with
  your own IIe. All files match MAME's checksums except the original IIe character set
  (`342-0133-a.chr`), a slightly different dump that makes MAME print a harmless warning.
- `disks/prodos.dsk`: the ProDOS 2.4.2 image that boot disks are made from.
- Both are Apple's copyrighted software, so `.gitignore` keeps them out of git.
- Without `roms/`, the emulator falls back to a small built-in ROM (`rom.s`) covering the
  common monitor routines. Force one with `--rom real` or `--rom builtin`.
- Needs `cc65`, `gcc`, `python3-pygame`, `mame` and Java. AppleCommander and ADTPro are
  expected in `~/Downloads`; set `AC_JAR` or `ADTPRO` if they move.

Code: `core.c` (CPU and hardware), `a2.py` (Python API and Merlin translator), `a2`
(commands), `window.py`, `rom.s`. The CPU passes Klaus Dormann's 6502 and 65C02 test suites.

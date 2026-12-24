# Amino

A small nano-style text editor for the AmigaOS Shell.

Amino runs inside the console it was started from, like nano in a
terminal, so it also works on a serial line (`AUX:`) or any other remote
shell. It is a single executable with no dependencies: no ixemul, no
libraries or assigns to install. Text is ISO Latin-1.

    Amino [FILE] [ROWS=n] [COLS=n]

Requires AmigaOS 2.04 or later (dos.library V37). Shell only.

## Download

Ready-built executable, rebuilt automatically from every change:

**https://github.com/ChuckyGang/Amino/releases/latest/download/Amino**

or as a compressed archive:
https://github.com/ChuckyGang/Amino/releases/latest/download/Amino.lha

Copy `Amino` to `C:` (or anywhere in your path). If it will not start after
transferring it, set the protection bits: `Protect C:Amino +rwed`.

## Keys

`^X` = hold Ctrl and press X. `Esc X` = press Esc, release, press X.

| Key | Also | Action |
|---|---|---|
| `^G` | F1, Help | Help |
| `^X` | F2 | Exit (asks to save a modified buffer) |
| `^O` | F3 | Write the buffer to a file |
| `^R` | F5 | Insert another file at the cursor |
| `^W` | F6 | Search (not case sensitive) |
| `Esc W` | | Search again |
| `^\` | `Esc R` | Search and replace |
| `^_` | `Esc G` | Go to line (`line` or `line,column`) |
| `^C` | F11 | Show cursor position |
| `^K` | F9 | Cut the current line |
| `Esc 6` | | Copy the current line |
| `^U` | F10 | Paste |
| `^Y` / `^V` | F7 / F8, Shift-Up / Shift-Down | Previous / next page |
| `^A` / `^E` | Shift-Left / Shift-Right | Start / end of line |
| `Esc \` / `Esc /` | | First / last line |
| `^L` | | Redraw and re-read the window size |
| `Esc }` | | Indent the current line by one tab |
| `Esc {` | Shift-Tab | Unindent the current line by one tab stop |
| `Esc I` | | Auto indent on/off |

Auto indent is on by default: Enter starts the new line with the same
leading spaces/tabs as the current one. Turn it off with `Esc I` before
pasting already-indented text into the terminal, or every line gets its
indentation twice.

Not in this version: undo, marking a region, syntax colouring, a config
file, multiple buffers.

## Window size

* In a Shell window the size is read from the console and followed live
  when the window is resized.
* On a serial terminal the size is asked once at startup (cursor position
  report). After resizing the terminal, press `^L`.
* If the terminal does not answer, 80x24 is assumed. Fix the size with
  `ROWS=`/`COLS=`, or with the `AMINOSIZE` variable (`setenv AMINOSIZE 80x24`,
  columns first). Arguments win over the variable, both win over detection.

A remote terminal should be set to ISO-8859-1 (not UTF-8) for characters
above 127 to show correctly.

If the console disappears while the buffer is modified, the text is
written to `<file>.save` (`amino.save` for an unnamed buffer).

## Build

    make            # out/Amino (+ .exe copy) with the Bartman/Abyss toolchain
    make host       # out/amino-host: same editor core on a POSIX terminal
    make aminet     # out/aminet/Amino.lha and .readme, ready to upload
    make test       # automated tests against the host build
    make test-boot  # boot the WB3.1 baseline in fs-uae and start Amino

Override the toolchain path with `make BARTMAN=/path/to/amiga-debug-x.y.z/bin/linux`.

Source and bug reports: https://github.com/ChuckyGang/Amino

## Source layout

| File | Contents |
|---|---|
| `src/term.c` | Terminal layer: output sequences, key decoding, size detection |
| `src/buf.c` | Text buffer (linked list of lines), file load/save |
| `src/screen.c` | Drawing, prompts, help viewer |
| `src/edit.c` | Editing commands, main loop |
| `src/sys_amiga.c` | AmigaOS platform layer and entry point |
| `host/sys_posix.c` | POSIX platform layer for the host build |
| `test/run_tests.py` | pty tests with a mini terminal emulator (VT and Amiga console modes) |

Only `sys_amiga.c` includes AmigaOS headers; the rest is portable C.

## Test status

The editor core is covered by `make test` on the host build, including a
simulated Amiga console (8-bit CSI keys, bounds report, resize events).
The 68k executable has not yet been run on a real AmigaOS console.

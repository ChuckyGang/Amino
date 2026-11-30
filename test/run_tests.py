#!/usr/bin/env python3
"""Automated tests for the Amino editor core.

Runs the host build (out/amino-host) on a pty against a small terminal
emulator that can pose either as a VT100-style serial terminal or as an
Amiga console window (8-bit CSI keys, window bounds report, resize
events), then checks the screen and the files written.
"""
import os, pty, random, select, sys, tempfile, time, fcntl, termios, struct

HERE = os.path.dirname(os.path.abspath(__file__))
BIN = os.path.join(HERE, "..", "out", "amino-host")


class Term:
    def __init__(self, rows=24, cols=80, amiga=False, answer=True):
        self.rows, self.cols, self.amiga, self.answer = rows, cols, amiga, answer
        self.grid = [[" "] * cols for _ in range(rows)]
        self.r = self.c = 0
        self.state = 0
        self.seq = ""
        self.reply = b""
        self.wrap = True
        self.errors = []

    def resize(self, rows, cols):
        self.rows, self.cols = rows, cols
        self.grid = [[" "] * cols for _ in range(rows)]
        self.r = min(self.r, rows - 1)
        self.c = min(self.c, cols - 1)

    def feed(self, data):
        for b in data:
            ch = chr(b)
            if self.state == 0:
                if b == 0x1B:
                    self.state = 1
                elif b == 0x0D:
                    self.c = 0
                elif b == 0x0A:
                    self.r = min(self.r + 1, self.rows - 1)
                elif b < 0x20 or 0x80 <= b < 0xA0:
                    self.errors.append("raw control byte %#x" % b)
                else:
                    if self.c >= self.cols:
                        self.errors.append("write past right edge")
                        self.c = self.cols - 1
                    self.grid[self.r][self.c] = ch
                    if self.r == self.rows - 1 and self.c == self.cols - 1:
                        self.errors.append("bottom-right cell written")
                    if self.c < self.cols - 1:
                        self.c += 1
            elif self.state == 1:
                if ch == "[":
                    self.state, self.seq = 2, ""
                else:
                    self.errors.append("unknown ESC %r" % ch)
                    self.state = 0
            else:
                if 0x40 <= b <= 0x7E:
                    self.csi(self.seq, ch)
                    self.state = 0
                else:
                    self.seq += ch

    def csi(self, seq, fin):
        def nums(s):
            return [int(x) if x else 0 for x in s.split(";")] if s else []
        if fin == "H":
            n = nums(seq)
            r = (n[0] if len(n) > 0 and n[0] else 1) - 1
            c = (n[1] if len(n) > 1 and n[1] else 1) - 1
            self.r = max(0, min(r, self.rows - 1))
            self.c = max(0, min(c, self.cols - 1))
        elif fin == "K":
            for c in range(self.c, self.cols):
                self.grid[self.r][c] = " "
        elif fin == "J":
            for c in range(self.c, self.cols):
                self.grid[self.r][c] = " "
            for r in range(self.r + 1, self.rows):
                self.grid[r] = [" "] * self.cols
        elif fin == "L":
            self.grid.insert(self.r, [" "] * self.cols)
            self.grid.pop()
        elif fin == "M":
            self.grid.pop(self.r)
            self.grid.append([" "] * self.cols)
        elif fin == "m":
            pass
        elif fin in "hl" and seq in ("?7", "?25"):
            pass
        elif fin == "p" and seq in (" ", "0 "):
            pass
        elif fin == "q" and seq == "0 ":
            if self.amiga:
                self.reply += b"\x9b1;1;%d;%d r" % (self.rows, self.cols)
        elif fin in "{}" and seq == "12":
            pass
        elif fin == "n" and seq == "6":
            if self.answer and not self.amiga:
                self.reply += b"\x1b[%d;%dR" % (self.r + 1, self.c + 1)
        else:
            self.errors.append("unknown CSI %r %r" % (seq, fin))

    def line(self, r):
        return "".join(self.grid[r]).rstrip()

    def text(self):
        return [self.line(r) for r in range(self.rows)]


class Session:
    def __init__(self, args, rows=24, cols=80, amiga=False, answer=True, env=None):
        self.t = Term(rows, cols, amiga, answer)
        pid, fd = pty.fork()
        if pid == 0:
            e = dict(os.environ)
            e.pop("AMINOSIZE", None)
            if env:
                e.update(env)
            os.execve(BIN, [BIN] + args, e)
        self.pid, self.fd = pid, fd
        self.alive = True
        self.pump(2.0 if not (amiga or answer) else 0.8)

    def pump(self, quiet=0.15, maxwait=5.0):
        end = time.time() + maxwait
        while time.time() < end:
            r, _, _ = select.select([self.fd], [], [], quiet)
            if not r:
                return
            try:
                data = os.read(self.fd, 65536)
            except OSError:
                self.alive = False
                return
            if not data:
                self.alive = False
                return
            self.t.feed(data)
            if self.t.reply:
                os.write(self.fd, self.t.reply)
                self.t.reply = b""

    def send(self, data, quiet=0.15):
        if isinstance(data, str):
            data = data.encode("latin-1")
        os.write(self.fd, data)
        self.pump(quiet)

    def wait_exit(self):
        # The pty can report end-of-file a moment before the process has
        # actually exited, so keep polling for real time, not iterations.
        end = time.time() + 5.0
        while time.time() < end:
            if self.alive:
                self.pump(0.05)
            else:
                time.sleep(0.02)
            p, st = os.waitpid(self.pid, os.WNOHANG)
            if p:
                return os.WEXITSTATUS(st) if os.WIFEXITED(st) else -2
        os.kill(self.pid, 9)
        os.waitpid(self.pid, 0)
        return -1

    def kill(self):
        try:
            os.kill(self.pid, 9)
            os.waitpid(self.pid, 0)
        except OSError:
            pass


def ctrl(c):
    return bytes([ord(c) & 0x1F])


failures = 0


def check(cond, what, detail=""):
    global failures
    if cond:
        print("  ok   " + what)
    else:
        failures += 1
        print("  FAIL " + what + ("  -- " + str(detail) if detail else ""))


def tmpfile(content=None):
    fd, name = tempfile.mkstemp(prefix="amino-test-")
    os.close(fd)
    if content is None:
        os.unlink(name)
    else:
        with open(name, "wb") as f:
            f.write(content)
    return name


def read(name):
    with open(name, "rb") as f:
        return f.read()


def test_new_file():
    print("new file, type, save, exit (VT terminal)")
    name = tmpfile()
    s = Session([name])
    t = s.t
    check("Amino" in t.line(0) and os.path.basename(name) in t.line(0), "title bar", t.line(0))
    check("New File" in t.line(21), "New File message", t.line(21))
    check(t.line(22).startswith("^G Get Help") and t.line(23).startswith("^X Exit"), "help rows", t.text()[22:])
    s.send("Hello world\rSecond line\tTab\r\xe5\xe4\xf6 Latin-1")
    check(t.line(1) == "Hello world", "typed row 1", t.line(1))
    check(t.line(2) == "Second line     Tab", "tab expanded", t.line(2))
    check(t.line(3) == "\xe5\xe4\xf6 Latin-1", "latin-1 row", t.line(3))
    check("Modified" in t.line(0), "Modified flag")
    s.send(ctrl("O"))
    check(t.line(21).startswith("File Name to Write: " + name[:20]), "write prompt", t.line(21))
    s.send("\r")
    check("Wrote 3 lines" in t.line(21), "wrote message", t.line(21))
    check("Modified" not in t.line(0), "Modified cleared")
    s.send(ctrl("X"))
    check(s.wait_exit() == 0, "clean exit")
    check(read(name) == b"Hello world\nSecond line\tTab\n\xe5\xe4\xf6 Latin-1", "file content", read(name))
    check(not t.errors, "no terminal errors", t.errors[:3])
    os.unlink(name)


def test_exit_prompt():
    print("exit with modified buffer")
    name = tmpfile(b"abc\n")
    s = Session([name])
    s.send("X")
    s.send(ctrl("X"))
    check("Save modified buffer?" in s.t.line(21), "save prompt", s.t.line(21))
    check(s.t.line(22).startswith(" Y Yes"), "yes/no help", s.t.line(22))
    s.send(ctrl("C"))
    check("Cancelled" in s.t.line(21), "cancel")
    s.send(ctrl("X"))
    s.send("n")
    check(s.wait_exit() == 0, "exit without saving")
    check(read(name) == b"abc\n", "file untouched")
    s = Session([name])
    s.send("X")
    s.send(ctrl("X"))
    s.send("y")
    s.send("\r")
    check(s.wait_exit() == 0, "exit with saving")
    check(read(name) == b"Xabc\n", "file saved", read(name))
    os.unlink(name)


def test_navigation():
    print("load, scroll, page, goto, search, replace, cut/paste")
    lines = ["line %03d of the test file" % i for i in range(1, 201)]
    name = tmpfile(("\n".join(lines) + "\n").encode())
    s = Session([name])
    t = s.t
    check("Read 200 lines" in t.line(21), "read message", t.line(21))
    check(t.text()[1:21] == lines[0:20], "first page")
    s.send("\x1b[B" * 25)
    check(t.text()[1:21] == lines[6:26], "scrolled down line by line", t.text()[1:4])
    s.send("\x1b[A" * 25)
    check(t.text()[1:21] == lines[0:20], "scrolled back up", t.text()[1:4])
    s.send(ctrl("V"))
    check(t.text()[1:21] == lines[18:38], "page down", t.text()[1:3])
    s.send(ctrl("Y"))
    check(t.text()[1:21] == lines[0:20], "page up")
    s.send(ctrl("_"))
    check(t.line(21).startswith("Enter line number"), "goto prompt")
    s.send("150\r")
    check(lines[149] in t.text()[1:21], "goto line 150")
    s.send(ctrl("C"))
    check("line 150/201" in t.line(21), "cursor position", t.line(21))
    s.send(ctrl("W"))
    s.send("LINE 042\r")
    s.send(ctrl("C"))
    check("line 42/201" in t.line(21) and "Search" not in t.line(21), "search wrapped to line 42", t.line(21))
    s.send(ctrl("W"))
    s.send("no such text\r")
    check("not found" in t.line(21), "search not found", t.line(21))
    # cut two lines, move, paste
    s.send(ctrl("K") + ctrl("K"))
    s.send("\x1b\\")            # Esc \ : first line
    s.send(ctrl("U"))
    check(t.text()[1:4] == [lines[41], lines[42], lines[0]], "cut + paste at top", t.text()[1:4])
    # replace all
    s.send(ctrl("\\"))
    check(t.line(21).startswith("Search (to replace)"), "replace prompt", t.line(21))
    s.send("of the\r")
    s.send("in a\r")
    check("Replace this instance?" in t.line(21), "replace ask", t.line(21))
    s.send("a")
    check("Replaced 200 occurrences" in t.line(21), "replace all", t.line(21))
    s.send(ctrl("O") + b"\r")
    s.send(ctrl("X"))
    s.wait_exit()
    exp = [l.replace("of the", "in a") for l in lines]
    exp = [exp[41], exp[42]] + exp[0:41] + exp[43:]
    check(read(name) == ("\n".join(exp) + "\n").encode(), "file after edits")
    check(not t.errors, "no terminal errors", t.errors[:3])
    os.unlink(name)


def test_long_line():
    print("long line scrolls sideways")
    text = "".join(chr(ord("a") + i % 26) for i in range(300))
    name = tmpfile((text + "\nshort\n").encode())
    s = Session([name])
    t = s.t
    check(t.line(1) == text[:79] + "$", "truncated with $", t.line(1))
    s.send(ctrl("E"))
    row = t.line(1)
    check(row.startswith("$") and row.endswith(text[-10:]), "end of line visible", row)
    check(t.c == len(row), "cursor after last char", (t.c, len(row)))
    s.send("\x1b[B")
    check(t.line(1) == text[:79] + "$", "unshifted when cursor leaves", t.line(1))
    s.send(ctrl("X"))
    s.wait_exit()
    check(not t.errors, "no terminal errors", t.errors[:3])
    os.unlink(name)


def test_amiga_console():
    print("Amiga console: detection, keys, resize")
    lines = ["row %d" % i for i in range(1, 101)]
    name = tmpfile(("\n".join(lines)).encode())
    s = Session([name], rows=30, cols=77, amiga=True)
    t = s.t
    check("Read 100 lines" in t.line(27) and t.line(28).startswith("^G Get Help"), "30-row layout", t.text()[26:])
    check(t.text()[1:27] == lines[0:26], "26 text rows")
    s.send(b"\x9bS")                    # shift-down = next page
    check(t.line(1) == lines[24], "shift-down pages", t.line(1))
    s.send(b"\x9bT")
    check(t.line(1) == lines[0], "shift-up pages")
    s.send(b"\x9b A")                   # shift-left = home
    s.send(b"\x7f")                     # Del on an Amiga keyboard
    check(t.line(1) == "ow 1", "0x7F deletes forward", t.line(1))
    s.send(b"\x9b @" + b"\x08")         # shift-right = end, backspace
    check(t.line(1) == "ow", "backspace", t.line(1))
    s.send(b"\x9b?~")                   # Help key
    check("Help" in t.line(0) and "nano-style" in t.line(1), "help screen", t.text()[0:2])
    s.send(ctrl("X"))
    check(t.line(1) == "ow", "back from help", t.line(1))
    # window resized: console sends a raw event, editor re-asks the size
    t.resize(12, 50)
    s.send(b"\x9b12;0;0;0;0;0;0;0|")
    check(t.line(9) == "" and t.line(10).startswith("^G Get Help"), "12-row layout after resize", t.text())
    check(t.text()[1:9] == ["ow"] + lines[1:8], "text after resize", t.text()[1:9])
    t.resize(6, 40)
    s.send(b"\x9b12;0;0;0;0;0;0;0|")
    check(t.text()[1:5] == ["ow"] + lines[1:4] and t.line(5) == "", "tiny window drops help rows", t.text())
    s.send(b"\x9b1~")                   # F2 = exit
    s.send("n")
    check(s.wait_exit() == 0, "F2 exits")
    check(not t.errors, "no terminal errors", t.errors[:3])
    os.unlink(name)


def test_indent():
    print("auto indent, indent/unindent")
    name = tmpfile()
    s = Session([name])
    t = s.t
    s.send("\tif (x) {\r\tfoo();\r\r}")
    check(t.text()[1:5] == ["        if (x) {", "                foo();", "", "                }"],
          "enter keeps indentation", t.text()[1:5])
    check((t.r, t.c) == (4, 17), "cursor after indentation", (t.r, t.c))
    s.send(b"\x1b[Z")                   # shift-tab
    check(t.line(4) == "        }" and (t.r, t.c) == (4, 9), "shift-tab unindents", (t.line(4), t.r, t.c))
    s.send(b"\x1b}" + b"\x1b{" + b"\x1b{" + b"\x1b{")
    check(t.line(4) == "}" and (t.r, t.c) == (4, 1), "Esc } / Esc { , stops at column 0", (t.line(4), t.r, t.c))
    s.send("\r   spaces\r" + "x")
    check(t.line(6) == "   x", "space indentation copied", t.line(6))
    s.send(b"\x1b{")
    check(t.line(6) == "x", "unindent removes a partial stop", t.line(6))
    s.send(ctrl("A") + b"  \t\x1b{")
    check(t.line(6) == "x", "unindent removes spaces + tab of one stop", t.line(6))
    s.send(ctrl("A") + b"    " + ctrl("B") * 2 + b"\r")
    check(t.line(6) == "" and t.line(7) == "    x" and (t.r, t.c) == (7, 2),
          "enter inside the indentation", (t.text()[6:8], t.r, t.c))
    s.send(b"\x1bi")
    check("Auto indent disabled" in t.line(21), "Esc I message", t.line(21))
    s.send(ctrl("E") + b"\ry")
    check(t.line(8) == "y", "no indentation when off", t.line(8))
    s.send(ctrl("O") + b"\r" + ctrl("X"))
    check(s.wait_exit() == 0, "clean exit")
    check(read(name) == b"\tif (x) {\n\t\tfoo();\n\n}\n   spaces\n\n    x\ny",
          "file content (no trailing white space on blank lines)", read(name))
    check(not t.errors, "no terminal errors", t.errors[:3])
    os.unlink(name)


def test_forced_size():
    print("forced size (args / AMINOSIZE), silent terminal")
    s = Session(["ROWS=10", "COLS=40"], answer=False)
    check(s.t.line(8).startswith("^G Get Help") and s.t.line(9).startswith("^X Exit"), "ROWS/COLS honoured", s.t.text())
    s.send(ctrl("X")); s.wait_exit()
    s = Session([], answer=False, env={"AMINOSIZE": "60x12"})
    check(s.t.line(10).startswith("^G Get Help"), "AMINOSIZE honoured", s.t.text())
    s.send(ctrl("X")); s.wait_exit()
    s = Session([], answer=False)
    check(s.t.line(22).startswith("^G Get Help"), "falls back to 80x24", s.t.text()[20:])
    s.send(ctrl("X")); s.wait_exit()


def test_fuzz(seed, amiga):
    random.seed(seed)
    rows, cols = random.choice([(24, 80), (9, 30), (16, 50), (5, 20)])
    body = "\n".join("".join(random.choice("abc de\tfg") for _ in range(random.randint(0, 70)))
                     for _ in range(random.randint(1, 60)))
    name = tmpfile(body.encode())
    s = Session([name], rows=rows, cols=cols, amiga=amiga)
    t = s.t
    keys = [b"a", b"b", b" ", b"\t", b"\r", b"\x08", ctrl("D"), ctrl("K"), ctrl("U"),
            b"\x1b[A", b"\x1b[B", b"\x1b[C", b"\x1b[D", ctrl("A"), ctrl("E"),
            ctrl("Y"), ctrl("V"), b"\x1b[A", b"\x1b[B", b"x", b"\r", b"\x1b6",
            b"\x1b[Z", b"\x1b}", b"\x1b{"]
    bad = None
    for step in range(60):
        burst = b"".join(random.choice(keys) for _ in range(random.randint(1, 12)))
        s.send(burst, quiet=0.04)
        inc = t.text()
        cur = (t.r, t.c)
        s.send(ctrl("L"), quiet=0.06)
        full = t.text()
        # row 0 = title, text rows follow; skip the status row (messages)
        last = rows - 3 if rows >= 8 else rows - 1
        if inc[:last] != full[:last] or cur != (t.r, t.c):
            bad = (step, burst, [(i, a, b) for i, (a, b) in enumerate(zip(inc, full)) if a != b][:3], cur, (t.r, t.c))
            break
    check(bad is None, "seed %d (%dx%d%s): incremental redraw == full redraw" %
          (seed, cols, rows, ", amiga" if amiga else ""), bad)
    check(not t.errors, "seed %d: no terminal errors" % seed, t.errors[:3])
    # what is on screen must be what gets saved
    s.send(ctrl("O") + b"\r")
    s.send(b"\x1b\\", quiet=0.06)
    saved = read(name).decode("latin-1").split("\n")
    nrows = rows - 4 if rows >= 8 else rows - 2
    def render(l):
        out = ""
        for ch in l:
            out += " " * (8 - len(out) % 8) if ch == "\t" else ch
        return (out if len(out) <= cols else out[:cols - 1] + "$").rstrip()
    exp = [render(l) for l in saved[:nrows]]
    exp += [""] * (nrows - len(exp))
    check(t.text()[1:1 + nrows] == exp, "seed %d: screen matches saved file" % seed,
          [(a, b) for a, b in zip(t.text()[1:1 + nrows], exp) if a != b][:2])
    s.send(ctrl("X"))
    s.wait_exit()
    os.unlink(name)


if __name__ == "__main__":
    if not os.path.exists(BIN):
        sys.exit("build out/amino-host first (make host)")
    test_new_file()
    test_exit_prompt()
    test_navigation()
    test_long_line()
    test_amiga_console()
    test_indent()
    test_forced_size()
    print("fuzz")
    for seed in range(1, 13):
        test_fuzz(seed, amiga=(seed % 2 == 0))
    print("\n%s" % ("ALL PASSED" if not failures else "%d FAILURE(S)" % failures))
    sys.exit(1 if failures else 0)

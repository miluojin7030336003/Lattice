#!/usr/bin/env python3
"""
Interaction acceptance for the pure-C Lattice interpreter.

This is development test tooling, not a runtime dependency.  It drives the
same executable through:
  * argv commands (eval, run, example, --help, --version, ...)
  * non-TTY stdin (one complete program)
  * piped/redirected REPL input
  * a real pseudo-terminal (TTY) with prompts, continuation and EOF
  * Ctrl-C through a controlling pseudo-terminal (SIGINT)
  * native NSTextInput insertion, real NSButton actions and PNG capture
  * AppKit window actions through the app's own smoke entry point
  * a LaunchServices launch of Lattice-C.app

Run from a normal terminal (macOS pseudo-terminals are required for the TTY
part):  python3 解释器/C语言版/tests/test_interactions.py
"""

from __future__ import annotations

import os
import pty
import select
import selectors
import signal
import struct
import subprocess
import sys
import tempfile
import termios
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
COMP = HERE.parent
ROOT = COMP.parents[1]
BIN = COMP / "lattice-c"
APP = COMP / "Lattice-C.app"
APP_BIN = APP / "Contents" / "MacOS" / "LatticeC"
PROMPT = "lattice› ".encode("utf-8")
CONT = "      ...› ".encode("utf-8")

PASS = 0
FAIL = 0


def check(name, condition, detail=""):
    global PASS, FAIL
    if condition:
        PASS += 1
        print("PASS  " + name)
    else:
        FAIL += 1
        print("FAIL  " + name)
        if detail:
            print("      " + str(detail).replace("\n", "\\n")[:500])


def text(data):
    return data.decode("utf-8", "replace") if isinstance(data, (bytes, bytearray)) else data


def run_cli(*args, data=b"", cwd=ROOT, env=None, timeout=30):
    return subprocess.run(
        [str(BIN)] + [str(a) for a in args],
        input=data,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        cwd=str(cwd),
        env=env,
        timeout=timeout,
    )


def result_checks(name, res, rc, out_has=(), out_lacks=(), err_has=(),
                  err_empty=False, out_empty=False):
    check(name + " (exit code)", res.returncode == rc,
          "expected %r, got %r; stderr=%r" %
          (rc, res.returncode, text(res.stderr)[:300]))
    for needle in out_has:
        check(name + " (stdout contains %r)" % needle,
              needle in text(res.stdout), text(res.stdout)[:500])
    for needle in out_lacks:
        check(name + " (stdout lacks %r)" % needle,
              needle not in text(res.stdout), text(res.stdout)[:500])
    for needle in err_has:
        check(name + " (stderr contains %r)" % needle,
              needle in text(res.stderr), text(res.stderr)[:500])
    if err_empty:
        check(name + " (stderr is empty)", res.stderr == b"", text(res.stderr)[:500])
    if out_empty:
        check(name + " (stdout is empty)", res.stdout == b"", text(res.stdout)[:500])


class PtySession:
    """Child stdin is a TTY; stdout/stderr stay separate pipes."""

    def __init__(self, argv, cwd=ROOT):
        self.master, slave = pty.openpty()
        # Disable terminal echo only; canonical line input and isatty stay real.
        attrs = termios.tcgetattr(slave)
        attrs[3] &= ~termios.ECHO
        termios.tcsetattr(slave, termios.TCSANOW, attrs)
        self.proc = subprocess.Popen(
            [str(a) for a in argv],
            cwd=str(cwd),
            stdin=slave,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            close_fds=True,
        )
        os.close(slave)
        self.buf = {"out": bytearray(), "err": bytearray()}
        self.pipes = {"out": self.proc.stdout, "err": self.proc.stderr}
        self.sel = selectors.DefaultSelector()
        for label, stream in self.pipes.items():
            self.sel.register(stream, selectors.EVENT_READ, label)

    def mark(self, which="out"):
        return len(self.buf[which])

    def segment(self, which, start=0):
        return bytes(self.buf[which][start:])

    def _pump(self, duration):
        end = time.monotonic() + duration
        while self.pipes and time.monotonic() < end:
            for key, _ in self.sel.select(min(0.04, max(0, end - time.monotonic()))):
                label = key.data
                chunk = os.read(key.fileobj.fileno(), 8192)
                if chunk:
                    self.buf[label] += chunk
                else:
                    self.sel.unregister(key.fileobj)
                    self.pipes.pop(label, None)

    def expect(self, needle, start=0, timeout=4.0, which="out"):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if needle in self.segment(which, start):
                return True
            self._pump(min(0.05, max(0.001, end - time.monotonic())))
        return needle in self.segment(which, start)

    def send(self, data):
        if isinstance(data, str):
            data = data.encode("utf-8")
        os.write(self.master, data)

    def wait_exit(self, timeout=5.0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            self._pump(min(0.05, max(0.001, end - time.monotonic())))
            if self.proc.poll() is not None and not self.pipes:
                break
        if self.proc.poll() is None:
            self.proc.kill()
        self.proc.wait(timeout=2)
        self._pump(0.1)
        return self.proc.returncode

    def close(self):
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait(timeout=2)
        for stream in list(self.pipes.values()):
            try:
                stream.close()
            except Exception:
                pass
        try:
            self.sel.close()
        except Exception:
            pass
        try:
            os.close(self.master)
        except OSError:
            pass

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()


class CombinedTty:
    """stdin, stdout and stderr are the same real pseudo-terminal."""

    def __init__(self, argv, cwd=ROOT):
        self.master, slave = pty.openpty()
        attrs = termios.tcgetattr(slave)
        attrs[3] &= ~termios.ECHO
        termios.tcsetattr(slave, termios.TCSANOW, attrs)
        self.proc = subprocess.Popen(
            [str(a) for a in argv],
            cwd=str(cwd),
            stdin=slave,
            stdout=slave,
            stderr=slave,
            close_fds=True,
        )
        os.close(slave)
        self.buf = bytearray()
        self.eof = False

    def _pump(self, duration):
        end = time.monotonic() + duration
        while not self.eof and time.monotonic() < end:
            r, _, _ = select.select([self.master], [], [],
                                    min(0.04, max(0, end - time.monotonic())))
            if r:
                try:
                    chunk = os.read(self.master, 8192)
                except OSError:
                    chunk = b""
                if chunk:
                    self.buf += chunk
                else:
                    self.eof = True

    def expect(self, needle, start=0, timeout=4.0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if needle in bytes(self.buf[start:]):
                return True
            self._pump(min(0.05, max(0.001, end - time.monotonic())))
        return needle in bytes(self.buf[start:])

    def mark(self):
        return len(self.buf)

    def normalized(self, start=0):
        return text(bytes(self.buf[start:]).replace(b"\r\n", b"\n"))

    def send(self, data):
        os.write(self.master, data.encode("utf-8") if isinstance(data, str) else data)

    def wait_exit(self, timeout=5):
        if self.proc.poll() is None:
            end = time.monotonic() + timeout
            while time.monotonic() < end and self.proc.poll() is None:
                self._pump(0.05)
            if self.proc.poll() is None:
                self.proc.kill()
        self.proc.wait(timeout=2)
        self._pump(0.1)
        return self.proc.returncode

    def close(self):
        if self.proc.poll() is None:
            self.proc.kill()
            self.proc.wait(timeout=2)
        try:
            os.close(self.master)
        except OSError:
            pass

    def __enter__(self):
        return self

    def __exit__(self, exc_type, exc, tb):
        self.close()


def test_cli_arguments():
    res = run_cli("--help")
    result_checks("argv --help", res, 0, out_has=("Gebruik:", "repl", "example N"),
                  out_lacks=("FAIL",), err_empty=True)

    res = run_cli("--version")
    result_checks("argv --version", res, 0, out_has=("Lattice C", "C11"),
                  err_empty=True)

    res = run_cli("examples")
    result_checks("argv examples", res, 0, out_has=("Ingebouwde voorbeelden",
                   "mini_sudoku.lat", "taalrondleiding.lat"), err_empty=True)

    res = run_cli("eval", "toon 20 + 22")
    result_checks("argv eval success", res, 0, out_has=("42\n",), err_empty=True)

    res = run_cli("eval", "toon 1\ntoon ontbreekt")
    result_checks("argv eval static error", res, 1, out_lacks=("1\n",),
                  err_has=("Lattice-fout [regel 2]: onbekende variabele 'ontbreekt'",))

    res = run_cli("eval")
    result_checks("argv eval missing source", res, 1, out_empty=True,
                  err_has=("precies één bronargument",))

    res = run_cli("eval", "toon 1", "extra")
    result_checks("argv eval extra argument", res, 1, out_empty=True,
                  err_has=("precies één bronargument",))

    with tempfile.TemporaryDirectory(prefix="lattice-c-int-") as td:
        tdp = Path(td)
        (tdp / "data.txt").write_text("hallo uit data", encoding="utf-8")
        (tdp / "prog.lat").write_text(
            'laat k = lees("data.txt")\ntoon "bestand=" + k\n', encoding="utf-8")
        res = run_cli("run", "prog.lat", cwd=tdp)
        result_checks("argv run relative file", res, 0,
                      out_has=("bestand=hallo uit data\n",), err_empty=True)

        (tdp / "nul.lat").write_bytes(b"toon 1\n\x00toon 2\n")
        res = run_cli("run", "nul.lat", cwd=tdp)
        result_checks("argv run source with NUL", res, 1, out_empty=True,
                      err_has=("NUL-teken",))

        (tdp / "badutf8.lat").write_bytes(b"toon \xff\n")
        res = run_cli("run", "badutf8.lat", cwd=tdp)
        result_checks("argv run invalid UTF-8", res, 1, out_empty=True,
                      err_has=("geen geldige UTF-8",))

        (tdp / "empty.lat").write_text("", encoding="utf-8")
        res = run_cli("run", "empty.lat", cwd=tdp)
        result_checks("argv run empty source", res, 0, out_empty=True, err_empty=True)

    res = run_cli("run", "示例/getallenpuzzel.lat")
    result_checks("argv run bundled example", res, 0,
                  out_has=("2 8 9\n", "oplossingen=28\n"), err_empty=True)

    res = run_cli("run", "示例/ontbreekt.lat")
    result_checks("argv run missing file", res, 1, out_empty=True,
                  err_has=("Lattice-fout: kan", "ontbreekt.lat"))

    res = run_cli("run")
    result_checks("argv run missing argument", res, 1, out_empty=True,
                  err_has=("precies één bestandspad",))
    res = run_cli("run", "a.lat", "b.lat")
    result_checks("argv run extra argument", res, 1, out_empty=True,
                  err_has=("precies één bestandspad",))

    res = run_cli("example", "3")
    result_checks("argv example 3", res, 0,
                  out_has=("1 2 3 4\n", "puzzels=1\n"), err_empty=True)
    res = run_cli("example", "0")
    result_checks("argv example out of range", res, 1, out_empty=True,
                  err_has=("kies een voorbeeld van 1 tot en met 5",))
    res = run_cli("example", "abc")
    result_checks("argv example non-number", res, 1, out_empty=True,
                  err_has=("kies een voorbeeld van 1 tot en met 5",))
    res = run_cli("example")
    result_checks("argv example missing number", res, 1, out_empty=True,
                  err_has=("nummer van 1 tot en met 5",))

    res = run_cli("bestaat-niet")
    result_checks("argv unknown command", res, 1, out_empty=True,
                  err_has=("onbekend commando 'bestaat-niet'", "Gebruik:"))


def test_non_tty_stdin():
    res = run_cli(data=b"toon 2 + 2")
    result_checks("stdin one program without final NL", res, 0,
                  out_has=("4\n",), err_empty=True)

    res = run_cli(data=b"")
    result_checks("stdin empty", res, 0, out_empty=True, err_empty=True)

    program = (b"stel totaal = 0\n"
               b"stel i = 0\n"
               b"zolang i < 4 {\n"
               b"  i = i + 1\n"
               b"  totaal = totaal + i\n"
               b"}\n"
               b"toon tekst(totaal)\n")
    res = run_cli(data=program)
    result_checks("stdin multi-line block", res, 0, out_has=("10\n",), err_empty=True)

    res = run_cli(data=b"toon 1\ntoon ontbreekt\n")
    result_checks("stdin static error", res, 1, out_empty=True,
                  err_has=("Lattice-fout [regel 2]: onbekende variabele 'ontbreekt'",))

    with tempfile.TemporaryDirectory(prefix="lattice-c-int-") as td:
        tdp = Path(td)
        (tdp / "data.txt").write_text("via stdin", encoding="utf-8")
        res = run_cli(data=b'toon lees("data.txt")', cwd=tdp)
        result_checks("stdin lees relative to cwd", res, 0,
                      out_has=("via stdin\n",), err_empty=True)

    res = run_cli(data=b"toon 1\n")
    result_checks("bare lattice-c never prints REPL banner on a pipe", res, 0,
                  out_has=("1\n",), out_lacks=("interactieve interpreter",), err_empty=True)


def test_piped_repl():
    script = (b"toon 1 + 2\n"
              b"\n"
              b".help\n"
              b".examples\n"
              b".example 1\n"
              b".clear\n"
              b"toon 9\n"
              b"\n"
              b".quit\n")
    res = run_cli("repl", data=script)
    result_checks("pipe repl: banner and prompts suppressed", res, 0,
                  out_has=("SYNTAX REFERENCE", "Ingebouwde voorbeelden", "2 8 9", "\n9\n"),
                  out_lacks=("interactieve interpreter", "lattice› "), err_empty=True)

    res = run_cli("repl", data=b"toon 6\n\n.quit")
    result_checks("pipe repl: .quit at EOF without newline", res, 0,
                  out_has=("6\n",), err_empty=True)

    res = run_cli("repl", data=b"toon 5 + 5\n.run\n.quit\n")
    result_checks("pipe repl: .run", res, 0, out_has=("10\n",), err_empty=True)

    res = run_cli("repl", data=b"toon 123\n.quit\n")
    result_checks("pipe repl: .quit discards pending code", res, 0,
                  out_lacks=("123",), err_empty=True)

    res = run_cli("repl", data=b"zolang waar {\n.run\n.clear\n.quit\n")
    result_checks("pipe repl: .run refuses open braces", res, 0,
                  out_empty=True, err_has=("open accolades",))

    res = run_cli("repl", data=b".totaal-onbekend\n.quit\n")
    result_checks("pipe repl: unknown dot command", res, 0, out_empty=True,
                  err_has=("onbekende REPL-opdracht", "gebruik .help"))

    res = run_cli("repl", data=b".example 99\n.quit\n")
    result_checks("pipe repl: invalid example number", res, 0, out_empty=True,
                  err_has=("kies een voorbeeld van 1 tot en met 5",))

    res = run_cli("repl", data=b"toon 7\n")
    result_checks("pipe repl: EOF flushes complete pending program", res, 0,
                  out_has=("7\n",), err_empty=True)

    res = run_cli("repl", data=b"zolang waar {\n")
    result_checks("pipe repl: EOF reports incomplete pending program", res, 0,
                  err_has=("niet-gesloten zolang-blok",))


def test_pty_repl():
    with PtySession([BIN]) as s:
        check("tty: bare lattice-c shows main prompt",
              s.expect(PROMPT, timeout=3), text(s.segment("out"))[:300])
        check("tty: REPL banner appears before the prompt",
              "interactieve interpreter" in text(s.segment("out")))

        m = s.mark()
        s.send("toon 1 + 2\n")
        check("tty: first code line stays pending with continuation prompt",
              s.expect(CONT, m), text(s.segment("out", m))[:300])
        check("tty: no result before the blank line",
              "3\n" not in text(s.segment("out", m)))

        m = s.mark()
        s.send("\n")
        check("tty: blank line submits and returns to main prompt",
              s.expect(PROMPT, m), text(s.segment("out", m))[:300])
        check("tty: submitted program produced 3",
              "3\n" in text(s.segment("out", m)))
        check("tty: successful submission wrote no stderr",
              s.segment("err") == b"", text(s.segment("err"))[:300])

        payload = ("stel totaal = 0\n"
                   "zolang totaal < 4 {\n"
                   "  totaal = totaal + 1\n"
                   "}\n"
                   "toon tekst(totaal)\n"
                   "\n")
        m = s.mark()
        s.send(payload)
        check("tty: whole multi-line block runs only after its blank line",
              s.expect(PROMPT, m, timeout=4), text(s.segment("out", m))[:400])
        check("tty: multi-line program produced 4",
              "4\n" in text(s.segment("out", m)))

        mout, merr = s.mark("out"), s.mark("err")
        s.send("toon totaal\n\n")
        check("tty: each submission starts a fresh program",
              s.expect(PROMPT, mout, timeout=3), text(s.segment("out", mout))[:300])
        check("tty: previous binding is gone", "onbekende variabele 'totaal'" in
              text(s.segment("err", merr)))

        m = s.mark()
        s.send(".help\n")
        check("tty: .help prints the reference and returns to prompt",
              s.expect(PROMPT, m, timeout=4) and
              "SYNTAX REFERENCE" in text(s.segment("out", m)))

        m = s.mark()
        s.send(".examples\n")
        check("tty: .examples lists embedded examples",
              s.expect(PROMPT, m) and "mini_sudoku.lat" in text(s.segment("out", m)))

        m = s.mark()
        s.send(".version\n")
        check("tty: .version prints version",
              s.expect(PROMPT, m) and "Lattice C 1.0.0" in text(s.segment("out", m)))

        m = s.mark()
        s.send(".example 1\n")
        check("tty: .example 1 runs the embedded model",
              s.expect(PROMPT, m, timeout=6) and
              "2 8 9" in text(s.segment("out", m)) and
              "oplossingen=28" in text(s.segment("out", m)))

        # A pending buffer protects against an accidental .example replacement.
        m = s.mark()
        s.send("toon 4 + 4\n")
        s.expect(CONT, m)
        mout, merr = s.mark("out"), s.mark("err")
        s.send(".example 1\n")
        check("tty: .example refuses while a submission is open",
              s.expect(CONT, mout) and "eerst de open inzending afronden" in
              text(s.segment("err", merr)))
        check("tty: refused .example did not execute anything",
              "oplossingen=" not in text(s.segment("out", mout)))
        m = s.mark()
        s.send(".clear\n")
        check("tty: .clear drops pending input and restores the main prompt",
              s.expect(PROMPT, m))
        check("tty: cleared pending code never ran", "\n8\n" not in
              text(s.segment("out", mout)))

        m = s.mark()
        s.send("toon 5 + 5\n")
        check("tty: line before .run is pending", s.expect(CONT, m))
        m = s.mark()
        s.send(".run\n")
        check("tty: .run executes a complete pending program immediately",
              s.expect(PROMPT, m) and "10\n" in text(s.segment("out", m)))

        m = s.mark()
        s.send("als waar {\n")
        s.expect(CONT, m)
        mout, merr = s.mark("out"), s.mark("err")
        s.send(".run\n")
        check("tty: .run rejects open braces and waits",
              s.expect(CONT, mout) and "open accolades" in text(s.segment("err", merr)))
        m = s.mark()
        s.send(".clear\n")
        s.expect(PROMPT, m)

        m = s.mark()
        merr = s.mark("err")
        s.send(".quit\n")
        rc = s.wait_exit()
        check("tty: .quit exits 0", rc == 0, "rc=%r" % rc)
        check("tty: .quit emits no error", s.segment("err", merr) == b"",
              text(s.segment("err", merr))[:300])

    with PtySession([BIN]) as s:
        check("tty: pending complete .quit session prompt", s.expect(PROMPT))
        m = s.mark()
        s.send("toon 77\n")
        check("tty: .quit test buffer entered", s.expect(CONT, m))
        mout, merr = s.mark("out"), s.mark("err")
        s.send(".quit\n")
        rc = s.wait_exit()
        check("tty: .quit with pending complete code exits 0", rc == 0)
        check("tty: .quit discards pending complete code",
              "77" not in text(s.segment("out", mout)),
              text(s.segment("out", mout))[:200])
        check("tty: discarding with .quit emits no error",
              s.segment("err", merr) == b"", text(s.segment("err", merr))[:300])

    with PtySession([BIN]) as s:
        check("tty: incomplete quit session prompt", s.expect(PROMPT))
        s.send("zolang waar {\n")
        check("tty: incomplete pending prompt", s.expect(CONT))
        merr = s.mark("err")
        s.send(".quit\n")
        rc = s.wait_exit()
        check("tty: .quit with incomplete code exits 0", rc == 0)
        check("tty: .quit with incomplete code emits no error",
              s.segment("err", merr) == b"", text(s.segment("err", merr))[:300])

    with PtySession([BIN]) as s:
        check("tty: EOF complete test starts", s.expect(PROMPT))
        s.send("toon 6 * 7\n")
        check("tty: EOF complete test is pending", s.expect(CONT))
        m = s.mark()
        s.send(b"\x04")
        rc = s.wait_exit()
        check("tty: EOF exits 0 after pending complete program", rc == 0)
        check("tty: EOF flushes complete pending code",
              "42\n" in text(s.segment("out", m)), text(s.segment("out", m))[:200])
        check("tty: EOF flush emits no error", s.segment("err") == b"",
              text(s.segment("err"))[:300])

    with PtySession([BIN]) as s:
        check("tty: EOF incomplete test starts", s.expect(PROMPT))
        s.send("zolang waar {\n")
        check("tty: EOF incomplete test is pending", s.expect(CONT))
        m = s.mark("err")
        s.send(b"\x04")
        rc = s.wait_exit()
        check("tty: EOF with incomplete code exits 0", rc == 0)
        check("tty: EOF incomplete code reports syntax error",
              "niet-gesloten zolang-blok" in text(s.segment("err", m)))

    with PtySession([BIN]) as s:
        check("tty: empty EOF prompt", s.expect(PROMPT))
        m = s.mark("out")
        s.send(b"\x04")
        rc = s.wait_exit()
        check("tty: empty EOF exits 0", rc == 0)
        check("tty: empty EOF prints no extra output", s.segment("out", m) == b"",
              text(s.segment("out", m))[:200])
        check("tty: empty EOF emits no error", s.segment("err") == b"")

    with PtySession([BIN, "repl"]) as s:
        check("tty: explicit 'repl' command shows prompt", s.expect(PROMPT))
        m = s.mark()
        s.send("toon 7\n\n.quit\n")
        rc = s.wait_exit()
        check("tty: explicit 'repl' command exits 0", rc == 0)
        check("tty: explicit 'repl' runs a submitted program",
              "7\n" in text(s.segment("out", m)))


def test_combined_tty():
    """stdout/stderr both TTY: the interactive status line becomes visible."""
    with CombinedTty([BIN]) as s:
        check("pty(all): initial prompt", s.expect(PROMPT, timeout=3))
        m = s.mark()
        s.send("toon 2 + 2\n")
        check("pty(all): continuation prompt", s.expect(CONT, m))
        m = s.mark()
        s.send("\n")
        check("pty(all): after blank prompt", s.expect(PROMPT, m))
        whole = s.normalized()
        check("pty(all): result and interactive status are on the terminal",
              "4\n" in whole and
              "[klaar · 0 oplossingen · 0 toewijzingen]" in whole, whole)

        m = s.mark()
        s.send("toon onbekend\n\n")
        check("pty(all): error returns to prompt", s.expect(PROMPT, m),
              s.normalized(m)[:300])
        seg = s.normalized(m)
        check("pty(all): language error is visible on the terminal",
              "Lattice-fout [regel 1]: onbekende variabele 'onbekend'" in seg)
        s.send(".quit\n")
        rc = s.wait_exit()
        check("pty(all): .quit exits 0", rc == 0)


def test_ctrl_c():
    """pty.fork gives the child a controlling terminal, so ^C sends SIGINT."""
    sys.stdout.flush()
    pid, fd = pty.fork()
    if pid == 0:
        os.chdir(str(ROOT))
        os.execv(str(BIN), [str(BIN)])
    else:
        attrs = termios.tcgetattr(fd)
        attrs[3] &= ~termios.ECHO
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        data = bytearray()
        deadline = time.monotonic() + 4
        while PROMPT not in bytes(data) and time.monotonic() < deadline:
            r, _, _ = select.select([fd], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(fd, 4096)
                except OSError:
                    chunk = b""
                if chunk:
                    data += chunk
        check("tty Ctrl-C: child starts at the prompt", PROMPT in bytes(data),
              bytes(data)[:200])
        os.write(fd, b"toon 1 + 2\n")
        mark = len(data)
        deadline = time.monotonic() + 3
        while CONT not in bytes(data[mark:]) and time.monotonic() < deadline:
            r, _, _ = select.select([fd], [], [], 0.05)
            if r:
                try:
                    chunk = os.read(fd, 4096)
                except OSError:
                    chunk = b""
                data += chunk
                if not chunk:
                    break
        check("tty Ctrl-C: pending line shows continuation prompt",
              CONT in bytes(data[mark:]), bytes(data[mark:])[:200])
        os.write(fd, b"\x03")
        waited_pid = 0
        status = 0
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            waited_pid, status = os.waitpid(pid, os.WNOHANG)
            if waited_pid:
                break
            time.sleep(0.05)
        if not waited_pid:
            os.kill(pid, signal.SIGKILL)
            _, status = os.waitpid(pid, 0)
        check("tty Ctrl-C: terminates the REPL immediately by SIGINT",
              waited_pid == pid and os.WIFSIGNALED(status) and
              os.WTERMSIG(status) == signal.SIGINT,
              "pid=%r status=%r" % (waited_pid, status))
        try:
            os.close(fd)
        except OSError:
            pass


def test_native_drive():
    """Type into the real NSTextView through its input-system method."""
    with tempfile.TemporaryDirectory(prefix="lattice-c-drive-") as td:
        png = Path(td) / "window.png"
        env = os.environ.copy()
        env.pop("LATTICE_C_SMOKE", None)
        res = subprocess.run(
            [str(APP_BIN), "--drive", str(png)],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env, timeout=25)
        expected = ("initial=ok input=ok run=ok status=ok color=ok snapshot=ok "
                    "bad-input=ok error-output=ok error-status=ok red=ok")
        result_checks("native drive: input method + buttons + status/color",
                      res, 0, out_has=(expected,), out_lacks=("fail",),
                      err_empty=True)
        check("native drive: view snapshot file exists", png.exists())
        data = png.read_bytes() if png.exists() else b""
        width = height = 0
        if len(data) >= 24 and data[:8] == b"\x89PNG\r\n\x1a\n":
            width, height = struct.unpack(">II", data[16:24])
        check("native drive: snapshot is a valid PNG with window dimensions",
              width >= 1000 and height >= 700, "width=%r height=%r bytes=%r" %
              (width, height, len(data)))


def test_app():
    check("app: bundle executable exists", APP_BIN.exists())
    env = os.environ.copy()
    env["LATTICE_C_SMOKE"] = "1"
    res = subprocess.run([str(APP_BIN)], env=env, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, timeout=20)
    result_checks("app: native button smoke via environment", res, 0,
                  out_has=("default=ok run=ok next=ok help=ok clear=ok",),
                  err_empty=True)

    res = subprocess.run([str(APP_BIN), "--smoke"], stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, timeout=20)
    result_checks("app: native button smoke via argv", res, 0,
                  out_has=("default=ok run=ok next=ok help=ok clear=ok",),
                  err_empty=True)

    if os.environ.get("LATTICE_NO_LAUNCHSERVICES"):
        print("SKIP  app: LaunchServices launch (disabled by environment)")
        return

    # LaunchServices is what Finder uses for a double click.  Start the normal
    # interactive app (not smoke mode), verify its native process is alive,
    # then stop that exact new pid.  No UI scripting or screenshot is used.
    before = subprocess.run(["pgrep", "-f", str(APP_BIN)], stdout=subprocess.PIPE,
                            stderr=subprocess.DEVNULL).stdout.split()
    opened = subprocess.run(["open", "-n", "-g", str(APP)],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    check("app: LaunchServices accepts the bundle", opened.returncode == 0,
          text(opened.stderr)[:300])
    found = []
    for _ in range(25):
        time.sleep(0.2)
        pgs = subprocess.run(["pgrep", "-f", str(APP_BIN)], stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL).stdout.split()
        found = [p for p in pgs if p not in before]
        if found:
            break
    check("app: LaunchServices launch leaves a live native process", bool(found),
          "pgrep after open: %r" % found)
    for p in found:
        try:
            os.kill(int(p), signal.SIGTERM)
        except ProcessLookupError:
            pass
    time.sleep(0.4)
    for p in found:
        try:
            os.kill(int(p), 0)
        except ProcessLookupError:
            pass
        else:
            try:
                os.kill(int(p), signal.SIGKILL)
            except ProcessLookupError:
                pass


def main():
    if not BIN.exists():
        print("missing %s; run make in the C interpreter folder first" % BIN)
        return 2
    if not sys.platform.startswith("darwin"):
        print("note: native-app tests expect macOS; continuing CLI/TTY tests")

    print("== argv / file / non-TTY commands ==")
    test_cli_arguments()
    print("== non-TTY stdin ==")
    test_non_tty_stdin()
    print("== piped REPL ==")
    test_piped_repl()
    print("== real pseudo-terminal REPL ==")
    test_pty_repl()
    print("== combined pseudo-terminal ==")
    test_combined_tty()
    print("== pseudo-terminal Ctrl-C interrupt ==")
    test_ctrl_c()
    print("== native editor input and view snapshot ==")
    test_native_drive()
    print("== native app buttons and LaunchServices ==")
    test_app()

    print("----")
    print("%d passed, %d failed" % (PASS, FAIL))
    return 0 if FAIL == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

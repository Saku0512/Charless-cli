"""Exercise the actual debugger via its line protocol (including live control)."""
import os
from pathlib import Path
import queue
import random
import subprocess
import sys
import tempfile
import threading
import unittest

CLI = Path(sys.argv.pop(1)).resolve()


class Session:
    def __init__(self, case, source, stdout=subprocess.PIPE, stdin=subprocess.PIPE, **kwargs):
        self.p = subprocess.Popen([str(CLI), "74", str(source)], stdin=stdin,
                                  stdout=stdout, stderr=subprocess.PIPE, **kwargs)
        self.lines = queue.Queue()
        self.thread = threading.Thread(target=self.read, daemon=True)
        self.thread.start()
        case.addCleanup(self.close)

    def read(self):
        for line in self.p.stderr:
            self.lines.put(line.rstrip(b"\r\n").decode("ascii", errors="replace"))
        self.lines.put(None)

    def close(self):
        if self.p.poll() is None:
            self.p.kill()
        self.p.wait(timeout=5)
        self.thread.join(timeout=5)
        for stream in (self.p.stdin, self.p.stdout, self.p.stderr):
            if stream:
                stream.close()

    def expect(self, want):
        got = self.lines.get(timeout=10)
        if got != want:
            raise AssertionError(f"expected {want!r}, got {got!r}")

    def send(self, cmd):
        self.p.stdin.write(cmd.encode("ascii") + b"\n")
        self.p.stdin.flush()

    def cmd(self, cmd, want):
        self.send(cmd)
        self.expect(want)

    def quit(self, status=0, out=b""):
        self.send("quit")
        self.p.stdin.close()
        self.assert_exit(status, out)

    def assert_exit(self, status, out):
        if self.p.wait(timeout=10) != status:
            raise AssertionError(f"unexpected exit status {self.p.returncode}")
        if self.p.stdout and self.p.stdout.read() != out:
            raise AssertionError(f"unexpected program output (expected {out!r})")
        self.expect(None)


class Trace(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.source = Path(tmp.name) / "74.63"

    def session(self, source, **kwargs):
        self.source.write_bytes(source)
        return Session(self, self.source, **kwargs)

    def test_step_exact_integer_and_restart(self):
        s = self.session(b"5002009909007199254740993200 510200990255200 511200990255200 020200 000")
        s.expect("74 stop start 1 500")
        s.cmd("step", "74 stop step 30 510")
        s.cmd("stack", "74 depth 1")
        s.expect("74 stack 0 9007199254740993")
        s.expect("74 end")
        s.cmd("step", "74 stop step 46 511")
        s.cmd("vars 255 1", "74 var 255 9007199254740993")
        s.expect("74 end")
        s.cmd("continue", "74 stop halt 69 000")
        s.cmd("restart", "74 stop start 1 500")
        s.cmd("vars 255 1", "74 var 255 0")
        s.expect("74 end")
        s.quit(out=b"9007199254740993\n")

    def test_breakpoint_reentry_and_pause_loop(self):
        s = self.session(b"7002009900200")
        s.expect("74 stop start 1 700")
        s.cmd("break 1", "74 ok break")
        for _ in range(2):
            s.cmd("continue", "74 stop break 1 700")
        s.cmd("delete 1", "74 ok delete")
        s.send("continue")
        s.cmd("pause", "74 stop pause 1 700")
        s.quit()

    def test_input_wait_pause_resume_and_eof(self):
        s = self.session(b"101200 020200 101200 020200")
        s.expect("74 stop start 1 101")
        s.cmd("continue", "74 stop input 1 101")
        s.cmd("input 2d31", "74 ok input")
        s.cmd("pause", "74 stop pause 1 101")
        s.cmd("continue", "74 stop input 1 101")
        s.cmd("input 322033", "74 ok input")
        s.expect("74 stop input 15 101")
        s.cmd("eof", "74 ok eof")
        s.expect("74 stop eof 28 000")
        s.quit(out=b"-12\n3\n")

    def test_error_inspection_and_exit_code(self):
        s = self.session(b"5002009907200 5002009900200 603200")
        s.expect("74 stop start 1 500")
        s.cmd("continue", "74 stop error 29 603")
        s.expect("660360329")
        s.cmd("stack 0 2", "74 depth 2")
        s.expect("74 stack 0 0")
        s.expect("74 stack 1 7")
        s.expect("74 end")
        s.quit(status=1)

    def test_byte_offsets_comments_and_boundaries(self):
        # CR within a line comment is not a LF. CR between instructions IS
        # whitespace. The offsets count UTF-8 bytes, not Unicode characters.
        source = "900200日本語\rstill comment\n5002009907200\r\n210200 000".encode()
        a = source.index(b"500200") + 1
        b = source.index(b"210200") + 1
        c = source.index(b"000", b + 5) + 1
        s = self.session(source)
        s.expect(f"74 stop start {a} 500")
        for pos in (1, 7, a+1, a+6, b-1, len(source)+1):
            s.cmd(f"break {pos}", "47000000")
        s.cmd(f"break {b}", "74 ok break")
        s.cmd("continue", f"74 stop break {b} 210")
        s.cmd("continue", f"74 stop halt {c} 000")
        s.quit(out=b"\n")

    def test_heap_snapshot_free_reallocate_and_restart(self):
        src = b"5002009902200 520200 5102009900200 5112009900200 50020099065200 523200 5112009900200 521200 5002009901200 520200 000"
        s = self.session(src)
        s.expect("74 stop start 1 500")
        free = src.index(b"521200")+1
        halt = src.index(b"000", src.index(b"520200", free))+1
        s.cmd(f"break {free}", "74 ok break")
        s.cmd("continue", f"74 stop break {free} 521")
        s.cmd("heap", "74 block 0 4294967296 2")
        s.expect("74 end")
        s.cmd("cell 4294967296 2", "74 cell 4294967296 65")
        s.expect("74 cell 4294967297 0")
        s.expect("74 end")
        s.cmd("cell 4294967297 2", "52010000")
        s.cmd("continue", f"74 stop halt {halt} 000")
        s.cmd("heap", "74 block 0 8589934592 1")
        s.expect("74 end")
        s.cmd("cell 4294967296 1", "52010000")
        s.cmd("restart", "74 stop start 1 500")
        s.cmd("heap", "74 end")
        s.quit()

    def test_realloc_preserves_values_invalidates_previous_id(self):
        src = (Path(__file__).resolve().parent / "003.63").read_bytes()
        s = self.session(src)
        s.expect("74 stop start 1 500")
        after_realloc = src.index(b"510200", src.index(b"522200")) + 1
        s.cmd(f"break {after_realloc}", "74 ok break")
        s.cmd("continue", f"74 stop break {after_realloc} 510")
        s.cmd("heap", "74 block 0 8589934592 3")
        s.expect("74 end")
        s.cmd("cell 4294967296 1", "52010000")
        s.cmd("cell 8589934592 3", "74 cell 8589934592 0")
        s.expect("74 cell 8589934593 42")
        s.expect("74 cell 8589934594 0")
        s.expect("74 end")
        s.cmd("continue", f"74 stop eof {len(src)+1} 000")
        s.cmd("heap", "74 end")
        s.cmd("cell 8589934592 1", "52010000")
        s.quit(out=b"42\n")

    def test_forward_and_backward_branches_and_break_retention(self):
        # JZ consumes zero and jumps forward, skipping an output; JUMP loops
        # back to the first instruction, then hits the target again.
        initial = b"5002009900200"
        conditional = b"701200990034200"
        skip = b"210200"
        self.assertEqual(len(initial + conditional + skip), 34)
        src = initial + conditional + skip + b"7002009900200"
        s = self.session(src)
        s.expect("74 stop start 1 500")
        s.cmd("break 35", "74 ok break")
        s.cmd("continue", "74 stop break 35 700")
        s.cmd("status", "74 status 35 700 0")
        s.cmd("continue", "74 stop break 35 700")
        s.cmd("restart", "74 stop start 1 500")
        s.cmd("continue", "74 stop break 35 700")
        s.quit()

    def test_empty_source_and_fragmented_crlf_control(self):
        for source in (b"", "901200日本語901200\r\n".encode()):
            with self.subTest(source=source):
                pos = len(source)+1
                s = self.session(source)
                s.expect(f"74 stop start {pos} 000")
                s.p.stdin.write(b"sta")
                s.p.stdin.flush()
                s.p.stdin.write(b"tus\r\n")
                s.p.stdin.flush()
                s.expect(f"74 status {pos} 000 0")
                s.cmd("step", f"74 stop eof {pos} 000")
                s.p.stdin.write(b"quit")
                s.p.stdin.close()
                s.assert_exit(0, b"")

    def test_large_integer_and_paged_stack(self):
        big = b"9" * 1200
        source = b"101200 " + b"5002009907200 " * 300 + b"000"
        s = self.session(source)
        s.expect("74 stop start 1 101")
        s.cmd("input " + (b"-" + big + b" ").hex(), "74 ok input")
        s.cmd("continue", f"74 stop halt {len(source)-2} 000")
        s.cmd("stack 299 2", "74 depth 301")
        s.expect("74 stack 299 7")
        s.expect("74 stack 300 -" + big.decode())
        s.expect("74 end")
        for invalid in ("stack 0 257", "stack 18446744073709551615 2",
                        "vars 256 1", "vars 255 2", "heap -1 1",
                        "cell 0 1", "continue", "step", "input 00"):
            s.send(invalid)
            line = s.lines.get(timeout=5)
            self.assertRegex(line, r"^[0-9]{8,}$")
        s.quit()

    def test_output_and_diagnostic_match_direct_vm(self):
        cases = [
            (b"100200 040200 102200 030200 101200 020200", b"10 265266 3"),
            (b"100200 040200 102200 030200 101200 020200", b"3255 265266 -9223372036854775809"),
            (b"101200 020200", b"12x "),
            (b"102200", b"265\x00 "),
            (b"101200", b""),
            (b"5002009907200 5002009900200 603200", b""),
            (b"5002009901200 520200 5102009900200 5112009900200 521200 5112009900200 524200", b""),
        ]
        for code, data in cases:
            with self.subTest(code=code, data=data):
                self.source.write_bytes(code)
                direct = subprocess.run([str(CLI), "72", str(self.source)], input=data,
                                        capture_output=True, timeout=5)
                if data == b"10 265266 3":
                    self.assertEqual((direct.returncode, direct.stdout), (0, b"\x00AB\n3\n"))
                elif data == b"3255 265266 -9223372036854775809":
                    self.assertEqual((direct.returncode, direct.stdout),
                                     (0, b"\xffAB\n-9223372036854775809\n"))
                s = self.session(code)
                s.expect(f"74 stop start 1 {code[:3].decode()}")
                if data:
                    s.cmd("input " + data.hex(), "74 ok input")
                s.cmd("eof", "74 ok eof")
                s.send("continue")
                result = s.lines.get(timeout=5)
                if direct.returncode:
                    self.assertTrue(result.startswith("74 stop error "), result)
                    s.expect(direct.stderr.rstrip().decode())
                else:
                    self.assertEqual(result, f"74 stop eof {len(code)+1} 000")
                s.quit(direct.returncode, direct.stdout)

    def test_seeded_state_oracle_across_trace_direct_and_repl(self):
        # Independent Python model: test *values* and position after every
        # instruction, not just agreement between paths sharing the C VM.
        # Restrict literal digits so the source cannot contain its own 200
        # delimiter. Signed values arise naturally through subtraction.
        for seed in range(4):
            rng = random.Random(0x633800 + seed)
            instructions, states, output = [], [], []
            stack, variables = [], [0] * 4

            def record(code):
                instructions.append(code.encode("ascii"))
                states.append((stack[:], variables[:]))

            for _ in range(36):
                choices = ["push", "load"]
                if stack:
                    choices += ["print", "store"]
                if len(stack) >= 2:
                    choices += ["add", "sub", "mul"]
                    if stack[-1] != 0:
                        choices += ["div", "mod"]
                op = rng.choice(choices)
                if op == "push":
                    value = int("".join(rng.choice("013456789")
                                        for _ in range(rng.randint(1, 40))))
                    stack.append(value)
                    record(f"500200990{value}200")
                elif op == "load":
                    index = rng.randrange(len(variables))
                    stack.append(variables[index])
                    record(f"511200990{index}200")
                elif op == "store":
                    index = rng.randrange(len(variables))
                    variables[index] = stack.pop()
                    record(f"510200990{index}200")
                elif op == "print":
                    output.append(f"{stack.pop()}\n".encode("ascii"))
                    record("020200")
                else:
                    b, a = stack.pop(), stack.pop()
                    if op in ("div", "mod"):
                        q = (abs(a) // abs(b)) * (-1 if (a < 0) != (b < 0) else 1)
                        value = q if op == "div" else a - q * b
                    else:
                        value = {"add": a + b, "sub": a - b, "mul": a * b}[op]
                    stack.append(value)
                    record({"add": "600200", "sub": "601200", "mul": "602200",
                            "div": "603200", "mod": "604200"}[op])

            while stack:
                output.append(f"{stack.pop()}\n".encode("ascii"))
                record("020200")

            code = b" \r\n".join(instructions)
            expected = b"".join(output)
            with self.subTest(seed=seed):
                session = self.session(code)
                session.expect(f"74 stop start 1 {instructions[0][:3].decode()}")
                pos = 1
                for i, (values, stored) in enumerate(states):
                    pos += len(instructions[i])
                    if i + 1 < len(instructions):
                        pos += 3
                        opcode = instructions[i + 1][:3].decode()
                    else:
                        opcode = "000"
                    session.cmd("step", f"74 stop step {pos} {opcode}")
                    session.cmd("stack 0 256", f"74 depth {len(values)}")
                    for j, value in enumerate(reversed(values)):
                        session.expect(f"74 stack {j} {value}")
                    session.expect("74 end")
                    session.cmd("vars 0 4", f"74 var 0 {stored[0]}")
                    for j in range(1, len(stored)):
                        session.expect(f"74 var {j} {stored[j]}")
                    session.expect("74 end")
                session.cmd("step", f"74 stop eof {len(code)+1} 000")
                session.quit(out=expected)

                direct = subprocess.run([str(CLI), "72", str(self.source)],
                                        input=b"", capture_output=True, timeout=5)
                self.assertEqual((direct.returncode, direct.stdout, direct.stderr),
                                 (0, expected, b""))
                repl = subprocess.run([str(CLI), "69"], input=b"\n".join(instructions) + b"\n",
                                      capture_output=True, timeout=5)
                self.assertEqual((repl.returncode, repl.stdout, repl.stderr),
                                 (0, expected, b""))

    def test_invalid_commands_and_control_eof(self):
        s = self.session(b"101200")
        s.expect("74 stop start 1 101")
        for cmd in ("", "input 0", "input gg", "step extra", "break -1", "input 0x10",
                    "step\x00quit", "x" * 4095):
            s.cmd(cmd, "10050000")
        s.cmd("step", "74 stop input 1 101")
        s.p.stdin.close()
        s.assert_exit(0, b"")

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_quoted_lf_cannot_split_a_truncated_control_record(self):
        import pty
        import termios

        master, slave = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        attrs = termios.tcgetattr(slave)
        attrs[3] &= ~termios.ECHO
        termios.tcsetattr(slave, termios.TCSANOW, attrs)
        s = self.session(b"101200020200", stdin=slave)
        s.expect("74 stop start 1 101")
        os.write(master, b"status".ljust(4093) + b"\n")
        s.expect("74 status 1 101 0")
        os.write(master, b"status".ljust(4094) + b"\n")
        s.expect("61030004095")
        # No prefix or truncated suffix may append program input.
        os.write(master, b"input 31\x16\ninput " + b"32" * 2500 +
                 b"\ninput 343220\ncontinue\n")
        s.expect("61030004095")
        s.expect("74 ok input")
        s.expect("74 stop eof 13 000")
        os.write(master, b"quit\n")
        s.assert_exit(0, b"42\n")

    def test_quit_while_waiting_or_running(self):
        for src in (b"101200", b"7002009900200"):
            s = self.session(src)
            s.expect(f"74 stop start 1 {src[:3].decode()}")
            s.send("continue")
            if src[:3] == b"101":
                s.expect("74 stop input 1 101")
            s.quit()

    def test_output_failure_retains_operand(self):
        sink = self.source.with_suffix(".out")
        sink.write_bytes(b"unchanged")
        with sink.open("rb") as output:
            s = self.session(b"5002009907200 020200", stdout=output)
            s.expect("74 stop start 1 500")
            s.cmd("continue", "74 stop error 15 020")
            s.expect("20050000")
            s.cmd("stack", "74 depth 1")
            s.expect("74 stack 0 7")
            s.expect("74 end")
            s.quit(1)
        self.assertEqual(sink.read_bytes(), b"unchanged")

    def test_source_not_written_to_by_either_stream(self):
        original = b"210200"
        self.source.write_bytes(original)
        for stream in ("stdout", "stderr"):
            with self.source.open("ab") as sink:
                p = subprocess.run([str(CLI), "74", str(self.source)],
                    input=b"continue\n", timeout=5,
                    **{stream: sink, ("stderr" if stream == "stdout" else "stdout"): subprocess.PIPE})
                self.assertEqual(p.returncode, 1)
            self.assertEqual(self.source.read_bytes(), original)

    def test_large_heap_range_fetches_only_selected_cells(self):
        src = b"50020099010000200 520200 000"
        s = self.session(src)
        s.expect("74 stop start 1 500")
        s.cmd("continue", f"74 stop halt {len(src)-2} 000")
        s.cmd("heap 0 1", "74 block 0 4294967296 10000")
        s.expect("74 end")
        s.cmd("cell 4294977294 2", "74 cell 4294977294 0")
        s.expect("74 cell 4294977295 0")
        s.expect("74 end")
        s.cmd("cell 4294977295 2", "52010000")
        s.quit()

    @unittest.skipIf(os.name == "nt", "Closed POSIX descriptors use preexec_fn")
    def test_closed_standard_descriptors(self):
        self.source.write_bytes(b"5002009907200 020200")
        s = Session(self, self.source, preexec_fn=lambda: os.close(1))
        s.expect("74 stop start 1 500")
        s.cmd("continue", "74 stop error 15 020")
        s.expect("20050000")
        s.quit(1)
        for fd in (0, 2):
            p = subprocess.run([str(CLI), "74", str(self.source)], capture_output=True,
                               preexec_fn=lambda: os.close(fd), timeout=5)
            self.assertEqual((p.returncode, p.stdout), (1, b""))
            if fd == 0:
                self.assertEqual(p.stderr, b"74 stop start 1 500\n20040000\n")
            else:
                self.assertEqual(p.stderr, b"")

    @unittest.skipIf(os.name == "nt", "FIFO is POSIX-specific")
    def test_nonregular_source_rejected_without_wait(self):
        os.mkfifo(self.source)
        p = subprocess.run([str(CLI), "74", str(self.source)], capture_output=True, timeout=5)
        self.assertEqual((p.returncode, p.stderr.rstrip()), (1, b"20040000"))

    @unittest.skipIf(os.name == "nt", "PTY is POSIX-specific")
    def test_terminal_pause_and_resume(self):
        import pty
        master, slave = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        self.source.write_bytes(b"101200 020200")
        s = Session(self, self.source, stdin=slave)
        s.expect("74 stop start 1 101")
        os.write(master, b"continue\n")
        s.expect("74 stop input 1 101")
        os.write(master, b"pause\n")
        s.expect("74 stop pause 1 101")
        os.write(master, b"input 34320a\n")
        s.expect("74 ok input")
        os.write(master, b"continue\n")
        s.expect("74 stop eof 14 000")
        os.write(master, b"quit\n")
        s.assert_exit(0, b"42\n")

    def test_control_file_cannot_alias_output(self):
        self.source.write_bytes(b"210200000")
        control = self.source.parent / "control"
        alias = self.source.parent / "alias"
        for stream in ("stdout", "stderr"):
            for hardlink in (True, False):
                with self.subTest(stream=stream, hardlink=hardlink):
                    original = b"continue\nquit\n" if stream == "stdout" else b"garbage\n"
                    control.write_bytes(original)
                    if hardlink:
                        os.link(control, alias)
                    try:
                        with control.open("rb") as inp, (alias if hardlink else control).open("ab") as out:
                            options = {"stdout": subprocess.PIPE, "stderr": subprocess.PIPE, stream: out}
                            if os.name == "posix":
                                import resource
                                def limit():
                                    resource.setrlimit(resource.RLIMIT_FSIZE, (4096, 4096))
                                options["preexec_fn"] = limit
                            p = subprocess.run([str(CLI), "74", str(self.source)], stdin=inp,
                                               timeout=3, **options)
                        self.assertEqual(p.returncode, 1)
                        self.assertEqual(control.read_bytes(), original)
                        self.assertEqual(self.source.read_bytes(), b"210200000")
                    finally:
                        if hardlink:
                            alias.unlink()

    @unittest.skipUnless(os.name == "posix", "POSIX debug-frame byte budget")
    def test_never_append_partial_frame_at_file_size_limit(self):
        import resource
        self.source.write_bytes(b"000")
        sink = self.source.parent / "debug"
        initial = b"old"
        start = b"74 stop start 1 000\n"
        for budget in (len(initial) + 1, len(initial) + len(start) + 2):
            with self.subTest(budget=budget):
                sink.write_bytes(initial)
                def limit():
                    resource.setrlimit(resource.RLIMIT_FSIZE, (budget, budget))
                with sink.open("ab") as err:
                    p = subprocess.run([str(CLI), "74", str(self.source)], input=b"status\nquit\n",
                                       stdout=subprocess.PIPE, stderr=err, timeout=5, preexec_fn=limit)
                self.assertEqual((p.returncode, p.stdout), (1, b""))
                expected = initial + (start if budget >= len(initial) + len(start) else b"")
                self.assertEqual(sink.read_bytes(), expected)

    def test_frames_respect_independent_lock(self):
        self.source.write_bytes(b"000")
        sink = self.source.parent / "debug"
        sink.write_bytes(b"old")
        with sink.open("r+b") as holder, sink.open("ab") as err:
            if os.name == "nt":
                import msvcrt
                msvcrt.locking(holder.fileno(), msvcrt.LK_NBLCK, 1)
                unlock = lambda: msvcrt.locking(holder.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                import fcntl
                fcntl.lockf(holder, fcntl.LOCK_EX | fcntl.LOCK_NB)
                unlock = lambda: fcntl.lockf(holder, fcntl.LOCK_UN)
            try:
                p = subprocess.run([str(CLI), "74", str(self.source)], input=b"quit\n",
                                   stdout=subprocess.PIPE, stderr=err, timeout=5)
                self.assertEqual((p.returncode, p.stdout), (1, b""))
            finally:
                unlock()
        self.assertEqual(sink.read_bytes(), b"old")

    def test_arguments_and_invalid_source(self):
        self.source.write_bytes(b"bad")
        for args, error in [(("74",), b"10010000"), (("74", self.source, "x"), b"10020000"),
                            (("74", self.source), b"30010001")]:
            with self.subTest(args=args):
                p = subprocess.run([str(CLI), *map(str, args)], capture_output=True, timeout=5)
                self.assertEqual(p.stdout, b"")
                self.assertEqual((p.returncode, p.stderr.rstrip()), (1, error))


if __name__ == "__main__":
    unittest.main()

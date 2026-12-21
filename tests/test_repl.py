"""End-to-end tests for 63 69. Run against both builds and installed CLIs."""
from contextlib import contextmanager
import os
import select
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import unittest

CLI = str(Path(sys.argv.pop(1)).resolve())
PROBE = None
if sys.argv[1:2] == ["--interrupt-cli"]:
    sys.argv.pop(1)
    PROBE = str(Path(sys.argv.pop(1)).resolve())
WINDOWS_CONSOLE = sys.argv[1:2] == ["--windows-console"]
if WINDOWS_CONSOLE:
    sys.argv.pop(1)
ONE = b"5002009901200"
ZERO = b"5002009900200"
PRINT = b"020200"
SAVE = b"5102009901200"
LOAD = b"5112009901200"
LOOP = b"7002009900200"
RESET = b"63"
VALUE = b"50020099042200"
ADDR = b"5002009904294967296200"


class Repl(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.cwd = Path(tmp.name)
        self.terminal_slaves = {}

    def session(self, lines, out=b"", err=b"", *, ending=b"\n", final=True):
        data = ending.join(lines) + (ending if final else b"")
        p = subprocess.run([CLI, "69"], input=data, capture_output=True,
                           cwd=self.cwd, timeout=15)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout, out)
        self.assertEqual(p.stderr.replace(b"\r\n", b"\n"), err)
        self.assertEqual(list(self.cwd.iterdir()), [])

    def test_issue_example_and_no_replay(self):
        self.session([ONE, ONE, b"600200020200", b"210200", b"000", b""], b"2\n\n")

    def test_variable_and_big_integer_survive_program_release(self):
        n = b"9" * 20000
        self.session([b"500200990" + n + b"200", SAVE, LOAD, PRINT, LOAD + PRINT],
                     (n + b"\n") * 2, ending=b"\r\n", final=False)

    def test_heap_lifetime_and_failed_access(self):
        self.session([ONE + b"520200", SAVE, LOAD + VALUE + b"523200",
                      LOAD + b"524200" + PRINT, LOAD + b"521200", LOAD + b"524200",
                      PRINT], b"42\n4294967296\n", b"520352414\n")

    def test_reset_clears_all_state(self):
        self.session([ONE, ONE + b"520200" + SAVE, RESET, PRINT, LOAD + PRINT,
                      ADDR + b"524200", RESET, ONE + b"520200" + PRINT],
                     b"0\n4294967296\n", b"50020201\n520152423\n")

    def test_syntax_and_jump_errors_are_atomic(self):
        self.session([ONE, PRINT + b"999", PRINT + LOOP.replace(b"9900", b"9901"),
                      PRINT + b"\0", PRINT, b"000999", b"901200", VALUE + PRINT],
                     b"1\n42\n", b"40009997\n47007007\n30010007\n40009994\n39019011\n")

    def test_runtime_failure_keeps_completed_steps_and_operands(self):
        self.session([ONE + ZERO + b"603200" + PRINT, PRINT, PRINT, b"  " + PRINT,
                      VALUE + PRINT], b"0\n1\n42\n", b"660360327\n50020203\n")

    def test_fragment_local_jumps_halt_and_line_endings(self):
        self.session([b"900200 comment", ONE + b"000200" + PRINT, b"70020099014200",
                      b"70020099020200" + PRINT + PRINT, b"000", VALUE + PRINT],
                     b"1\n42\n", ending=b"\r\n")

    def test_whitespace_is_part_of_jump_addresses(self):
        self.session([b"70020099016200  ", VALUE + PRINT], b"42\n")
        self.session([b"70020099014200  ", ONE, b"  63  ", PRINT],
                     err=b"47007001\n50020201\n")

    def test_runtime_data_is_not_source_or_reset(self):
        self.session([ONE, b"100200040200101200020200102200", b"265", RESET,
                      b"297298", b"030200", PRINT, b"101200", b"-42", PRINT],
                     b"A63\nab\n1\n-42\n")

    def test_token_boundaries_and_binary_data(self):
        self.session([b"102200030200", b"265" * 341, b"010200103255200",
                      b"101200020200", b"-" + b"9" * 8192],
                     b"A" * 341 + b"\n\x00\xff-" + b"9" * 8192 + b"\n")
        self.session([b"101200", b"1\x1a2", PRINT], err=b"61011011\n50020201\n")

    def test_invalid_input_consumes_exactly_one_line(self):
        for op, data in [(b"100", b"265266"), (b"101", b"1 2"), (b"101", b"1x"),
                         (b"102", b"265\x00266"), (b"102", b"10" * 512),
                         (b"101", b""), (b"100", b" \t")]:
            with self.subTest(op=op, data=data[:8]):
                self.session([ONE, op + b"200" + PRINT, data, PRINT], b"1\n",
                             b"6101" + op + b"1\n")

    def test_eof_and_unterminated_data(self):
        self.session([], final=False)
        self.session([b"101200020200", b" +42  "], b"42\n", final=False)
        self.session([ONE + b"101200"], err=b"610110114\n")

    def test_loop_budget_recovers_in_pipes(self):
        self.session([ONE, LOOP, PRINT, LOOP, VALUE + PRINT], b"1\n42\n",
                     b"61027001\n61027001\n")

    def test_malformed_arguments_do_not_append_to_candidate(self):
        source = self.cwd / "candidate.63"
        source.write_bytes(b"000")
        with source.open("ab") as sink:
            p = subprocess.run([CLI, "69", str(source)], stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=sink, timeout=5)
        self.assertEqual((p.returncode, p.stdout), (1, b""))
        self.assertEqual(source.read_bytes(), b"000")

    def test_control_file_cannot_alias_output(self):
        original = b"210200\n"
        control = self.cwd / "control"
        alias = self.cwd / "alias"
        for stream in ("stdout", "stderr"):
            for hardlink in (True, False):
                with self.subTest(stream=stream, hardlink=hardlink):
                    control.write_bytes(original)
                    if hardlink:
                        os.link(control, alias)
                    try:
                        # The output instruction would append another line to
                        # the very file supplying source code and runtime data.
                        if stream == "stderr":
                            control.write_bytes(b"bad\n")
                        before = control.read_bytes()
                        with control.open("rb") as inp, (alias if hardlink else control).open("ab") as out:
                            options = {"stdout": subprocess.PIPE, "stderr": subprocess.PIPE, stream: out}
                            # Bound an unfixed self-feeding diagnostic loop on POSIX.
                            if os.name == "posix":
                                import resource
                                def limit():
                                    resource.setrlimit(resource.RLIMIT_FSIZE, (4096, 4096))
                                options["preexec_fn"] = limit
                            p = subprocess.run([CLI, "69"], stdin=inp, timeout=3, **options)
                        self.assertEqual(p.returncode, 1)
                        self.assertEqual(control.read_bytes(), before)
                    finally:
                        if hardlink:
                            alias.unlink()

    @unittest.skipUnless(os.name == "posix", "POSIX diagnostic byte budget")
    def test_diagnostic_size_limit_never_partially_appends(self):
        import resource
        sink = self.cwd / "diagnostic"
        sink.write_bytes(b"old")
        def limit():
            resource.setrlimit(resource.RLIMIT_FSIZE, (4, 4))
        with sink.open("ab") as err:
            p = subprocess.run([CLI, "69"], input=b"bad\n", stdout=subprocess.PIPE,
                               stderr=err, timeout=5, preexec_fn=limit)
        self.assertEqual((p.returncode, p.stdout), (1, b""))
        self.assertEqual(sink.read_bytes(), b"old")

    def test_diagnostic_respects_independent_lock(self):
        sink = self.cwd / "diagnostic"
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
                p = subprocess.run([CLI, "69"], input=b"bad\n", stdout=subprocess.PIPE,
                                   stderr=err, timeout=5)
                self.assertEqual((p.returncode, p.stdout), (1, b""))
            finally:
                unlock()
        self.assertEqual(sink.read_bytes(), b"old")

    def pipe_process(self, command=None, stderr=subprocess.PIPE, **options):
        p = subprocess.Popen(command or [CLI, "69"], cwd=self.cwd, stderr=stderr,
                             bufsize=0, **options)
        for stream in (p.stdin, p.stdout, p.stderr):
            if stream is not None:
                self.addCleanup(stream.close)
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        return p

    def expect_diagnostic(self, p, expected):
        self.assertTrue(select.select([p.stderr], [], [], 5)[0],
                        f"no diagnostic (exit status {p.poll()})")
        self.assertEqual(p.stderr.readline(), expected + b"\n")

    @unittest.skipIf(os.name == "nt", "requires POSIX signals and FIONREAD")
    def test_interrupt_partial_pipe_line(self):
        import array
        import fcntl
        import termios
        import time

        # Keep the read end to observe consumption without a scheduling delay.
        for command, prefix, tail, diagnostic in [
                (b"", b"900200", VALUE + PRINT, b"61020000"),
                (b"100200", b"2", RESET, b"61021001"),
                (b"101200", b"2", VALUE + PRINT, b"61021011"),
                (b"102200", b"2", RESET, b"61021021"),
                (b"101200", b"2", None, b"61021011")]:
            with self.subTest(command=command, tail=tail):
                read, write = os.pipe()
                with os.fdopen(read, "rb") as reader, os.fdopen(write, "wb", 0) as sender:
                    p = self.pipe_process(stdin=reader, stdout=subprocess.PIPE)
                    sender.write(ONE + b"210200\n" + command + b"\n")
                    self.assertTrue(select.select([p.stdout], [], [], 5)[0])
                    self.assertEqual(p.stdout.read(1), b"\n")
                    sender.write(prefix)
                    pending = array.array("i", [0])
                    deadline = time.monotonic() + 5
                    while True:
                        fcntl.ioctl(reader, termios.FIONREAD, pending)
                        if not pending[0]:
                            break
                        self.assertLess(time.monotonic(), deadline)
                        time.sleep(0.005)
                    p.send_signal(signal.SIGINT)
                    # The caller must see the interruption before sending the suffix.
                    self.expect_diagnostic(p, diagnostic)
                    if tail is None:
                        # A second interrupt must not cancel the pending discard.
                        p.send_signal(signal.SIGINT)
                        self.expect_diagnostic(p, b"61020000")
                        sender.write(VALUE + PRINT)  # no final newline
                    else:
                        sender.write(tail + b"\r\n" + PRINT + b"\n")
                out, err = p.communicate(timeout=5)
                self.assertEqual((p.returncode, out, err),
                                 (0, b"" if tail is None else b"1\n", b""))

    @unittest.skipIf(os.name == "nt", "requires POSIX signals")
    def test_interrupt_before_pipe_value_preserves_next_line(self):
        p = self.pipe_process(stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        p.stdin.write(ONE + b"\n")
        # Interrupt immediately after output, as the CLI switches to input.
        for _ in range(32):
            p.stdin.write(b"210200101200\n")
            self.assertTrue(select.select([p.stdout], [], [], 5)[0])
            self.assertEqual(p.stdout.read(1), b"\n")
            p.send_signal(signal.SIGINT)
            self.expect_diagnostic(p, b"61021017")
        out, err = p.communicate(PRINT + b"\n", timeout=5)
        self.assertEqual((p.returncode, out, err), (0, b"1\n", b""))

    @contextmanager
    def full_pipe(self):
        # Leave the reader open but fill the pipe before starting the CLI.
        read, write = os.pipe()
        with os.fdopen(read, "rb", 0) as reader, os.fdopen(write, "wb", 0) as writer:
            os.set_blocking(write, False)
            size = 0
            for chunk in (b"x" * 4096, b"x"):
                while True:
                    try:
                        size += os.write(write, chunk)
                    except BlockingIOError:
                        break
            os.set_blocking(write, True)
            yield reader, writer, size

    def drain_padding(self, reader, size):
        while size:
            data = reader.read(min(size, 8192))
            self.assertEqual(data, b"x" * len(data))
            self.assertTrue(data)
            size -= len(data)

    def blocked_output(self, code, diagnostic, command=None, check_heap=False):
        with self.full_pipe() as (reader, writer, size):
            p = self.pipe_process(command, stdin=subprocess.PIPE, stdout=writer)
            p.stdin.write(ONE + b"\n999\n" + code + b"\n")
            self.expect_diagnostic(p, b"40009991")
            if command is None:
                self.assertFalse(select.select([p.stderr], [], [], 0.05)[0])
                p.send_signal(signal.SIGINT)
            self.expect_diagnostic(p, diagnostic)
            # Resume the reader only after the interrupt was reported.
            self.drain_padding(reader, size)
            # Only the bottom value must remain, even for a consuming opcode.
            followup = PRINT + b"\n" + PRINT + b"\n"
            if check_heap:
                followup += ADDR + b"030200\n"  # address was consumed, block is still live
            _, err = p.communicate(followup, timeout=5)
            writer.close()
            expected = b"1\nA\n" if check_heap else b"1\n"
            self.assertEqual((p.returncode, reader.read(), err), (0, expected, b"50020201\n"))

    @unittest.skipIf(os.name == "nt", "requires POSIX signals and pipes")
    def test_interrupt_blocked_output(self):
        for code, diagnostic in [(b"210200" + LOOP, b"61022101"),
                                 (b"210200", b"61022101"),
                                 (b"  210200101200", b"61022103"),
                                 (b"010200" + b"265" * 12000 + b"200", b"61020101")]:
            with self.subTest(code=code[:16], size=len(code)):
                self.blocked_output(code, diagnostic)

    @unittest.skipIf(os.name == "nt", "requires POSIX signals and pipes")
    def test_interrupted_output_consumes_one_operand(self):
        for code, diagnostic in [(VALUE + b"\n020200", b"61020201"),
                                 (VALUE + b"\n040200", b"61020401"),
                                 (b"102200\n265\n030200", b"61020301")]:
            with self.subTest(code=code):
                self.blocked_output(code, diagnostic, check_heap=code.endswith(b"030200"))

    @unittest.skipIf(os.name == "nt", "requires POSIX signals and pipes")
    def test_interrupt_blocked_diagnostic(self):
        with self.full_pipe() as (reader, writer, size):
            p = self.pipe_process(stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=writer)
            p.stdin.write(ONE + b"210200\n999\n" + PRINT + b"\n")
            self.assertTrue(select.select([p.stdout], [], [], 5)[0])
            self.assertEqual(p.stdout.read(1), b"\n")
            self.assertFalse(select.select([p.stdout], [], [], 0.05)[0])
            p.send_signal(signal.SIGINT)
            # Do not release the pipe until the CLI has handled the signal.
            self.assertFalse(select.select([p.stdout], [], [], 0.05)[0])
            writer.close()
            self.drain_padding(reader, size)
            out, _ = p.communicate(timeout=5)
            self.assertEqual((p.returncode, out, reader.read()), (0, b"1\n", b"40009991\n"))

    @unittest.skipUnless(PROBE, "requires the interrupt test runner")
    def test_retry_only_unwritten_diagnostic_bytes(self):
        for merged in (False, True):
            with self.subTest(merged=merged):
                p = self.pipe_process([PROBE, "diagnostic"], stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE,
                                      stderr=subprocess.STDOUT if merged else subprocess.PIPE)
                out, err = p.communicate(ONE + b"\n999\n" + PRINT + b"\n999\n", timeout=5)
                expected = (b"40009991\n1\n40009991\n", None) if merged else (b"1\n", b"40009991\n" * 2)
                self.assertEqual((p.returncode, out, err), (0, *expected))

    @unittest.skipUnless(PROBE, "requires the interrupt test runner")
    def test_pending_interrupt_before_diagnostic(self):
        for mode in ("before-diagnostic", "before-diagnostic-retry"):
            with self.subTest(mode=mode):
                p = self.pipe_process([PROBE, mode], stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                out, _ = p.communicate(ONE + b"\n999\n" + PRINT + b"\n", timeout=5)
                self.assertEqual((p.returncode, out), (0, b"40009991\n61020000\n1\n"))

    @unittest.skipUnless(PROBE, "requires the interrupt test runner")
    def test_interrupt_at_end_of_source(self):
        for mode, source, expected in [
                ("after-step", ONE, b"61020000"),
                ("after-step", ONE + b"000200", b"610200014"),
                ("empty-source", ONE + b"\n", b"61020000")]:
            with self.subTest(mode=mode, source=source):
                p = self.pipe_process([PROBE, mode], stdin=subprocess.PIPE,
                                      stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
                out, _ = p.communicate(source + b"\n" + PRINT + b"\n", timeout=5)
                self.assertEqual((p.returncode, out), (0, expected + b"\n1\n"))

    @unittest.skipUnless(PROBE and sys.platform.startswith("linux"), "Linux interrupt runner")
    def test_interrupt_after_source_discards_partial_next_line(self):
        import pty

        master, slave = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        # Queue a complete source line followed by an unfinished reset.
        os.write(master, ONE + b"\n" + RESET)
        p = self.pipe_process([PROBE, "after-step"], stdin=slave, stdout=subprocess.PIPE)
        self.expect_diagnostic(p, b"61020000")
        os.write(master, b"\n" + PRINT + b"\n\x04")
        out, err = p.communicate(timeout=5)
        self.assertEqual((p.returncode, out, err), (0, b"1\n", b""))

    @unittest.skipIf(os.name == "nt", "POSIX broken pipe")
    def test_broken_diagnostic_is_fatal(self):
        read, write = os.pipe()
        os.close(read)
        with os.fdopen(write, "wb") as closed:
            p = subprocess.run([CLI, "69"], input=b"999\n" + ONE + PRINT + b"\n",
                               stdout=subprocess.PIPE, stderr=closed, cwd=self.cwd, timeout=5)
        self.assertEqual((p.returncode, p.stdout), (1, b""))

    @unittest.skipUnless(PROBE, "requires the interrupt test runner")
    def test_interrupt_after_terminal_flush_before_read(self):
        import pty
        for op in (b"", b"100", b"101", b"102"):
            with self.subTest(op=op):
                master, slave = pty.openpty()
                self.addCleanup(os.close, master)
                self.addCleanup(os.close, slave)
                mode = "flush-value" if op else "flush-source"
                p = self.pipe_process([PROBE, mode], stdin=slave, stdout=subprocess.PIPE)
                os.write(master, ONE + b"\n" + (op + b"200\n" if op else b"") + b"263\n")
                # No newline or other wake-up until the diagnostic arrives.
                self.expect_diagnostic(p, b"6102" + (op + b"1" if op else b"0000"))
                os.write(master, PRINT + b"\n\x04")
                out, err = p.communicate(timeout=5)
                self.assertEqual((p.returncode, out, err), (0, b"1\n", b""))

    @unittest.skipUnless(PROBE, "requires the interrupt test runner")
    def test_interrupt_before_write(self):
        self.blocked_output(b"210200", b"61022101", [PROBE, "write"])

    @unittest.skipUnless(PROBE, "requires the interrupt test runner")
    def test_interrupt_after_terminal_read(self):
        import pty
        for mode in ("pending", "read", "read-ahead"):
            for op in (b"100", b"101", b"102"):
                with self.subTest(mode=mode, op=op):
                    master, slave = pty.openpty()
                    self.addCleanup(os.close, master)
                    self.addCleanup(os.close, slave)
                    p = self.pipe_process([PROBE, mode], stdin=slave, stdout=subprocess.PIPE)
                    os.write(master, ONE + b"\n" + op + b"200\n263\n")
                    if mode == "read-ahead":
                        os.write(master, PRINT + b"\n")
                    self.expect_diagnostic(p, b"6102" + op + b"1")
                    if mode != "read-ahead":
                        os.write(master, PRINT + b"\n")
                    os.write(master, b"\x04")
                    out, err = p.communicate(timeout=5)
                    self.assertEqual((p.returncode, out, err), (0, b"1\n", b""))

    @unittest.skipUnless(PROBE, "requires the interrupt test runner")
    def test_interrupt_prompt_keeps_session(self):
        import pty
        import termios
        master, slave = pty.openpty()
        attrs = termios.tcgetattr(slave)
        attrs[3] &= ~termios.ECHO
        termios.tcsetattr(slave, termios.TCSANOW, attrs)
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        p = subprocess.Popen([PROBE, "prompt"], stdin=slave, stderr=slave,
                             stdout=subprocess.PIPE, cwd=self.cwd)
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)
        os.write(master, VALUE + PRINT + b"\n\x04")
        out, _ = p.communicate(timeout=5)
        self.assertEqual((p.returncode, out), (0, b"42\n"))
        self.assertIn(b"61020000", os.read(master, 4096))

    @unittest.skipIf(os.name == "nt", "POSIX broken pipe")
    def test_broken_output_is_fatal(self):
        read, write = os.pipe()
        os.close(read)
        with os.fdopen(write, "wb") as closed:
            p = subprocess.run([CLI, "69"], input=VALUE + PRINT + b"\n",
                               stdout=closed, stderr=subprocess.PIPE, cwd=self.cwd, timeout=5)
        self.assertEqual((p.returncode, p.stderr), (1, b"20050000\n"))

    def test_output_chunk_boundaries(self):
        for size in (511, 512, 513, 8193):
            with self.subTest(size=size):
                self.session([b"010200" + b"265" * size + b"200" + b"210200",
                              VALUE + PRINT], b"A" * size + b"\n42\n")

    def test_repeated_reset_and_exit_with_live_allocations(self):
        block = [ONE + b"520200" + SAVE, VALUE, LOAD + VALUE + b"523200",
                 PRINT + b"999", RESET]
        self.session(block * 200 + block[:3], err=b"40009997\n" * 200)

    def test_exact_selector_and_no_file_arguments(self):
        for args in [("69", "a.63"), ("69", "-s"), ("69", "77"), ("069",),
                     ("69x",), ("0x69",), ("interactive",), ("69.63",)]:
            p = subprocess.run([CLI, *args], input=ONE + PRINT, capture_output=True,
                               cwd=self.cwd, timeout=5)
            self.assertEqual((p.returncode, p.stdout), (1, b""), args)
            self.assertRegex(p.stderr, rb"^[0-9]{8,}\r?\n\Z")
            if args[0] == "69":
                self.assertEqual(p.stderr.strip(), b"10050000")

    def terminal(self, *, controlling=False, canonical=True, noflush=False):
        import pty
        import termios
        import time

        master, slave = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        attrs = termios.tcgetattr(slave)
        attrs[3] &= ~termios.ECHO
        attrs[1] &= ~termios.OPOST
        if not canonical:
            attrs[3] &= ~termios.ICANON
            attrs[6][termios.VMIN] = 1
            attrs[6][termios.VTIME] = 0
        if controlling:
            attrs[3] |= termios.ISIG
            if noflush:
                attrs[3] |= termios.NOFLSH
            else:
                attrs[3] &= ~termios.NOFLSH
        termios.tcsetattr(slave, termios.TCSANOW, attrs)

        def take_terminal():
            import fcntl
            os.setsid()
            fcntl.ioctl(0, termios.TIOCSCTTY, 0)

        p = subprocess.Popen([CLI, "69"], stdin=slave, stdout=slave, stderr=slave,
                             cwd=self.cwd, preexec_fn=take_terminal if controlling else None)
        self.terminal_slaves[p.pid] = slave
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)

        def expect(data):
            got = b""
            deadline = time.monotonic() + 10
            while len(got) < len(data):
                if not select.select([master], [], [], max(0, deadline - time.monotonic()))[0]:
                    self.fail((got, data, p.poll()))
                got += os.read(master, 4096)
                self.assertEqual(got, data[:len(got)])

        def send(line, response=b""):
            os.write(master, line + b"\n")
            expect(response + b"69> ")

        expect(b"69> ")
        return p, master, expect, send

    @unittest.skipIf(os.name == "nt", "requires a POSIX pseudo-terminal")
    def test_interactive_prompts_recovery_interrupt_and_eof(self):
        p, master, expect, send = self.terminal()
        send(ONE)
        send(b"999", b"40009991\n")
        send(LOOP, b"61027001\n")
        os.write(master, b"101200600200020200\n")
        expect(b"101> ")
        send(b"41", b"42\n")
        os.write(master, b"102200\n")
        expect(b"102> ")
        p.send_signal(signal.SIGINT)
        expect(b"61021021\n69> ")
        send(ONE)
        send(RESET)
        send(PRINT, b"50020201\n")
        send(ONE + b"520200" + SAVE)
        os.write(master, b"\x04")
        self.assertEqual(p.wait(timeout=10), 0)

    @unittest.skipUnless(sys.platform.startswith("linux"), "requires Linux terminal signals")
    def test_vintr_preserves_immediate_next_command(self):
        p, master, expect, send = self.terminal(controlling=True)
        for op in (b"100", b"101", b"102"):
            with self.subTest(op=op):
                send(ONE)
                os.write(master, op + b"200\n")
                expect(op + b"> ")
                # The line discipline discards the partial value, then queues
                # PRINT before the REPL has a chance to process the signal.
                os.write(master, b"63\x03" + PRINT + b"\n999\n")
                expect(b"6102" + op + b"1\n69> 1\n69> 40009991\n69> ")
                send(PRINT, b"50020201\n")
        os.write(master, b"\x04")
        self.assertEqual(p.wait(timeout=5), 0)

    def wait_terminal_batch(self, p, data, *, vintr):
        import array
        import fcntl
        import termios
        import time

        # These fixtures enqueue only complete canonical records, with VEOF
        # and VLNEXT (which quotes LF). Neither control byte is returned.
        # The PTY master's write may return before the asynchronous Linux
        # line discipline has received all bytes or generated SIGINT.
        expected = len(data.replace(b"\x04", b"").replace(b"\x16", b""))
        deadline = time.monotonic() + 10
        sigint = 1 << (signal.SIGINT - 1)
        while True:
            queued = array.array("i", [0])
            fcntl.ioctl(self.terminal_slaves[p.pid], termios.FIONREAD, queued, True)
            pending_signals = 0
            if vintr:
                for line in Path(f"/proc/{p.pid}/status").read_text().splitlines():
                    if line.startswith(("SigPnd:", "ShdPnd:")):
                        pending_signals |= int(line.split()[1], 16)
            if queued[0] == expected and (not vintr or pending_signals & sigint):
                return
            self.assertLess(time.monotonic(), deadline,
                            (queued[0], expected, pending_signals))
            time.sleep(0.001)

    def queue_vintr(self, p, master, pending, following=b"", *, terminal=True):
        # Stop the REPL and don't resume until both complete records and the
        # interrupt really exist in the kernel. Merely completing os.write()
        # does not establish that ordering on a busy Linux system.
        p.send_signal(signal.SIGSTOP)
        self.assertTrue(os.WIFSTOPPED(os.waitpid(p.pid, os.WUNTRACED)[1]))
        try:
            if terminal:
                os.write(master, pending + b"\x03" + following)
                self.wait_terminal_batch(p, pending + following, vintr=True)
            else:
                os.write(master, pending + following)
                self.wait_terminal_batch(p, pending + following, vintr=False)
                p.send_signal(signal.SIGINT)
        finally:
            p.send_signal(signal.SIGCONT)

    @unittest.skipUnless(sys.platform.startswith("linux"), "requires Linux terminal signals")
    def test_vintr_without_flush_preserves_whole_source(self):
        p, master, expect, send = self.terminal(controlling=True, noflush=True)
        send(ONE)
        self.queue_vintr(p, master, b"", PRINT + b"\n")
        expect(b"61020000\n69> 1\n69> ")
        os.write(master, b"\x04")
        self.assertEqual(p.wait(timeout=5), 0)

    @unittest.skipUnless(sys.platform.startswith("linux"), "requires Linux terminal signals")
    def test_vintr_without_flush_discards_queued_value_only(self):
        p, master, expect, send = self.terminal(controlling=True, noflush=True)
        send(ONE)
        os.write(master, b"101200\n")
        expect(b"101> ")
        self.queue_vintr(p, master, b"63\n", PRINT + b"\n")
        expect(b"61021011\n69> 1\n69> ")
        os.write(master, b"\x04")
        self.assertEqual(p.wait(timeout=5), 0)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_cancel_veof_before_enter_or_next_command(self):
        for op in (b"", b"100", b"101", b"102"):
            with self.subTest(op=op):
                p, master, expect, send = self.terminal(controlling=True, noflush=True)
                send(VALUE + SAVE + ONE + b"520200501200" + ONE)
                if op:
                    os.write(master, op + b"200\n")
                    expect(op + b"> ")
                self.queue_vintr(p, master, RESET + b"\x04")
                expect(b"6102" + (op + b"1" if op else b"0000") + b"\n69> ")
                if not op:
                    send(b"")
                os.write(master, PRINT + b"\n999\n")
                expect(b"1\n69> 40009991\n69> ")
                send(LOAD + PRINT, b"42\n")
                send(ADDR + b"524200" + PRINT, b"0\n")
                os.write(master, b"\x04")
                self.assertEqual(p.wait(timeout=5), 0)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_veof_joins_fragments_until_lf(self):
        p, master, expect, send = self.terminal(controlling=True, noflush=True)
        send(ONE)
        os.write(master, b"101200020200\n")
        expect(b"101> ")
        send(b"2\x0463", b"263\n")
        send(PRINT, b"1\n")
        os.write(master, b"\x04")
        self.assertEqual(p.wait(timeout=5), 0)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_cancel_veof_discards_ambiguous_tail(self):
        # Both orders leave the same records in N_TTY. Neither may run 63.
        for op in (b"", b"100", b"101", b"102"):
            for pending, following in [(b"2\x0463\n", b""), (b"2\x04", b"63\n")]:
                with self.subTest(op=op, pending=pending):
                    p, master, expect, send = self.terminal(controlling=True, noflush=True)
                    send(VALUE + SAVE + ONE + b"520200501200" + ONE)
                    if op:
                        os.write(master, op + b"200\n")
                        expect(op + b"> ")
                    self.queue_vintr(p, master, pending, following)
                    expect(b"6102" + (op + b"1" if op else b"0000") + b"\n69> ")
                    send(PRINT, b"1\n")
                    send(LOAD + PRINT, b"42\n")
                    send(ADDR + b"524200" + PRINT, b"0\n")
                    os.write(master, b"\x04")
                    self.assertEqual(p.wait(timeout=5), 0)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_cancel_veof_preserves_queued_commands(self):
        for op in (b"", b"101"):
            for partial in (b"63\x04", b"6\x043\x04"):
                with self.subTest(op=op, partial=partial):
                    p, master, expect, send = self.terminal(controlling=True, noflush=True)
                    send(ONE)
                    if op:
                        os.write(master, op + b"200\n")
                        expect(op + b"> ")
                    # The first LF ends the cancelled line. Preserve both
                    # commands after it, even when they arrived with VINTR.
                    self.queue_vintr(p, master, partial + ONE + b"\n", PRINT + b"\n999\n")
                    diag = b"6102" + (op + b"1" if op else b"0000")
                    expect(diag + b"\n69> 1\n69> 40009991\n69> ")
                    os.write(master, b"\x04")
                    self.assertEqual(p.wait(timeout=5), 0)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_cancel_quoted_lf_preserves_following_logical_lines(self):
        # A quoted LF and the subsequent real LF are in the same kernel
        # record, but they delimit separate REPL lines. A VEOF can also
        # divide the remaining source command across two kernel reads.
        for noflush in (False, True):
            for op in (b"", b"100", b"101", b"102"):
                for tail in (PRINT + b"\n", PRINT[:2] + b"\x04" + PRINT[2:] + b"\n"):
                    with self.subTest(noflush=noflush, op=op, tail=tail):
                        p, master, expect, send = self.terminal(controlling=True, noflush=noflush)
                        send(ONE)
                        if op:
                            os.write(master, op + b"200\n")
                            expect(op + b"> ")
                        # For source cancellation, queue an unfinished VEOF
                        # fragment first so the subsequent LF ends that line.
                        prefix = b"6\x043" if not op else RESET
                        pending = prefix + b"\x16\n" + tail + b"999\n"
                        self.queue_vintr(p, master, pending, terminal=noflush)
                        diag = b"6102" + (op + b"1" if op else b"0000")
                        expect(diag + b"\n69> 1\n69> 40009991\n69> ")
                        os.write(master, b"\x04")
                        self.assertEqual(p.wait(timeout=5), 0)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_fresh_source_keeps_complete_quoted_lf_before_veof(self):
        p, master, expect, send = self.terminal(controlling=True, noflush=True)
        send(ONE)
        # The kernel record ends at VEOF, but already contains a complete
        # logical source line and the next line's prefix.
        self.queue_vintr(p, master, PRINT + b"\x16\n9\x0499\n")
        expect(b"61020000\n69> 1\n69> 40009991\n69> ")
        os.write(master, b"\x04")
        self.assertEqual(p.wait(timeout=5), 0)

    @unittest.skipUnless(PROBE and sys.platform.startswith("linux"), "Linux interrupt runner")
    def test_quoted_lf_interrupt_at_read_boundaries(self):
        import pty

        for mode in ("pending", "veof-read", "veof-consumed", "veof-retry"):
            for split in (b"", b"\x04"):
                with self.subTest(mode=mode, split=split):
                    master, slave = pty.openpty()
                    self.addCleanup(os.close, master)
                    self.addCleanup(os.close, slave)
                    p = self.pipe_process([PROBE, mode], stdin=slave, stdout=subprocess.PIPE)
                    # veof-consumed interrupts the fourth read, so arrange
                    # for a separate prefix before the record with quoted LF.
                    prefix = b"6\x043" if mode == "veof-consumed" else RESET
                    os.write(master, ONE + b"\n101200\n" + prefix + b"\x16\n" +
                             PRINT[:2] + split + PRINT[2:] + b"\x16\n999\n\x04")
                    # The printable command is followed by malformed source
                    # within the same record, then by an empty-line EOF.
                    out, err = p.communicate(timeout=5)
                    self.assertEqual((p.returncode, out, err),
                                     (0, b"1\n", b"61021011\n40009991\n"))

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_cancel_veof_preserves_empty_line_eof(self):
        for pending in (b"\x04", b"63\x04\x04"):
            with self.subTest(pending=pending):
                p, master, expect, send = self.terminal(controlling=True, noflush=True)
                self.queue_vintr(p, master, pending)
                expect(b"61020000\n69> ")
                self.assertEqual(p.wait(timeout=5), 0)
                self.assertFalse(select.select([master], [], [], 0)[0])

    @unittest.skipUnless(PROBE and sys.platform.startswith("linux"), "Linux interrupt runner")
    def test_veof_interrupt_at_read_boundaries(self):
        import pty

        # Use a blank second line for source input so that the probe always
        # sees the VEOF fragment on the third read.
        for command, location in [(b"", b"0000"), (b"101200", b"1011")]:
            for mode in ("pending", "veof-read", "veof-consumed", "veof-retry", "veof-error"):
                for fragment in (b"6", b"63"):
                    with self.subTest(command=command, mode=mode, fragment=fragment):
                        master, slave = pty.openpty()
                        self.addCleanup(os.close, master)
                        self.addCleanup(os.close, slave)
                        p = self.pipe_process([PROBE, mode], stdin=slave, stdout=subprocess.PIPE)
                        os.write(master, ONE + b"\n" + command + b"\n" + fragment +
                                 b"\x0463\n" + PRINT + b"\n\x04")
                        out, err = p.communicate(timeout=5)
                        if mode == "veof-error":
                            code, output, diagnostic = 1, b"", b"2004"
                        else:
                            code, output, diagnostic = 0, b"1\n", b"6102"
                        self.assertEqual((p.returncode, out, err),
                                         (code, output, diagnostic + location + b"\n"))

    def check_unflushed_input(self, *, noflush):
        import termios

        p, master, expect, send = self.terminal(controlling=True, noflush=noflush)
        for op in (b"100", b"101", b"102", b""):
            for partial, enter in [(RESET, True), (RESET, False), (b"", False)]:
                with self.subTest(op=op, partial=partial, enter=enter):
                    send(RESET)
                    # Store 42, allocate a cell and leave 1 on the stack.
                    send(VALUE + SAVE + ONE + b"520200501200" + ONE)
                    if op:
                        os.write(master, op + b"200\n")
                        expect(op + b"> ")
                    if partial:
                        # Wait for the line discipline to accept the characters
                        # before interrupting. FIONREAD still reports zero.
                        attrs = termios.tcgetattr(master)
                        attrs[3] |= termios.ECHO
                        termios.tcsetattr(master, termios.TCSANOW, attrs)
                        os.write(master, partial)
                        expect(partial)
                        attrs[3] &= ~termios.ECHO
                        termios.tcsetattr(master, termios.TCSANOW, attrs)
                    if noflush:
                        os.write(master, b"\x03")
                    else:
                        p.send_signal(signal.SIGINT)
                    expect(b"6102" + (op + b"1" if op else b"0000") + b"\n69> ")
                    if enter:
                        send(b"")
                    send(PRINT, b"1\n")
                    send(LOAD + PRINT, b"42\n")
                    send(ADDR + b"524200" + PRINT, b"0\n")
        os.write(master, b"\x04")
        self.assertEqual(p.wait(timeout=5), 0)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_vintr_without_flush_cancels_unfinished_line(self):
        self.check_unflushed_input(noflush=True)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_external_sigint_cancels_unfinished_line(self):
        self.check_unflushed_input(noflush=False)

    @unittest.skipUnless(PROBE and sys.platform.startswith("linux"), "Linux interrupt runner")
    def test_failed_terminal_cleanup_stops_before_source_input(self):
        import pty

        master, slave = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        p = self.pipe_process([PROBE, "cleanup-error"], stdin=slave, stdout=subprocess.PIPE)
        os.write(master, ONE + b"\n101200\n63\n")
        out, err = p.communicate(timeout=5)
        self.assertEqual((p.returncode, out, err), (1, b"", b"20041011\n"))

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical line limit")
    def test_canonical_source_limit_precedes_execution_and_reset(self):
        p, master, expect, send = self.terminal()
        send(ONE.ljust(4093))
        for line in (RESET.ljust(4094), RESET.ljust(4095), ONE.ljust(4095) + b"999", PRINT.ljust(5000)):
            send(line, b"61030004095\n")
        send(PRINT, b"1\n")
        send(PRINT, b"50020201\n")
        os.write(master, b"\x04")
        self.assertEqual(p.wait(timeout=5), 0)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical line limit")
    def test_canonical_value_limit_preserves_state(self):
        p, master, expect, send = self.terminal()
        os.write(master, b"101200020200\n")
        expect(b"101> ")
        send(b"9" * 4093, b"9" * 4093 + b"\n")
        for op, value in [(b"100", b"265".ljust(4094)), (b"100", b"265".ljust(4095)), (b"101", b"9" * 5000),
                          (b"102", b"265".ljust(5000))]:
            os.write(master, ONE + op + b"200" + PRINT + b"\n")
            expect(op + b"> ")
            send(value, b"6103" + op + b"14\n")
            send(PRINT, b"1\n")
        os.write(master, b"\x04")
        self.assertEqual(p.wait(timeout=5), 0)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_quoted_lf_cannot_split_a_truncated_canonical_record(self):
        p, master, expect, send = self.terminal()
        send(ONE)
        # A quoted LF is data, so this is a SINGLE kernel record. No
        # apparent command before the quoted LF may execute.
        os.write(master, b"101200020200\x16\n" + b"1" * 5000 + b"\n" + PRINT + b"\n")
        expect(b"61030004095\n69> 1\n69> ")
        send(ONE)
        os.write(master, b"101200020200\n")
        expect(b"101> ")
        # Also exercise VEOF on a record with a quoted LF at the very
        # end of the retained prefix, followed by a queued real command.
        os.write(master, b"2" * 4094 + b"\x16\n" + b"3" * 100 + b"\x04" + PRINT + b"\n")
        expect(b"61031011\n69> 1\n69> ")
        os.write(master, b"\x04")
        self.assertEqual(p.wait(timeout=5), 0)

    @unittest.skipUnless(PROBE and sys.platform.startswith("linux"), "Linux interrupt runner")
    def test_cancelled_or_retained_ambiguous_record_keeps_next_command(self):
        import pty
        import termios

        for mode, prefix, bad, diagnostic in (
                ("veof-read", ONE + b"\n101200020200\n",
                 b"2\x16\n" + b"3" * 5000, b"61021011\n"),
                ("pending", ONE + b"\n" + ONE + b"\n",
                 PRINT + b"\x16\n" + b"3" * 5000, b"61020000\n61030004095\n")):
            with self.subTest(mode=mode):
                master, slave = pty.openpty()
                self.addCleanup(os.close, master)
                self.addCleanup(os.close, slave)
                attrs = termios.tcgetattr(slave)
                attrs[3] &= ~termios.ECHO
                termios.tcsetattr(slave, termios.TCSANOW, attrs)
                p = self.pipe_process([PROBE, mode], stdin=slave, stdout=subprocess.PIPE)
                os.write(master, prefix + bad + b"\n" + PRINT + b"\n\x04")
                out, err = p.communicate(timeout=5)
                self.assertEqual((p.returncode, out, err), (0, b"1\n", diagnostic))

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux noncanonical terminal")
    def test_noncanonical_long_lines_are_complete(self):
        _, master, expect, send = self.terminal(canonical=False)
        send(ONE.ljust(4095) + b"999", b"40009994096\n")
        send(PRINT, b"50020201\n")
        os.write(master, b"101200020200\n")
        expect(b"101> ")
        send(b"9" * 5000, b"9" * 5000 + b"\n")

    def test_long_pipe_lines_are_complete(self):
        self.session([ONE.ljust(4095) + b"999", PRINT, b"101200020200", b"9" * 5000],
                     b"9" * 5000 + b"\n", b"40009994096\n50020201\n")

    def run_in_new_console(self):
        # Keep the test screen and broadcast Ctrl+C events in a private console.
        test = self.id().split(".", 1)[1]
        p = subprocess.run([sys.executable, str(Path(__file__).resolve()), CLI,
                            "--windows-console", test],
                           creationflags=subprocess.CREATE_NEW_CONSOLE,
                           capture_output=True, timeout=20)
        self.assertEqual(p.returncode, 0, p.stderr.decode(errors="replace"))

    @unittest.skipUnless(os.name == "nt", "requires a Windows console")
    def test_nul_stdin_with_console_stderr(self):
        if not WINDOWS_CONSOLE:
            return self.run_in_new_console()
        import ctypes
        from ctypes import wintypes
        import msvcrt

        class Coord(ctypes.Structure):
            _fields_ = [("x", wintypes.SHORT), ("y", wintypes.SHORT)]

        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        create = kernel.CreateConsoleScreenBuffer
        create.restype = wintypes.HANDLE
        screen = create(0xC0000000, 0, None, 1, None)
        if screen == wintypes.HANDLE(-1).value:
            raise ctypes.WinError(ctypes.get_last_error())
        read = kernel.ReadConsoleOutputCharacterW
        read.argtypes = (wintypes.HANDLE, wintypes.LPWSTR, wintypes.DWORD,
                         Coord, ctypes.POINTER(wintypes.DWORD))
        text = ctypes.create_unicode_buffer(5)
        count = wintypes.DWORD()
        with os.fdopen(msvcrt.open_osfhandle(screen, os.O_BINARY), "wb", 0) as terminal:
            p = subprocess.run([CLI, "69"], cwd=self.cwd, stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=terminal, timeout=5)
            self.assertEqual((p.returncode, p.stdout), (0, b""))
            self.assertTrue(read(screen, text, 4, Coord(), ctypes.byref(count)),
                            ctypes.get_last_error())
            self.assertEqual((count.value, text.value), (4, "    "))

    @unittest.skipUnless(os.name == "nt", "requires a Windows console")
    def test_repeated_ctrl_c_while_input_is_blocked(self):
        if not WINDOWS_CONSOLE:
            return self.run_in_new_console()
        import ctypes

        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        self.assertTrue(kernel.SetConsoleCtrlHandler(None, False), ctypes.get_last_error())
        p = self.pipe_process(stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        # Only the test driver ignores the events. The CLI has already started.
        self.assertTrue(kernel.SetConsoleCtrlHandler(None, True), ctypes.get_last_error())
        p.stdin.write(ONE + b"\n210200\n")
        self.assertEqual(p.stdout.read(1), b"\n")
        # Keep the CLI in a pipe read with no input to let it rearm a one-shot handler.
        for _ in range(4):
            self.assertTrue(kernel.GenerateConsoleCtrlEvent(0, 0), ctypes.get_last_error())
            with self.assertRaises(subprocess.TimeoutExpired):
                p.wait(timeout=0.15)
        out, err = p.communicate(b"\n" + PRINT + b"\n", timeout=5)
        self.assertEqual((p.returncode, out), (0, b"1\n"))
        self.assertRegex(err, rb"^(?:61020000\r?\n)+\Z")


if __name__ == "__main__":
    unittest.main()

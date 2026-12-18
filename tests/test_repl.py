"""End-to-end tests for 63 69. Run against both builds and installed CLIs."""
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import unittest

CLI = str(Path(sys.argv.pop(1)).resolve())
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

    @unittest.skipIf(os.name == "nt", "POSIX broken pipe")
    def test_broken_output_is_fatal(self):
        read, write = os.pipe()
        os.close(read)
        with os.fdopen(write, "wb") as closed:
            p = subprocess.run([CLI, "69"], input=VALUE + PRINT + b"\n",
                               stdout=closed, stderr=subprocess.PIPE, cwd=self.cwd, timeout=5)
        self.assertEqual((p.returncode, p.stderr), (1, b"20050000\n"))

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

    @unittest.skipIf(os.name == "nt", "requires a POSIX pseudo-terminal")
    def test_interactive_prompts_recovery_interrupt_and_eof(self):
        import pty
        import select
        import termios
        import time

        master, slave = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        attrs = termios.tcgetattr(slave)
        attrs[3] &= ~termios.ECHO
        attrs[1] &= ~termios.OPOST
        termios.tcsetattr(slave, termios.TCSANOW, attrs)
        p = subprocess.Popen([CLI, "69"], stdin=slave, stdout=slave, stderr=slave,
                             cwd=self.cwd)
        self.addCleanup(p.wait)
        self.addCleanup(p.kill)

        def expect(data):
            got = b""
            deadline = time.monotonic() + 10
            while len(got) < len(data):
                if not select.select([master], [], [], max(0, deadline - time.monotonic()))[0]:
                    self.fail((got, data, p.poll()))
                got += os.read(master, 4096)
            self.assertEqual(got, data)

        def send(line, response=b""):
            os.write(master, line + b"\n")
            expect(response + b"69> ")

        expect(b"69> ")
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


if __name__ == "__main__":
    unittest.main()

"""Verify the portable 63 64 listing and Charless diagnostics."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


SAMPLES = Path(__file__).resolve().parent
CLI = SAMPLES.parent / "63"


class Disassemble(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.cwd = Path(tmp.name)
        self.source = self.cwd / "例 64.63"

    def invoke(self, *args, listing=b"", error=b"", stdin=subprocess.DEVNULL,
               stdout=subprocess.PIPE):
        missing = str(self.cwd / "missing")
        result = subprocess.run(
            [str(CLI), "64", *args], cwd=self.cwd, stdin=stdin, stdout=stdout,
            stderr=subprocess.PIPE, timeout=5,
            env=dict(os.environ, PATH=missing, TMPDIR=missing, TEMP=missing, TMP=missing),
        )
        self.assertEqual(result.stderr, error + os.linesep.encode() if error else b"")
        self.assertEqual(result.returncode, int(bool(error)))
        if stdout == subprocess.PIPE:
            self.assertEqual(result.stdout, listing)

    def listing(self, raw, expected=b"", **kwargs):
        self.source.write_bytes(raw)
        self.invoke(self.source.name, listing=expected, **kwargs)
        self.assertEqual(self.source.read_bytes(), raw)
        self.assertEqual(list(self.cwd.iterdir()), [self.source])

    def test_addition_sample(self):
        self.listing((SAMPLES / "002.63").read_bytes(),
                     b"0000  PUSH 1\n0014  PUSH 1\n0028  ADD\n0035  PRINT\n")

    def test_strings_escape_nonprintable_bytes_and_delimiters(self):
        self.listing(b"010200" b"265" b"210" b"10" b"213" b"19" b"234" b"292" b"3255" b"3127" b"200",
                     b'0000  PRINT_STRING "A\\n\\0\\r\\t\\\"\\\\\\xFF\\x7F"\n')
        self.listing(b"010200200", b'0000  PRINT_STRING ""\n')

    def test_large_decimal_and_variable_ids(self):
        digits = b"00" + b"9" * 5000
        self.listing(b"500200990" + digits + b"200", b"0000  PUSH " + digits + b"\n")
        self.listing(b"5102009900255200511200990000200",
                     b"0000  STORE 255\n0016  LOAD 0\n")

    def test_stack_heap_io_and_comparison_opcodes(self):
        self.listing(
            b"030200040200100200101200102200210200501200"
            b"520200521200522200523200524200601200602200603200604200"
            b"800200801200802200803200804200805200",
            b"0000  PRINT_HEAP_STRING\n0006  PRINT_CHAR\n0012  READ_CHAR\n"
            b"0018  READ_INT\n0024  READ_STRING\n0030  NEWLINE\n0036  POP\n"
            b"0042  MALLOC\n0048  FREE\n0054  REALLOC\n0060  STORE_INDIRECT\n"
            b"0066  LOAD_INDIRECT\n0072  SUB\n0078  MUL\n0084  DIV\n0090  MOD\n"
            b"0096  EQS\n0102  EQN\n0108  GT\n0114  LT\n0120  GTE\n0126  LTE\n",
        )

    def test_source_addresses_include_comments_and_eof(self):
        self.listing(b"7002009900030200" b"901200x901200\n" b"000200"
                     b"7012009900000200" b"7022009900070200\r\n",
                     b"0000  JUMP 0030\n0030  HALT\n0036  JZ 0000\n0052  JNZ 0070\n")

    def test_wide_addresses_with_utf8_and_crlf(self):
        line = "900200 例".encode() + b"a" * 9988 + b"\r\n"
        self.listing(line + b"70020099010017200", b"10000  JUMP 10017\n")

    def test_only_explicit_halt_is_listed(self):
        for raw, expected in [(b"", b""), (b"900200 comment", b""),
                              (b"000", b"0000  HALT\n")]:
            with self.subTest(raw=raw):
                self.listing(raw, expected)

    def test_invalid_source_has_no_partial_listing(self):
        for raw, diagnostic in [(b"0002005009901200", b"320050010"),
                                (b"0002007002009901200", b"47007007"),
                                (b"000200901200x", b"39019017")]:
            with self.subTest(raw=raw):
                self.listing(raw, error=diagnostic)

    def test_input_and_loop_are_never_executed(self):
        with tempfile.TemporaryFile() as data:
            data.write(b"42\n")
            data.seek(0)
            self.listing(b"1012007002009900200", b"0000  READ_INT\n0006  JUMP 0000\n", stdin=data)
            self.assertEqual(data.read(), b"42\n")

    def test_source_only_arguments(self):
        self.source = self.cwd / "64.63"
        self.listing(b"000", b"0000  HALT\n")
        for args, error in [((), b"10010000"), (("missing.63",), b"20010000"),
                            (("file.txt",), b"10630000"), (("64.63", "b.63"), b"10020000"),
                            (("77", "64.63"), b"10020000"),
                            (("64.63", "b.63", "-s"), b"10050000"),
                            (("64.63", "b.63", "-o", "out"), b"10050000"),
                            (("64.63", "b.s"), b"10050000")]:
            with self.subTest(args=args):
                self.invoke(*args, error=error)

    @unittest.skipUnless(os.name == "posix" and Path("/dev/full").exists(), "requires /dev/full")
    def test_output_failure_returns_numeric_diagnostic(self):
        with open("/dev/full", "wb") as output:
            self.listing(b"000", error=b"20050000", stdout=output)


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        CLI = Path(sys.argv.pop(1)).resolve()
    unittest.main()

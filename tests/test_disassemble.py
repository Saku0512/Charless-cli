"""Verify the portable 63 64 listing and Charless diagnostics."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

if os.name == "posix":
    import fcntl
    import resource


SAMPLES = Path(__file__).resolve().parent
CLI = SAMPLES.parent / "63"
LIMIT_FAILURE_CLI = None


class Disassemble(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.cwd = Path(tmp.name)
        self.source = self.cwd / "例 64.63"

    def invoke(self, *args, listing=b"", error=b"", stdin=subprocess.DEVNULL,
               stdout=subprocess.PIPE, stderr=subprocess.PIPE, file_limit=None, cli=None):
        def limit_output():
            resource.setrlimit(resource.RLIMIT_FSIZE, (file_limit, file_limit))

        missing = str(self.cwd / "missing")
        result = subprocess.run(
            [str(cli or CLI), "64", *args], cwd=self.cwd, stdin=stdin, stdout=stdout,
            stderr=stderr, timeout=5,
            preexec_fn=limit_output if file_limit is not None else None,
            env=dict(os.environ, PATH=missing, TMPDIR=missing, TEMP=missing, TMP=missing),
        )
        if stderr == subprocess.PIPE:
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

    def test_argument_errors_protect_all_input_candidates(self):
        raw = b"000"
        self.source.write_bytes(raw)
        alias = self.cwd / "diagnostics"
        os.link(self.source, alias)
        other = self.cwd / "other.63"
        other.write_bytes(b"210200")
        for args, code in [((self.source.name, "-s"), b"10050000"),
                           (("-o", self.source.name), b"10050000"),
                           ((self.source.name, other.name), b"10020000"),
                           ((other.name, self.source.name), b"10020000"),
                           ((alias.name,), b"10630000")]:
            with self.subTest(args=args):
                with self.source.open("ab") as err:
                    self.invoke(*args, stderr=err, error=code)
                self.assertEqual(self.source.read_bytes(), raw)
                with alias.open("r+b") as out:
                    self.invoke(*args, stdout=out, stderr=subprocess.STDOUT, error=code)
                self.assertEqual(self.source.read_bytes(), raw)
                with tempfile.TemporaryFile() as err:
                    self.invoke(*args, stderr=err, error=code)
                    err.seek(0)
                    self.assertEqual(err.read(), code + os.linesep.encode())

    @unittest.skipUnless(os.name == "posix", "POSIX file permissions")
    def test_unreadable_input_preserved_on_open_failure(self):
        raw = b"000"
        self.source.write_bytes(raw)
        alias = self.cwd / "alias"
        alias.symlink_to(self.source)
        self.source.chmod(0o200)
        try:
            if os.access(self.source, os.R_OK):
                self.skipTest("user can read write-only files")
            with alias.open("ab") as out:
                self.invoke(self.source.name, stdout=out, stderr=subprocess.STDOUT, error=b"20010000")
            with tempfile.TemporaryFile() as err:
                self.invoke(self.source.name, stderr=err, error=b"20010000")
                err.seek(0)
                self.assertEqual(err.read(), b"20010000\n")
        finally:
            self.source.chmod(0o600)
        self.assertEqual(self.source.read_bytes(), raw)

    @unittest.skipUnless(os.name == "posix", "POSIX diagnostic signals")
    def test_closed_diagnostic_pipe_keeps_failure_status(self):
        self.source.write_bytes(b"0002005009901200")
        for args, code in [((), b"10010000"), (("missing.63",), b"20010000"),
                           ((self.source.name,), b"320050010"), ((self.source.name, "-s"), b"10050000")]:
            with self.subTest(args=args):
                reader, writer = os.pipe()
                os.close(reader)
                with os.fdopen(writer, "wb") as err:
                    self.invoke(*args, stderr=err, error=code)

    @unittest.skipUnless(os.name == "posix", "POSIX file size limits")
    def test_diagnostic_requires_space_for_the_entire_line(self):
        self.source.write_bytes(b" " * 10000 + b"5009901200")
        dest = self.cwd / "diagnostics"
        prefix = b"keep"
        for args, line in [((), b"10010000\n"), (("missing.63",), b"20010000\n"),
                           ((self.source.name,), b"320050010004\n")]:
            for mode, offset in [("ab", len(prefix)), ("r+b", 1)]:
                for available in (0, len(line) - 1, len(line)):
                    with self.subTest(args=args, mode=mode, available=available):
                        dest.write_bytes(prefix)
                        with dest.open(mode) as err:
                            err.seek(0 if mode == "ab" else offset)
                            self.invoke(*args, stderr=err, file_limit=offset + available, error=line[:-1])
                        expected = prefix if available < len(line) else prefix[:offset] + line
                        self.assertEqual(dest.read_bytes(), expected)

    @unittest.skipUnless(os.name == "posix", "POSIX file size limits")
    def test_listing_and_diagnostics_have_independent_file_positions(self):
        self.source.write_bytes(b"000")
        listing = self.cwd / "listing"
        log = self.cwd / "error.log"
        # An 11-byte HALT line cannot fit. A 9-byte diagnostic just fits
        # the independent log, unless its prefix has already used a byte.
        for prefix in (b"", b"x"):
            listing.write_bytes(b"keep")
            log.write_bytes(prefix)
            with listing.open("ab") as out, log.open("ab") as err:
                self.invoke(self.source.name, stdout=out, stderr=err, file_limit=9, error=b"20050000")
            self.assertEqual(listing.read_bytes(), b"keep")
            self.assertEqual(log.read_bytes(), prefix or b"20050000\n")

    def test_input_cannot_be_its_own_output(self):
        original = b"000"
        self.source.write_bytes(original)
        alias = self.cwd / "listing"
        os.link(self.source, alias)
        for path in (self.source, alias):
            for mode in ("ab", "r+b"):
                with self.subTest(path=path.name, mode=mode):
                    self.source.write_bytes(original)
                    with path.open(mode) as out:
                        self.invoke(self.source.name, stdout=out, error=b"20060000")
                    self.assertEqual(self.source.read_bytes(), original)
        self.invoke(self.source.name, listing=b"0000  HALT\n")
        self.source.write_bytes(b"0002005009901200")
        with alias.open("ab") as out:
            self.invoke(self.source.name, stdout=out, error=b"320050010")
        self.assertEqual(self.source.read_bytes(), b"0002005009901200")

    def test_merged_diagnostics_cannot_modify_input(self):
        self.source.write_bytes(b"")
        alias = self.cwd / "alias"
        os.link(self.source, alias)
        for raw, error in [(b"000", b"20060000"), (b"0002005009901200", b"320050010"),
                           (b"000\x00", b"30010004")]:
            for path in (self.source, alias):
                with self.subTest(path=path.name, raw=raw):
                    self.source.write_bytes(raw)
                    with path.open("ab") as out:
                        self.invoke(self.source.name, stdout=out, stderr=subprocess.STDOUT,
                                    error=error)
                    self.assertEqual(self.source.read_bytes(), raw)

    def test_stderr_alone_aliases_input(self):
        self.source.write_bytes(b"000")
        with self.source.open("r+b") as err:
            self.invoke(self.source.name, stderr=err, listing=b"0000  HALT\n")
        self.assertEqual(self.source.read_bytes(), b"000")
        raw = b"0002005009901200"
        self.source.write_bytes(raw)
        with self.source.open("r+b") as err:
            self.invoke(self.source.name, stderr=err, error=b"320050010")
        self.assertEqual(self.source.read_bytes(), raw)

    def test_diagnostics_still_reach_safe_destinations(self):
        raw = b"0002005009901200"
        self.source.write_bytes(raw)
        dest = self.cwd / "diagnostics"
        expected = b"320050010" + os.linesep.encode()
        with dest.open("wb") as err:
            self.invoke(self.source.name, stderr=err, error=b"320050010")
        self.assertEqual(dest.read_bytes(), expected)
        with dest.open("wb") as out:
            self.invoke(self.source.name, stdout=out, stderr=subprocess.STDOUT, error=b"320050010")
        self.assertEqual(dest.read_bytes(), expected)
        self.invoke(self.source.name, listing=expected, stderr=subprocess.STDOUT, error=b"320050010")

    def test_independent_file_output(self):
        self.source.write_bytes(b"000")
        dest = self.cwd / "listing"
        with dest.open("wb") as out:
            self.invoke(self.source.name, stdout=out)
            self.invoke(self.source.name, stdout=out)
        self.assertEqual(dest.read_bytes(), b"0000  HALT\n" * 2)

    @unittest.skipUnless(os.name == "posix", "POSIX file locks")
    def test_busy_output_fails_without_writing(self):
        self.source.write_bytes(b"000")
        dest = self.cwd / "listing"
        dest.write_bytes(b"keep")
        with dest.open("ab") as out:
            # A child inheriting this same open file description must still
            # respect the parent's process-owned record lock.
            fcntl.lockf(out, fcntl.LOCK_EX | fcntl.LOCK_NB)
            self.invoke("missing.63", stdout=out, stderr=subprocess.STDOUT, error=b"20010000")
            self.invoke("-o", stdout=out, stderr=subprocess.STDOUT, error=b"10050000")
            for limit in (None, 15):
                self.invoke(self.source.name, stdout=out, error=b"20050000", file_limit=limit)
                self.invoke(self.source.name, stdout=out, stderr=subprocess.STDOUT,
                            error=b"20050000", file_limit=limit)
            self.assertEqual(out.tell(), 4)
            fcntl.lockf(out, fcntl.LOCK_UN)
            self.invoke(self.source.name, stdout=out, file_limit=15)
        self.assertEqual(dest.read_bytes(), b"keep0000  HALT\n")

    @unittest.skipUnless(os.name == "nt", "Windows byte-range locks")
    def test_windows_busy_output_fails_without_writing(self):
        import msvcrt

        self.source.write_bytes(b"000")
        dest = self.cwd / "listing"
        dest.write_bytes(b"keep")
        with dest.open("r+b") as holder, dest.open("ab") as out:
            # Lock a byte outside the write range to check whole-file exclusion.
            msvcrt.locking(holder.fileno(), msvcrt.LK_NBLCK, 1)
            self.invoke("missing.63", stdout=out, stderr=subprocess.STDOUT, error=b"20010000")
            self.invoke("-o", stdout=out, stderr=subprocess.STDOUT, error=b"10050000")
            self.invoke(self.source.name, stdout=out, error=b"20050000")
            self.invoke(self.source.name, stdout=out, stderr=subprocess.STDOUT, error=b"20050000")
            msvcrt.locking(holder.fileno(), msvcrt.LK_UNLCK, 1)
            self.invoke(self.source.name, stdout=out)
        self.assertEqual(dest.read_bytes(), b"keep0000  HALT\n")

    @unittest.skipUnless(os.name == "posix", "POSIX file locks")
    def test_diagnostics_respect_locks_even_before_output(self):
        dest = self.cwd / "listing"
        dest.write_bytes(b"keep")
        alias = self.cwd / "alias"
        os.link(dest, alias)
        with dest.open("ab") as out, alias.open("ab") as err:
            fcntl.lockf(out, fcntl.LOCK_EX | fcntl.LOCK_NB)
            self.source.write_bytes(b"000")
            self.invoke(self.source.name, stdout=out, stderr=err, error=b"20050000")
            self.source.write_bytes(b"0002005009901200")
            self.invoke(self.source.name, stdout=out, stderr=subprocess.STDOUT, error=b"320050010")
            self.invoke(self.source.name, stderr=err, error=b"320050010")
        self.assertEqual(dest.read_bytes(), b"keep")

    @unittest.skipUnless(os.name == "posix", "POSIX file size limits")
    def test_merged_diagnostic_does_not_fill_rejected_output(self):
        self.source.write_bytes(b"000")
        dest = self.cwd / "listing"
        with dest.open("wb") as out:
            self.invoke(self.source.name, stdout=out, stderr=subprocess.STDOUT,
                        error=b"20050000", file_limit=8)
        self.assertEqual(dest.read_bytes(), b"")

    @unittest.skipUnless(os.name == "posix", "POSIX concurrent append")
    def test_concurrent_append_keeps_one_complete_listing(self):
        count = 100000
        self.source.write_bytes(b"010200" + b"3255" * count + b"200")
        expected = b'0000  PRINT_STRING "' + b"\\xFF" * count + b'"\n'
        dest = self.cwd / "listing"
        prefix = b"keep"
        dest.write_bytes(prefix)

        def limit():
            cap = len(prefix) + len(expected) + 1024
            resource.setrlimit(resource.RLIMIT_FSIZE, (cap, cap))

        def start():
            with dest.open("ab") as out:
                return subprocess.Popen([str(CLI), "64", self.source.name], cwd=self.cwd,
                                        stdout=out, stderr=subprocess.PIPE, preexec_fn=limit)

        with start() as first, start() as second:
            results = [(p.wait(timeout=10), p.stderr.read()) for p in (first, second)]
        self.assertCountEqual(results, [(0, b""), (1, b"20050000\n")])
        self.assertEqual(dest.read_bytes(), prefix + expected)

    def test_unidentified_regular_diagnostic_sink_fails_closed(self):
        if LIMIT_FAILURE_CLI is None:
            self.skipTest("requires the file identity failure test binary")
        original = b"5009901200"
        self.source.write_bytes(original)
        with self.source.open("ab") as err:
            p = subprocess.run([str(LIMIT_FAILURE_CLI), "66", "77", str(self.source)],
                               stdout=subprocess.PIPE, stderr=err, timeout=5,
                               env=dict(os.environ, CHARLESS_TEST_UNKNOWN_IDENTITY="1"))
        self.assertEqual((p.returncode, p.stdout), (1, b""))
        self.assertEqual(self.source.read_bytes(), original)

    def test_limit_lookup_failure(self):
        if LIMIT_FAILURE_CLI is None:
            self.skipTest("requires the getrlimit failure test binary")
        self.source.write_bytes(b"000")
        dest = self.cwd / "listing"
        dest.write_bytes(b"keep")
        with dest.open("ab") as out:
            self.invoke(self.source.name, stdout=out, error=b"20050000", cli=LIMIT_FAILURE_CLI)
        self.assertEqual(dest.read_bytes(), b"keep")
        self.invoke(self.source.name, listing=b"0000  HALT\n", cli=LIMIT_FAILURE_CLI)
        with dest.open("ab") as err:
            self.invoke("missing.63", stderr=err, error=b"20010000", cli=LIMIT_FAILURE_CLI)
        self.assertEqual(dest.read_bytes(), b"keep")
        self.source.write_bytes(b"")
        with dest.open("ab") as out:
            self.invoke(self.source.name, stdout=out, error=b"20050000", cli=LIMIT_FAILURE_CLI)

    @unittest.skipUnless(os.name == "posix" and Path("/dev/full").exists(), "requires /dev/full")
    def test_output_failure_returns_numeric_diagnostic(self):
        with open("/dev/full", "wb") as output:
            self.listing(b"000", error=b"20050000", stdout=output)

    @unittest.skipUnless(os.name == "posix", "POSIX file size limits")
    def test_file_limit_rejects_whole_listing_before_first_byte(self):
        dest = self.cwd / "listing"
        for raw, limit in [(b"000", 8), (b"210200" * 3000, 16384),
                           (b"500200990" + b"9" * 20000 + b"200", 8192)]:
            with self.subTest(size=len(raw)):
                self.source.write_bytes(raw)
                with dest.open("wb") as out:
                    self.invoke(self.source.name, stdout=out, file_limit=limit, error=b"20050000")
                self.assertEqual(dest.stat().st_size, 0)
                self.assertEqual(self.source.read_bytes(), raw)

    @unittest.skipUnless(os.name == "posix", "POSIX file size limits")
    def test_file_limit_uses_encoded_length_and_actual_write_position(self):
        raw = b"010200325521010200" b"7002009900200"
        expected = b'0000  PRINT_STRING "\\xFF\\n\\0"\n0018  JUMP 0000\n'
        self.source.write_bytes(raw)
        dest = self.cwd / "listing"
        prefix = b"keep"
        for mode, offset in [("ab", len(prefix)), ("r+b", 1)]:
            for short in (True, False):
                with self.subTest(mode=mode, short=short):
                    dest.write_bytes(prefix)
                    with dest.open(mode) as out:
                        out.seek(0 if mode == "ab" else offset)
                        self.invoke(self.source.name, stdout=out,
                                    file_limit=offset + len(expected) - short,
                                    error=b"20050000" if short else b"")
                    self.assertEqual(dest.read_bytes(), prefix if short else prefix[:offset] + expected)

    @unittest.skipUnless(os.name == "posix", "POSIX file size limits")
    def test_file_limit_ignores_pipes_and_allows_empty_listing(self):
        self.listing(b"000", b"0000  HALT\n", file_limit=0)
        with tempfile.TemporaryFile() as out:
            self.listing(b"", stdout=out, file_limit=0)
            self.listing(b"0002005009901200", stdout=out, file_limit=0, error=b"320050010")
            self.assertEqual(out.tell(), 0)

    @unittest.skipUnless(os.name == "posix", "POSIX closed pipe")
    def test_closed_pipe_reports_write_error(self):
        for raw in (b"000", b"010200" + b"3255" * 10000 + b"200"):
            with self.subTest(size=len(raw)):
                reader, writer = os.pipe()
                os.close(reader)
                with os.fdopen(writer, "wb") as out:
                    self.listing(raw, stdout=out, error=b"20050000")


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        CLI = Path(sys.argv.pop(1)).resolve()
    if len(sys.argv) > 1 and sys.argv[1] == "--limit-failure-cli":
        del sys.argv[1]
        LIMIT_FAILURE_CLI = Path(sys.argv.pop(1)).resolve()
    unittest.main()

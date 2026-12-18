"""Check the numeric syntax command on native and VM-only installations."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


SAMPLES = Path(__file__).resolve().parent
CLI = SAMPLES.parent / "63"
NATIVE = False
EOL = os.linesep.encode()


class Check(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.cwd = Path(tmp.name)
        self.source = self.cwd / "例 63.63"

    def run_cli(self, *args, stdin=subprocess.DEVNULL):
        # No toolchain on PATH and no usable temporary output directory.
        missing = str(self.cwd / "missing")
        result = subprocess.run(
            [str(CLI), *args], cwd=self.cwd, stdin=stdin, capture_output=True,
            env=dict(os.environ, PATH=missing, TMPDIR=missing, TEMP=missing, TMP=missing),
            timeout=5,
        )
        self.assertEqual(result.stdout, b"")
        return result

    def invoke(self, *args, error=b"", stdin=subprocess.DEVNULL):
        result = self.run_cli(*args, stdin=stdin)
        self.assertEqual(result.stderr, error + EOL if error else b"")
        self.assertEqual(result.returncode, 1 if error else 0)

    def check(self, raw, error=b"", **kwargs):
        self.source.write_bytes(raw)
        before = self.source.stat()
        self.invoke("63", self.source.name, error=error, **kwargs)
        after = self.source.stat()
        self.assertEqual((before.st_ino, before.st_mtime_ns), (after.st_ino, after.st_mtime_ns))
        self.assertEqual(self.source.read_bytes(), raw)
        self.assertEqual(list(self.cwd.iterdir()), [self.source])

    def test_samples(self):
        for n in range(1, 8):
            with self.subTest(sample=n):
                self.check((SAMPLES / f"{n:03}.63").read_bytes())

    def test_valid(self):
        for raw in (b"", b"900200 comment", b"000200901200x901200",
                    b"70020099014200", b"70020099014200000",  # EOF and explicit HALT
                    b"500200990" + b"9" * 5000 + b"200",
                    b"7002009900200"):  # would loop forever
            with self.subTest(prefix=raw[:20]):
                self.check(raw)

    def test_does_not_consume_stdin(self):
        with tempfile.TemporaryFile() as data:
            data.write(b"42\n")
            data.seek(0)
            self.check(b"101200020200", stdin=data)
            self.assertEqual(data.read(), b"42\n")

    def test_read_only(self):
        self.source.write_bytes(b"010200265200")
        try:
            self.source.chmod(0o400)
            if os.name == "posix":
                self.cwd.chmod(0o500)
            self.invoke("63", self.source.name)
        finally:
            if os.name == "posix":
                self.cwd.chmod(0o700)
            self.source.chmod(0o600)
        self.assertEqual(list(self.cwd.iterdir()), [self.source])
        self.assertEqual(self.source.read_bytes(), b"010200265200")

    def test_runtime_only(self):
        for raw, error in [(b"101200", b"61011011"), (b"020200", b"50020201"),
                           (b"50020099012005002009900200603200", b"660360327")]:
            with self.subTest(raw=raw):
                self.check(raw)
                self.invoke("72", self.source.name, error=error)

    def test_diagnostics(self):
        for raw, error in [
            (b"5009901200", b"32005004"),
            (b"123200", b"40001231"),
            (b"5102001", b"39905107"),
            (b"511200990256200", b"525651110"),
            (b"901200 x", b"39019011"),
            (b"000200123200", b"40001237"),
            (b"000\x00", b"30010004"),
            ("900200 例\r\n500".encode(), b"320050016"),
            (b"0002007002009901200", b"47007007"),
            (b"701200990999200", b"47007011"),
            (b"70220099013200", b"47007021"),
        ]:
            with self.subTest(raw=raw):
                self.check(raw, error)
                if NATIVE:
                    # Use the compiler front end without invoking the assembler.
                    self.invoke("-s", self.source.name, error=error)
                    self.assertEqual(list(self.cwd.iterdir()), [self.source])

    def test_arguments(self):
        self.source = self.cwd / "63.63"
        self.check(b"000")
        for args, error in [
            ([], b"10010000"), (["63.63", "b.63"], b"10020000"),
            (["77", "63.63"], b"10020000"), (["-s", "63.63"], b"10050000"),
            (["63.63", "-o", "out"], b"10050000"),
            (["63.63", "b.63", "-s"], b"10050000"),
            (["63.63", "b.63", "-o", "out"], b"10050000"),
            (["a.s"], b"10050000"),
            (["63.63", "a.s"], b"10050000"), (["a.s", "63.63"], b"10050000"),
            (["a.txt"], b"10630000"), (["missing.63"], b"20010000"),
        ]:
            with self.subTest(args=args):
                self.invoke("63", *args, error=error)
        for mode in ("check", "063", "0x63", "63x"):
            # Native treats an unknown selector as a filename. VM-only rejects the mode.
            with self.subTest(mode=mode):
                result = self.run_cli(mode, "63.63")
                self.assertEqual(result.returncode, 1)
                self.assertIn(result.stderr, (b"10020000" + EOL, b"10050000" + EOL))
        self.assertEqual(list(self.cwd.iterdir()), [self.source])
        if NATIVE:
            subprocess.run([str(CLI), "63.63"], cwd=self.cwd, check=True,
                           capture_output=True, timeout=30)
            binary = "63.out.exe" if os.name == "nt" else "63.out"
            self.assertTrue((self.cwd / binary).is_file())

    @unittest.skipUnless(os.name == "nt", "Windows path resolution")
    def test_windows_long_paths(self):
        # Exceed MAX_PATH without exceeding the length limit of any component.
        parent = self.cwd / ("a" * 140) / ("b" * 140)
        missing = str(parent / "missing.63")
        for args in [("63",), ("66",), ("66", "77"), ("72",), (), ("-s",)]:
            with self.subTest(args=args):
                self.invoke(*args, missing, error=b"20010000")

        self.source.write_bytes(b"000")
        self.invoke(self.source.name, "-o", str(parent / "out.exe"), error=b"20020000")
        self.assertEqual(self.source.read_bytes(), b"000")
        self.assertEqual(list(self.cwd.iterdir()), [self.source])

    @unittest.skipUnless(os.name == "posix", "POSIX file types")
    def test_input_types(self):
        pipe = self.cwd / "pipe.63"
        os.mkfifo(pipe)
        self.invoke("63", pipe.name, error=b"20040000")
        self.source.mkdir()
        self.invoke("63", self.source.name, error=b"20040000")


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        CLI = Path(sys.argv.pop(1)).resolve()
    if "--native" in sys.argv:
        sys.argv.remove("--native")
        NATIVE = True
    unittest.main()

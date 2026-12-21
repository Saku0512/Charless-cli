"""Check the numeric syntax command on native and VM-only installations."""
import os
import stat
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
            (b"0102003256200", b"30640108"),
            (b"0002000102003999200", b"306401014"),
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

    def test_invalid_byte_rejected_by_all_source_commands(self):
        error = b"306401020"
        for invalid in (b"3256", b"3999", b"9000000256", b"9999999999"):
            raw = b"010200265200010200" + invalid + b"200"
            self.source.write_bytes(raw)
            for mode in ("63", "64", "66", "72"):
                with self.subTest(mode=mode, invalid=invalid):
                    self.invoke(mode, self.source.name, error=error)
                    self.assertEqual(self.source.read_bytes(), raw)
            if NATIVE:
                self.invoke("-s", self.source.name, error=error)
                self.assertEqual(list(self.cwd.iterdir()), [self.source])
            # Even an earlier output instruction must not run before validation.
            with tempfile.TemporaryFile() as stdin:
                stdin.write(raw + b"\n")
                stdin.seek(0)
                proc = self.run_cli("69", stdin=stdin)
            self.assertEqual(proc.returncode, 0)
            self.assertEqual(proc.stderr, error + EOL)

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

    def test_readonly_output_aliases(self):
        valid = b"5002009901200020200"
        invalid = b"5009901200"
        collision = b"700200990198200" + b"901200" + b"x" * 171 + b"901200"
        self.source.write_bytes(valid)
        alias = self.cwd / "alias.63"
        os.link(self.source, alias)
        paths = [self.source, alias]
        if os.name == "posix":
            symlink = self.cwd / "symlink.63"
            symlink.symlink_to(self.source)
            paths.append(symlink)
        for path in paths:
            for mode in ("ab", "r+b"):
                for command, raw, stdout_error, parse_error, normal in (
                    ("63", valid, b"", b"", b""),
                    ("63", invalid, b"32005004", b"32005004", b""),
                    ("64", valid, b"20060000", b"", b"0000  PUSH 1\n0013  PRINT\n"),
                    ("64", invalid, b"32005004", b"32005004", b""),
                    ("66", valid, b"20060000", b"", b"5002009901200\n020200\n"),
                    ("66", invalid, b"32005004", b"32005004", b""),
                    ("66", collision, b"47017001", b"47017001", b""),
                ):
                    for redirect in ("stdout", "stderr", "merged"):
                        self.source.write_bytes(raw)
                        with self.subTest(path=path.name, mode=mode, command=command,
                                          redirect=redirect, raw=raw[:20]), path.open(mode) as output:
                            result = subprocess.run(
                                [str(CLI), command, self.source.name], cwd=self.cwd,
                                stdout=output if redirect != "stderr" else subprocess.PIPE,
                                stderr=(subprocess.STDOUT if redirect == "merged" else
                                        output if redirect == "stderr" else subprocess.PIPE),
                                timeout=5,
                            )
                            error = parse_error if redirect == "stderr" else stdout_error
                            self.assertEqual(self.source.read_bytes(), raw)
                            self.assertEqual(result.returncode, int(bool(error)))
                            if redirect == "stdout":
                                self.assertEqual(result.stderr, error + EOL if error else b"")
                            elif redirect == "stderr":
                                self.assertEqual(result.stdout, normal)

    def test_readonly_argument_errors_preserve_all_candidates(self):
        self.source.write_bytes(b"000")
        alias = self.cwd / "alias.txt"
        os.link(self.source, alias)
        for command in ("63", "64", "66"):
            for args, error in (
                (("-o", self.source.name), b"10050000"),
                (("missing.63", self.source.name), b"10020000"),
                ((alias.name,), b"10630000"),
                ((self.source.name, "-s"), b"10050000"),
            ):
                with self.subTest(command=command, args=args):
                    self.source.write_bytes(b"000")
                    with alias.open("ab") as err:
                        result = subprocess.run([str(CLI), command, *args], cwd=self.cwd,
                                                stdout=subprocess.PIPE, stderr=err, timeout=5)
                    self.assertEqual((result.returncode, result.stdout), (1, b""))
                    self.assertEqual(self.source.read_bytes(), b"000")
                    # The same diagnostic must still reach an independent file.
                    with tempfile.TemporaryFile() as err:
                        result = subprocess.run([str(CLI), command, *args], cwd=self.cwd,
                                                stdout=subprocess.PIPE, stderr=err, timeout=5)
                        err.seek(0)
                        self.assertEqual(err.read(), error + EOL)
                    self.assertEqual(result.returncode, 1)

    @unittest.skipUnless(os.name == "posix", "POSIX unreadable input")
    def test_readonly_open_errors_preserve_input(self):
        self.source.write_bytes(b"000")
        alias = self.cwd / "alias"
        alias.symlink_to(self.source)
        self.source.chmod(0o200)
        try:
            if os.access(self.source, os.R_OK):
                self.skipTest("user can read write-only files")
            for command in ("63", "64", "66"):
                with self.subTest(command=command), alias.open("ab") as err:
                    result = subprocess.run([str(CLI), command, self.source.name],
                                            cwd=self.cwd, stdout=subprocess.PIPE,
                                            stderr=err, timeout=5)
                    self.assertEqual((result.returncode, result.stdout), (1, b""))
        finally:
            self.source.chmod(0o600)
        self.assertEqual(self.source.read_bytes(), b"000")

    @unittest.skipUnless(os.name == "posix", "POSIX closed descriptors")
    def test_readonly_closed_descriptors(self):
        for command in ("63", "64", "66"):
            for raw, descriptor in ((b"000", 1), (b"5009901200", 2)):
                with self.subTest(command=command, raw=raw, descriptor=descriptor):
                    self.source.write_bytes(raw)
                    result = subprocess.run([str(CLI), command, self.source.name],
                                            cwd=self.cwd, capture_output=True, timeout=5,
                                            preexec_fn=lambda: os.close(descriptor))
                    success = command == "63" and descriptor == 1
                    self.assertEqual(result.returncode, 0 if success else 1)
                    self.assertEqual(result.stdout, b"")
                    self.assertEqual(result.stderr, b"20050000\n" if descriptor == 1 and not success else b"")
                    self.assertEqual(self.source.read_bytes(), raw)

    def test_input_types(self):
        directory = self.cwd / "directory.63"
        directory.mkdir()
        paths = [directory]
        if os.name == "posix":
            pipe = self.cwd / "pipe.63"
            os.mkfifo(pipe)
            link = self.cwd / "link.63"
            link.symlink_to(pipe)
            device = self.cwd / "device.63"
            device.symlink_to("/dev/null")
            paths.extend((pipe, link, device))
        commands = [("63",), ("64",), ("66",), ("72",)]
        if NATIVE:
            commands.extend(((), ("-s",)))
        for command in commands:
            for path in paths:
                with self.subTest(command=command, path=path.name):
                    # No writer will ever open the FIFO. run_cli has a strict timeout.
                    self.invoke(*command, path.name, error=b"20040000")
        self.assertTrue(directory.is_dir())
        if os.name == "posix":
            self.assertTrue(stat.S_ISFIFO(pipe.stat().st_mode))
            self.assertTrue(link.is_symlink())
            self.assertTrue(device.is_symlink())
        self.source.write_bytes(b"000")
        for command in ("63", "72"):
            self.invoke(command, self.source.name)
        if os.name == "posix":
            regular_link = self.cwd / "regular.63"
            regular_link.symlink_to(self.source)
            for command in ("63", "72"):
                self.invoke(command, regular_link.name)
        self.assertEqual(self.source.read_bytes(), b"000")

    @unittest.skipUnless(os.name == "nt", "Windows named pipes and devices")
    def test_windows_non_disk_input(self):
        import ctypes
        from ctypes import wintypes
        import uuid

        # A real named pipe with no client/writer. Never permit a stream read
        # from it, even if opening the pipe would itself succeed.
        kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        create = kernel.CreateNamedPipeW
        create.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD,
                           wintypes.DWORD, wintypes.DWORD, wintypes.DWORD,
                           wintypes.DWORD, wintypes.LPVOID]
        create.restype = wintypes.HANDLE
        kernel.CloseHandle.argtypes = [wintypes.HANDLE]
        pipe = r"\\.\pipe\charless-" + uuid.uuid4().hex + ".63"
        handle = create(pipe, 3, 0, 1, 4096, 4096, 0, None)
        self.assertNotEqual(handle, ctypes.c_void_p(-1).value)
        try:
            commands = [("63",), ("64",), ("66",), ("72",)]
            if NATIVE:
                commands.extend(((), ("-s",)))
            for command in commands:
                for path in (pipe, "NUL.63"):
                    with self.subTest(command=command, path=path):
                        result = self.run_cli(*command, path)
                        self.assertEqual(result.returncode, 1)
                        self.assertIn(result.stderr, (b"20010000" + EOL, b"20040000" + EOL))
        finally:
            kernel.CloseHandle(handle)

    def test_assembly_input_types(self):
        if not NATIVE:
            self.skipTest("native compiler required")
        directory = self.cwd / "directory.s"
        directory.mkdir()
        paths = [directory]
        if os.name == "posix":
            pipe = self.cwd / "pipe.s"
            os.mkfifo(pipe)
            link = self.cwd / "link.s"
            link.symlink_to(pipe)
            paths.extend((pipe, link))
        for path in paths:
            with self.subTest(path=path.name):
                self.invoke(path.name, error=b"20040000")


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        CLI = Path(sys.argv.pop(1)).resolve()
    if "--native" in sys.argv:
        sys.argv.remove("--native")
        NATIVE = True
    unittest.main()

"""Byte-exact runtime regressions for native, direct VM and REPL execution."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

CLI = str(Path(sys.argv.pop(1)).resolve())
NATIVE = sys.argv[1:2] == ["--native"]
if NATIVE:
    sys.argv.pop(1)
NL = b"\r\n" if os.name == "nt" else b"\n"
DEEP = (b"5002009901100000200510200990020050020099012005112009900200"
        b"50020099012006012005102009900200511200990020070220099032200020200000200")


class RuntimeIO(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.cwd = Path(tmp.name)

    def commands(self, source):
        (self.cwd / "test.63").write_bytes(source)
        if NATIVE:
            target = "test.exe" if os.name == "nt" else "test"
            result = subprocess.run([CLI, "test.63", "-o", target], cwd=self.cwd,
                                    capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stderr)
            yield [str(self.cwd / target)]
        yield [CLI, "72", "test.63"]

    def check(self, source, data, output, diagnostic=b"", repl_data=None):
        for command in self.commands(source):
            with self.subTest(command=command):
                p = subprocess.run(command, input=data, capture_output=True,
                                   cwd=self.cwd, timeout=30)
                self.assertEqual((p.returncode, p.stdout, p.stderr),
                                 (int(bool(diagnostic)), output,
                                  diagnostic + NL if diagnostic else b""))
        if repl_data is not None:
            p = subprocess.run([CLI, "69"], input=source + b"\n" + repl_data,
                               capture_output=True, cwd=self.cwd, timeout=30)
            self.assertEqual((p.returncode, p.stdout, p.stderr),
                             (0, output, diagnostic + NL if diagnostic else b""))

    @unittest.skipIf(os.name == "nt", "requires a POSIX nonblocking pipe")
    def test_read_error_is_not_token_eof(self):
        for source, token, op, output in [
                (b"101200020200", b"123", b"101", b"123\n"),
                (b"100200040200", b"297", b"100", b"a"),
                (b"102200030200", b"297", b"102", b"a\n")]:
            for command in self.commands(source):
                for terminated in (False, True):
                    with self.subTest(command=command, op=op, terminated=terminated):
                        read_fd, write_fd = os.pipe()
                        try:
                            os.set_blocking(read_fd, False)
                            # Keep the write end open, so exhausting the available
                            # bytes gives a real EAGAIN, NOT end of file.
                            os.write(write_fd, token + (b" " if terminated else b""))
                            p = subprocess.run(command, stdin=read_fd, capture_output=True,
                                               cwd=self.cwd, timeout=10)
                            expected = ((0, output, b"") if terminated else
                                        (1, b"", b"6101" + op + b"1\n"))
                            self.assertEqual((p.returncode, p.stdout, p.stderr), expected)
                        finally:
                            os.close(write_fd)
                            os.close(read_fd)

    def terminal_input(self, command, data, canonical=True, eol=None):
        import pty
        import termios
        import tty

        master, slave = pty.openpty()
        try:
            if not canonical:
                tty.setraw(slave)
            settings = termios.tcgetattr(slave)
            settings[3] &= ~termios.ECHO
            if eol is not None:
                settings[6][termios.VEOL] = eol
            termios.tcsetattr(slave, termios.TCSANOW, settings)
            with subprocess.Popen(command, stdin=slave, stdout=subprocess.PIPE,
                                  stderr=subprocess.PIPE, cwd=self.cwd) as p:
                try:
                    while data:
                        data = data[os.write(master, data):]
                    out, err = p.communicate(timeout=10)
                    return p.returncode, out, err
                finally:
                    if p.poll() is None:
                        p.kill()
        finally:
            os.close(master)
            os.close(slave)

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_canonical_terminal_rejects_ambiguous_records(self):
        for source, token, op, output in [
                (b"101200020200", b"9" * 4093, b"101", b"9" * 4093 + b"\n"),
                (b"100200040200", b"297".ljust(4093), b"100", b"a"),
                (b"102200030200", b"297".ljust(4093), b"102", b"a\n")]:
            for command in self.commands(source):
                for length in (4093, 4094, 4095, 5000):
                    data = token + token[-1:] * (length - len(token))
                    with self.subTest(command=command, op=op, length=length):
                        rc, out, err = self.terminal_input(command, data + b"\n")
                        if length == 4093:
                            self.assertEqual((rc, err), (0, b""))
                            self.assertEqual(out, output)
                        else:
                            self.assertEqual((rc, err), (1, b"6103" + op + b"1\n"))
                            self.assertEqual(out, b"")

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_canonical_terminal_multiple_tokens_and_veof(self):
        for command in self.commands(b"101200020200101200020200"):
            self.assertEqual(self.terminal_input(command, b"12 34\n"),
                             (0, b"12\n34\n", b""))
            self.assertEqual(self.terminal_input(command, b"12\n34\x04\x04"),
                             (0, b"12\n34\n", b""))
        for command in self.commands(b"101200020200"):
            # A VEOF record does not include the delimiter. A full edit
            # buffer still cannot be trusted.
            rc, out, err = self.terminal_input(command, b"9" * 5000 + b"\x04\x04")
            self.assertEqual((rc, err), (1, b"61031011\n"))
            self.assertEqual(out, b"")
            # The alternative canonical delimiter is also a whitespace
            # delimiter in Charless, with the same safe 4093-byte boundary.
            self.assertEqual(self.terminal_input(command, b"9" * 4093 + b"\t", eol=b"\t"),
                             (0, b"9" * 4093 + b"\n", b""))

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_literal_next_cannot_mask_a_truncated_numeric_token(self):
        # VEOL may be any byte; a literal-next quoted instance is ordinary
        # data, not the canonical delimiter. The driver hides that distinction.
        data = b"1" * 4094 + b"\x169" + b"2" * 100 + b"\x04\x04"
        for command in self.commands(b"101200020200"):
            rc, out, err = self.terminal_input(command, data, eol=b"9")
            self.assertEqual((rc, err), (1, b"61031011\n"))
            self.assertEqual(out, b"")

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux canonical terminal")
    def test_quoted_lf_and_veof_cannot_mask_a_truncated_record(self):
        # VLNEXT quotes LF, making it data rather than the record delimiter.
        # VEOF then publishes the silently truncated record, ending in LF.
        data = b"1" * 4094 + b"\x16\n" + b"2" * 100 + b"\x04\x04"
        for command in self.commands(b"101200020200"):
            with self.subTest(command=command):
                rc, out, err = self.terminal_input(command, data)
                self.assertEqual((rc, err), (1, b"61031011\n"))
                self.assertEqual(out, b"")

    @unittest.skipUnless(sys.platform.startswith("linux"), "Linux noncanonical terminal")
    def test_long_noncanonical_terminal_and_pipe_input_is_complete(self):
        data = b"9" * 5000 + b"\n"
        for command in self.commands(b"101200020200"):
            self.assertEqual(self.terminal_input(command, data, canonical=False),
                             (0, data, b""))
            p = subprocess.run(command, input=data, capture_output=True,
                               cwd=self.cwd, timeout=10)
            self.assertEqual((p.returncode, p.stdout, p.stderr), (0, data, b""))

    def test_encoded_character(self):
        source = b"100200040200"
        for token, output in [(b"297", b"a"), (b"10", b"\0"), (b"3255", b"\xff"),
                              (b"213", b"\r"), (b"210", b"\n"), (b"226", b"\x1a")]:
            self.check(source, token, output, repl_data=b" \t" + token + b"\r\n")
        for token in (b"297\0garbage", b"297\0", b"\0", b"297\x1a", b"297298",
                      b"0", b"9", b"31x1", b"3256", b"297x", b""):
            self.check(source, token + b"\n", b"", b"61011001",
                       repl_data=token + b"\n")

    def test_encoded_string_boundaries(self):
        source = b"102200030200"
        self.check(source, b"297"*341, b"a"*341 + b"\n",
                   repl_data=b"297"*341 + b"\n")
        for token in (b"297"*340 + b"3195", b"297"*341 + b"298",
                      b"297\0garbage", b"297\x1a", b"10x", b"297103256"):
            self.check(source, token + b"\n", b"", b"61011021",
                       repl_data=token + b"\n")
        self.check(source, b"29710298", b"a\n", repl_data=b"29710298")
        self.check(source, b"10", b"\n", repl_data=b"10")
        self.check(source, b"", b"", b"61011021", repl_data=b"")

    def test_token_is_not_split(self):
        source = b"102200030200100200040200"
        self.check(source, b"297"*341 + b"298\n", b"", b"61011021",
                   repl_data=b"297"*341 + b"298\n")
        self.check(source, b"\t\v\f\r\n" + b"297"*341 + b"\t298",
                   b"a"*341 + b"\nb", repl_data=b"297"*341 + b"\n298\n")
        self.check(source, b"297\n", b"a\n", b"610110013",
                   repl_data=b"297\n")

    def test_binary_stdout_and_numeric_diagnostics(self):
        self.check(b"01020021321021310226210200", b"", b"\r\n\r\0\x1a\n", repl_data=b"")
        self.check(b"100200040200"*4, b"213\r\n210\t10 226",
                   b"\r\n\0\x1a", repl_data=b"213\r\n210\r\n10\r\n226\r\n")
        self.check(b"5002009901200020200210200", b"", b"1\n\n", repl_data=b"")
        self.check(b"102200030200", b"297", b"a\n", repl_data=b"297")
        self.check(b"020200", b"", b"", b"50020201", repl_data=b"")
        self.check(b"0102001032559000000255200", b"", b"\0\xff\xff", repl_data=b"")

    def closed_streams(self, command, data=b"", *, missing_in=False, missing_out=False):
        # Use real closed descriptors on POSIX. Windows can substitute a
        # new console/default handle for a null STARTUPINFO handle; instead,
        # supply an inheritable non-file handle for each unusable stream.
        (self.cwd / "stdin").write_bytes(data)
        with (self.cwd / "stdin").open("rb") as inp, \
             (self.cwd / "stdout").open("wb") as out, \
             (self.cwd / "stderr").open("wb") as err:
            if os.name == "nt":
                import ctypes
                from ctypes import wintypes
                import msvcrt

                kernel = ctypes.WinDLL("kernel32", use_last_error=True)
                kernel.CreateEventW.argtypes = (ctypes.c_void_p, wintypes.BOOL,
                                                wintypes.BOOL, wintypes.LPCWSTR)
                kernel.CreateEventW.restype = wintypes.HANDLE
                kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
                kernel.CloseHandle.restype = wintypes.BOOL
                # An event can be inherited but cannot be read/written as a
                # file, pipe or console. Unlike NULL, it is not a request for
                # Windows to choose a substitute standard handle.
                event = kernel.CreateEventW(None, True, False, None)
                if not event:
                    raise ctypes.WinError(ctypes.get_last_error())
                try:
                    startup = subprocess.STARTUPINFO()
                    startup.dwFlags = subprocess.STARTF_USESTDHANDLES
                    handles = []
                    for name, file, missing in (("hStdInput", inp, missing_in),
                                                 ("hStdOutput", out, missing_out),
                                                 ("hStdError", err, False)):
                        handle = event if missing else msvcrt.get_osfhandle(file.fileno())
                        setattr(startup, name, handle)
                        os.set_handle_inheritable(handle, True)
                        handles.append(handle)
                    startup.lpAttributeList = {"handle_list": list(set(handles))}
                    options = dict(cwd=self.cwd, timeout=30, startupinfo=startup,
                                   creationflags=subprocess.CREATE_NO_WINDOW)

                    # Independently verify the child-side handles, not the
                    # parent-side STARTUPINFO values. Use a marker file so
                    # the probe does not read or write the standard streams.
                    marker = self.cwd / "std-handle-types"
                    marker.unlink(missing_ok=True)
                    probe = (
                        "import ctypes,sys; from ctypes import wintypes; "
                        "from pathlib import Path; "
                        "k=ctypes.WinDLL('kernel32'); "
                        "k.GetStdHandle.argtypes=(wintypes.DWORD,); "
                        "k.GetStdHandle.restype=wintypes.HANDLE; "
                        "k.GetFileType.argtypes=(wintypes.HANDLE,); "
                        "k.GetFileType.restype=wintypes.DWORD; "
                        "Path(sys.argv[1]).write_bytes(bytes(k.GetFileType("
                        "k.GetStdHandle(i & 0xffffffff)) for i in (-10,-11,-12)))"
                    )
                    verified = subprocess.run([sys.executable, "-c", probe, str(marker)], **options)
                    self.assertEqual(verified.returncode, 0, "standard-handle probe failed")
                    self.assertEqual(marker.read_bytes(),
                                     bytes((not missing_in, not missing_out, 1)))
                    p = subprocess.run(command, **options)
                finally:
                    kernel.CloseHandle(event)
            else:
                def close_descriptors():
                    if missing_in:
                        os.close(0)
                    if missing_out:
                        os.close(1)
                p = subprocess.run(command, cwd=self.cwd, timeout=30,
                                   stdin=inp, stdout=out, stderr=err,
                                   preexec_fn=close_descriptors)
        return (p.returncode, (self.cwd / "stdout").read_bytes(), (self.cwd / "stderr").read_bytes())

    def test_missing_streams_only_fail_when_used(self):
        for command in self.commands(b"5002009901200020200"):
            with self.subTest(command=command, stream="stdin"):
                self.assertEqual(self.closed_streams(command, missing_in=True),
                                 (0, b"1\n", b""))
            with self.subTest(command=command, stream="stdout"):
                self.assertEqual(self.closed_streams(command, missing_out=True),
                                 (1, b"", b"20050000" + NL))
        for command in self.commands(b"100200040200"):
            self.assertEqual(self.closed_streams(command, missing_in=True),
                             (1, b"", b"61011001" + NL))
        for source in (b"000200", b"010200200", b"5002009901200501200"):
            for command in self.commands(source):
                self.assertEqual(self.closed_streams(command, missing_in=True, missing_out=True),
                                 (0, b"", b""))
            self.assertEqual(self.closed_streams([CLI, "69"], source + b"\n", missing_out=True),
                             (0, b"", b""))
        self.assertEqual(self.closed_streams([CLI, "69"], b"210200\n", missing_out=True),
                         (1, b"", b"20050000" + NL))

    @unittest.skipUnless(Path("/dev/full").exists(), "requires /dev/full")
    def test_all_output_operations_report_failed_sink(self):
        for source, data in [(b"010200297200", b""),
                             (b"5002009901200020200", b""),
                             (b"102200030200", b"297"),
                             (b"100200040200", b"297"),
                             (b"210200", b""),
                             (b"010200" + b"297"*12000 + b"200", b"")]:
            for command in [*self.commands(source), [CLI, "69"]]:
                with self.subTest(op=source[:18], command=command), open("/dev/full", "wb") as sink:
                    payload = source + b"\n" + data + b"\n" if command[-1] == "69" else data
                    p = subprocess.run(command, input=payload, stdout=sink, stderr=subprocess.PIPE,
                                       cwd=self.cwd, timeout=30)
                    self.assertEqual((p.returncode, p.stderr), (1, b"20050000\n"))

    def test_broken_output_pipe(self):
        source = b"5002009901200020200"
        for command in [*self.commands(source), [CLI, "69"]]:
            fd, sink = os.pipe()
            os.close(fd)
            with os.fdopen(sink, "wb") as output:
                payload = source + b"\n" if command[-1] == "69" else b""
                p = subprocess.run(command, input=payload, stdout=output, stderr=subprocess.PIPE,
                                   cwd=self.cwd, timeout=30)
            self.assertEqual((p.returncode, p.stderr), (1, b"20050000" + NL))


    def test_runtime_diagnostic_respects_file_lock(self):
        # Lock a byte far beyond the diagnostic itself. Windows mandatory
        # locking won't reject an unguarded short write; our whole-file
        # protocol must still reject the contended destination.
        offset = 100
        path = self.cwd / "errorlog"
        for command in self.commands(b"020200"):
            with self.subTest(command=command):
                path.write_bytes(b"existing\n")
                with path.open("r+b") as sink, path.open("r+b") as holder:
                    holder.seek(offset)
                    if os.name == "nt":
                        import msvcrt
                        msvcrt.locking(holder.fileno(), msvcrt.LK_NBLCK, 1)
                    else:
                        import fcntl
                        fcntl.lockf(holder.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB, 1)
                    try:
                        p = subprocess.run(command, stdin=subprocess.DEVNULL,
                                           stdout=subprocess.PIPE, stderr=sink,
                                           cwd=self.cwd, timeout=10)
                        self.assertEqual((p.returncode, p.stdout), (1, b""))
                    finally:
                        if os.name == "nt":
                            msvcrt.locking(holder.fileno(), msvcrt.LK_UNLCK, 1)
                        else:
                            fcntl.lockf(holder.fileno(), fcntl.LOCK_UN, 1)
                self.assertEqual(path.read_bytes(), b"existing\n")
                with path.open("ab") as sink:
                    p = subprocess.run(command, stdin=subprocess.DEVNULL,
                                       stdout=subprocess.PIPE, stderr=sink,
                                       cwd=self.cwd, timeout=10)
                    self.assertEqual((p.returncode, p.stdout), (1, b""))
                    self.assertEqual(path.read_bytes(), b"existing\n50020201" + NL)

    @unittest.skipIf(os.name == "nt", "requires POSIX file-size limits")
    def test_runtime_diagnostic_requires_full_record_budget(self):
        import resource

        path = self.cwd / "errorlog"
        record = b"50020201\n"
        for command in self.commands(b"020200"):
            for mode in ("r+b", "ab"):
                for fits in (False, True):
                    with self.subTest(command=command, mode=mode, fits=fits):
                        original = b"old"
                        path.write_bytes(original)
                        with path.open(mode) as sink:
                            # O_APPEND must use EOF rather than the seek offset.
                            # Ordinary files use the current offset.
                            sink.seek(0 if mode == "ab" else 1)
                            start = len(original) if mode == "ab" else 1
                            budget = start + len(record) - int(not fits)
                            def limit():
                                resource.setrlimit(resource.RLIMIT_FSIZE, (budget, budget))
                            p = subprocess.run(command, stdin=subprocess.DEVNULL,
                                               stdout=subprocess.PIPE, stderr=sink,
                                               cwd=self.cwd, preexec_fn=limit, timeout=10)
                        self.assertEqual((p.returncode, p.stdout), (1, b""))
                        expected = original[:start] + record if fits else original
                        self.assertEqual(path.read_bytes(), expected)

    @unittest.skipIf(os.name == "nt", "requires POSIX file-size limits")
    def test_file_size_limit(self):
        import resource

        def limit():
            resource.setrlimit(resource.RLIMIT_FSIZE, (1, 1))

        source = b"50020099042200020200"
        for command in [*self.commands(source), [CLI, "69"]]:
            with open(self.cwd / "output", "wb") as output:
                payload = source + b"\n" if command[-1] == "69" else b""
                p = subprocess.run(command, input=payload, stdout=output, stderr=subprocess.PIPE,
                                   cwd=self.cwd, preexec_fn=limit, timeout=30)
            self.assertEqual((p.returncode, p.stderr), (1, b"20050000" + NL))
            self.assertIn((self.cwd / "output").read_bytes(), (b"", b"4"))

    def test_deep_stack(self):
        self.check(DEEP, b"", b"1\n")

    @unittest.skipUnless(NATIVE and sys.platform.startswith("linux"),
                         "requires an unsanitized Linux native build")
    def test_small_host_stack(self):
        import resource

        def limit():
            resource.setrlimit(resource.RLIMIT_STACK, (512 * 1024, 512 * 1024))

        for command in self.commands(DEEP):
            p = subprocess.run(command, capture_output=True, preexec_fn=limit,
                               cwd=self.cwd, timeout=30)
            self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"1\n", b""))

    @unittest.skipUnless(NATIVE and sys.platform.startswith("linux"),
                         "requires an unsanitized Linux native build")
    def test_memory_exhaustion(self):
        import resource

        def limit():
            resource.setrlimit(resource.RLIMIT_AS, (32 * 1024**2, 32 * 1024**2))

        for command in self.commands(DEEP):
            p = subprocess.run(command, capture_output=True, preexec_fn=limit,
                               cwd=self.cwd, timeout=30)
            self.assertEqual((p.returncode, p.stdout), (1, b""))
            self.assertIsNotNone(re.fullmatch(rb"(?:8001|5001)[0-9]{4,}\n", p.stderr),
                                 p.stderr)


if __name__ == "__main__":
    unittest.main()

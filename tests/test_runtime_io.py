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

"""Exercise help/version on an actual local or installed CLI, without Git."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

parser = argparse.ArgumentParser()
parser.add_argument("cli", type=Path)
parser.add_argument("--native", action="store_true")
parser.add_argument("--version", default="0.0.0-dev")
opts, remaining = parser.parse_known_args()
CLI = opts.cli.resolve()
NL = os.linesep.encode()
PROGRAM = (Path(__file__).resolve().parent / "003.63").read_bytes()


class Info(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.cwd = Path(temp.name)

    def cli(self, *args, **kwargs):
        env = dict(os.environ, PATH=str(self.cwd / "missing"),
                   CHARLESS_VERSION="99.99.99", CHARLESS_STABLE="v99.99.99",
                   CHARLESS_RC="v99.99.99-rc.7", GITHUB_REF_TYPE="tag",
                   GITHUB_REF_NAME="v99.99.99")
        return subprocess.run([str(CLI), *map(str, args)], cwd=self.cwd,
                              env=env, timeout=10, **kwargs)

    def test_version_is_embedded_not_runtime_environment(self):
        p = self.cli("76", capture_output=True)
        self.assertEqual((p.returncode, p.stdout, p.stderr),
                         (0, f"Charless {opts.version}\n".encode(), b""))
        self.assertEqual(list(self.cwd.iterdir()), [])

    def test_help_lists_supported_commands_and_only_native_compilation_when_available(self):
        p = self.cli("68", capture_output=True)
        self.assertEqual((p.returncode, p.stderr), (0, b""))
        self.assertNotIn(b"\r", p.stdout)
        help_text = p.stdout.decode("ascii")
        # Only lines in the usage section beginning with a command are executable.
        usage = help_text.split("Unavailable:", 1)[0]
        command_lines = [line.strip() for line in usage.splitlines() if line.startswith("  63 ")]
        actual = {re.match(r"63 ([0-9]{2}(?: 77)?|<file\.63>|<file\.s>|-s)(?:\s|$)", line).group(1)
                  for line in command_lines}
        expected = {"63", "64", "66", "66 77", "68", "69", "72", "74", "76"}
        if opts.native:
            expected |= {"<file.63>", "<file.s>", "-s", "61"}
            self.assertIn("[-o <output>]", usage)
        self.assertEqual(actual, expected)
        self.assertIn("Debugger commands:", help_text)
        if not opts.native:
            self.assertIn("61", help_text.split("Unavailable:", 1)[1])
        self.assertEqual(list(self.cwd.iterdir()), [])

    def test_extra_arguments_are_numeric_errors_and_do_not_touch_files(self):
        source = self.cwd / "input.63"
        source.write_bytes(PROGRAM)
        for mode in ("68", "76"):
            for extra in ((source,), ("-o", "out"), ("",), ("69",), ("-s",)):
                with self.subTest(mode=mode, extra=extra):
                    p = self.cli(mode, *extra, capture_output=True)
                    self.assertEqual((p.returncode, p.stdout, p.stderr),
                                     (1, b"", b"10050000" + NL))
                    self.assertEqual(source.read_bytes(), PROGRAM)
                    self.assertEqual(list(self.cwd.iterdir()), [source])
            with source.open("ab") as sink:
                p = self.cli(mode, source, stdout=subprocess.PIPE, stderr=sink)
            self.assertEqual((p.returncode, p.stdout), (1, b""))
            self.assertEqual(source.read_bytes(), PROGRAM)

    def test_unassigned_or_nonexact_subcommands_are_not_accepted(self):
        for command in ("068", "076", "68x", "76x", "0x68", "0x76", "help",
                        "version", "--help", "--version", "62", "65", "67", "074", "74x", "75", "77", "79"):
            p = self.cli(command, capture_output=True)
            self.assertEqual((p.returncode, p.stdout), (1, b""), command)
            self.assertRegex(p.stderr, rb"^[0-9]{8,}\r?\n$")

    def test_numeric_file_names_remain_source_files(self):
        for name in ("68.63", "76.63"):
            path = self.cwd / name
            path.write_bytes(PROGRAM)
            p = self.cli("72", path, capture_output=True)
            self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"42\n", b""))
            if opts.native:
                exe = self.cwd / ("program.exe" if os.name == "nt" else "program")
                p = subprocess.run([str(CLI), name, "-o", str(exe)], cwd=self.cwd,
                                   capture_output=True, timeout=30)
                self.assertEqual(p.returncode, 0, p.stderr)
                p = subprocess.run([str(exe)], capture_output=True, timeout=10)
                self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"42\n", b""))
                exe.unlink()
            else:
                p = self.cli(name, capture_output=True)
                self.assertEqual((p.returncode, p.stdout, p.stderr), (1, b"", b"10050000" + NL))
            self.assertEqual(path.read_bytes(), PROGRAM)

    def test_output_failure_on_read_only_handle(self):
        file = self.cwd / "output"
        file.write_bytes(b"untouched")
        for command in ("68", "76"):
            with file.open("rb") as sink:
                p = self.cli(command, stdout=sink, stderr=subprocess.PIPE)
            self.assertEqual((p.returncode, p.stderr), (1, b"20050000" + NL))
            self.assertEqual(file.read_bytes(), b"untouched")

    def test_write_failure_diagnostic_goes_to_a_separate_regular_file(self):
        file = self.cwd / "output"
        diagnostic = self.cwd / "diagnostic"
        file.write_bytes(b"untouched")
        for command in ("68", "76"):
            with file.open("rb") as sink, diagnostic.open("wb") as errors:
                p = self.cli(command, stdout=sink, stderr=errors)
            self.assertEqual(p.returncode, 1)
            self.assertEqual(diagnostic.read_bytes(), b"20050000" + NL)
            self.assertEqual(file.read_bytes(), b"untouched")

    def test_write_failure_does_not_append_diagnostic_to_same_file(self):
        file = self.cwd / "output"
        file.write_bytes(b"untouched")
        for command in ("68", "76"):
            with file.open("rb") as sink, file.open("ab") as errors:
                p = self.cli(command, stdout=sink, stderr=errors)
            self.assertEqual(p.returncode, 1)
            self.assertEqual(file.read_bytes(), b"untouched")

    @unittest.skipUnless(os.name == "posix", "requires POSIX descriptors")
    def test_closed_stdout_and_closed_diagnostic_descriptor(self):
        for command in ("68", "76"):
            for close_diagnostics in (False, True):
                def close():
                    os.close(1)
                    if close_diagnostics:
                        os.close(2)
                p = self.cli(command, capture_output=True, preexec_fn=close)
                expected = b"" if close_diagnostics else b"20050000" + NL
                self.assertEqual((p.returncode, p.stdout, p.stderr), (1, b"", expected))

    def test_broken_pipe_is_numeric_write_failure(self):
        for command in ("68", "76"):
            read_fd, write_fd = os.pipe()
            os.close(read_fd)
            try:
                p = self.cli(command, stdout=write_fd, stderr=subprocess.PIPE)
            finally:
                os.close(write_fd)
            self.assertEqual((p.returncode, p.stderr), (1, b"20050000" + NL))

    @unittest.skipUnless(os.name == "posix", "POSIX file-size limit")
    def test_output_limit_is_detected_without_partial_write(self):
        import resource
        def limit():
            resource.setrlimit(resource.RLIMIT_FSIZE, (128, 128))
        for command in ("68", "76"):
            file = self.cwd / "output"
            file.write_bytes(b"x" * 128)
            with file.open("ab") as sink:
                p = self.cli(command, stdout=sink, stderr=subprocess.PIPE, preexec_fn=limit)
            self.assertEqual((p.returncode, p.stderr), (1, b"20050000" + NL))
            self.assertEqual(file.read_bytes(), b"x" * 128)

    @unittest.skipUnless(Path("/dev/full").exists(), "requires /dev/full")
    def test_full_device_is_numeric_write_failure(self):
        for command in ("68", "76"):
            with open("/dev/full", "wb") as sink:
                p = self.cli(command, stdout=sink, stderr=subprocess.PIPE)
            self.assertEqual((p.returncode, p.stderr), (1, b"20050000" + NL))


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0], *remaining])

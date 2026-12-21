"""Exercise numeric assembly emission on installed and locally built CLIs."""
import os
from pathlib import Path
import subprocess
import shutil
import stat
import sys
import tempfile
import unittest

CLI = Path(sys.argv.pop(1)).resolve()
NATIVE = sys.argv[1:2] == ["--native"]
if NATIVE:
    sys.argv.pop(1)
NL = os.linesep.encode()
SAMPLES = Path(__file__).resolve().parent
PROGRAM = (SAMPLES / "003.63").read_bytes()
OLD = b"previous assembly\n"


class Assembly(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        self.cwd = Path(work.name)
        self.source = self.cwd / "例 61.63"
        self.source.write_bytes(PROGRAM)
        self.output = self.cwd / "例 61.s"

    def cli(self, *args, no_tools=True, **kwargs):
        env = os.environ.copy()
        if no_tools:
            env["PATH"] = str(self.cwd / "missing")
            env["TMPDIR"] = str(self.cwd / "missing")
        return subprocess.run([str(CLI), *map(str, args)], cwd=self.cwd,
                              env=env, timeout=30, **kwargs)

    def files(self):
        return {p.name for p in self.cwd.iterdir()}

    def fail_cli(self, *args, error=None):
        before = {p.name: p.read_bytes() for p in self.cwd.iterdir()
                  if p.is_file()}
        names = self.files()
        result = self.cli(*args, capture_output=True)
        self.assertEqual(result.returncode, 1, (args, result))
        self.assertEqual(result.stdout, b"")
        if error is None:
            self.assertRegex(result.stderr, rb"^[0-9]{8,}\r?\n$")
        else:
            self.assertEqual(result.stderr, error + NL)
        self.assertEqual(self.files(), names)
        for name, data in before.items():
            self.assertEqual((self.cwd / name).read_bytes(), data, name)

    @unittest.skipUnless(NATIVE, "requires native compiler")
    def test_default_and_explicit_output_match_legacy_and_execute(self):
        # A separate cwd matters: the default is the source basename, not its directory.
        nested = self.cwd / "sub directory"
        nested.mkdir()
        source = nested / self.source.name
        self.source.rename(source)
        before = source.stat()
        self.output.write_bytes(OLD)
        p = self.cli("61", source, capture_output=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(p.stdout, b"")
        self.assertEqual(p.stderr, b"")
        result = self.output.read_bytes()
        self.assertNotEqual(result, OLD)
        self.assertIn(b".Lop0:", result)
        self.assertEqual(self.files(), {nested.name, self.output.name})
        self.assertEqual(set(nested.iterdir()), {source})
        self.assertEqual(source.read_bytes(), PROGRAM)
        self.assertEqual(source.stat().st_mtime_ns, before.st_mtime_ns)
        legacy = self.cwd / "legacy.s"
        p = self.cli("-s", source, "-o", legacy, capture_output=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertEqual(legacy.read_bytes(), result)
        explicit = self.cwd / "別 名.s"
        for args in [("61", source, "-o", explicit),
                     ("61", "-o", explicit, source)]:
            p = self.cli(*args, capture_output=True)
            self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"", b""))
            self.assertEqual(explicit.read_bytes(), result)
        self.assertEqual(self.files(), {nested.name, self.output.name, legacy.name, explicit.name})
        exe = self.cwd / ("program.exe" if os.name == "nt" else "program")
        p = self.cli(explicit, "-o", exe, no_tools=False, capture_output=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        p = subprocess.run([str(exe)], capture_output=True, timeout=10)
        self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"42\n", b""))

    @unittest.skipUnless(NATIVE, "requires native compiler")
    def test_numeric_filename_compiles_instead_of_dispatching(self):
        source = self.cwd / "61.63"
        source.write_bytes(PROGRAM)
        p = self.cli(source.name, no_tools=False, capture_output=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        exe = self.cwd / ("63.out.exe" if os.name == "nt" else "63.out")
        p = subprocess.run([str(exe)], capture_output=True, timeout=10)
        self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"42\n", b""))
        self.assertEqual(self.files(), {self.source.name, source.name, exe.name})

    @unittest.skipUnless(NATIVE, "requires native compiler")
    def test_valid_source_is_never_executed(self):
        for raw in (b"7002009900200", b"101200020200", b"020200", b"",
                    b"900200 comment", b"500200990" + b"9" * 1200 + b"200"):
            with self.subTest(raw=raw[:30]):
                self.source.write_bytes(raw)
                p = self.cli("61", self.source, input=b"", capture_output=True)
                self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"", b""))
                self.assertTrue(self.output.is_file())
                self.assertEqual(self.source.read_bytes(), raw)
                self.assertEqual(self.files(), {self.source.name, self.output.name})

    @unittest.skipUnless(NATIVE, "requires native compiler")
    def test_bad_arguments_do_not_clobber_existing_output(self):
        self.output.write_bytes(OLD)
        self.assertEqual(self.source.read_bytes(), PROGRAM)
        for args, error in [
            (("61",), b"10010000"),
            (("61", "-o", self.output), b"10010000"),
            (("61", self.source, self.source), b"10020000"),
            (("61", self.source, "-o"), b"10030000"),
            (("61", self.source, "-o", ""), b"10030000"),
            (("61", self.source, "-o", "-s"), b"10030000"),
            (("61", self.source, "-o", "-o"), b"10030000"),
            (("61", self.source, "-o", self.output, "-o", "unused.s"), b"10050000"),
            (("61", self.source, "-s"), b"10050000"),
            (("61", self.output), b"10040000"),
            (("61", "missing.63"), b"20010000"),
            (("61", "file.txt"), b"10630000"),
        ]:
            with self.subTest(args=args):
                self.fail_cli(*args, error=error)

    def test_unassigned_or_malformed_mode_is_never_accepted(self):
        for mode in ("061", "61x", "0x61", "assembly", "asm"):
            with self.subTest(mode=mode):
                self.fail_cli(mode, self.source)

    @unittest.skipIf(NATIVE, "VM-only build")
    def test_vm_only_rejects_numeric_assembly_without_output(self):
        self.output.write_bytes(OLD)
        for args in (("61",), ("61", self.source),
                     ("61", self.source, "-o", self.output),
                     ("61", "missing.63"), ("61", self.output)):
            with self.subTest(args=args):
                self.fail_cli(*args, error=b"10050000")

    @unittest.skipUnless(NATIVE, "requires native compiler")
    def test_parser_rejects_all_source_before_replacing_output(self):
        self.output.write_bytes(OLD)
        for raw, diagnostic in [
            (b"5009901200", b"32005004"),
            (b"0102003256200", b"30640108"),
            (b"000\0", b"30010004"),
            (b"000200123200", b"40001237"),
            (b"7002009901200", b"47007001"),
        ]:
            with self.subTest(raw=raw):
                self.source.write_bytes(raw)
                self.fail_cli("61", self.source, error=diagnostic)
                self.fail_cli("61", self.source, "-o", self.output, error=diagnostic)

    @unittest.skipUnless(NATIVE, "requires native compiler")
    def test_same_file_and_hardlink_outputs_are_rejected(self):
        self.fail_cli("61", self.source, "-o", self.source, error=b"20060000")
        self.fail_cli("61", self.source.name, "-o", "." + os.sep + self.source.name,
                      error=b"20060000")
        alias = self.cwd / "alias.s"
        os.link(self.source, alias)
        self.fail_cli("61", self.source, "-o", alias, error=b"20060000")
        self.assertTrue(os.path.samefile(alias, self.source))
        # The implicit default can also be a hard link to the source.
        os.link(self.source, self.output)
        self.fail_cli("61", self.source, error=b"20060000")

    @unittest.skipUnless(NATIVE and os.name == "posix", "POSIX links/FIFO")
    def test_symlinks_and_special_files(self):
        alias = self.cwd / "alias.s"
        alias.symlink_to(self.source)
        self.fail_cli("61", self.source, "-o", alias, error=b"20060000")
        self.assertTrue(alias.is_symlink())
        fifo = self.cwd / "pipe.63"
        os.mkfifo(fifo)
        link = self.cwd / "pipe-link.63"
        link.symlink_to(fifo)
        for path in (fifo, link):
            self.fail_cli("61", path, error=b"20040000")
        self.fail_cli("61", self.source, "-o", fifo, error=b"20020000")
        if Path("/dev/full").exists():
            self.fail_cli("61", self.source, "-o", "/dev/full", error=b"20020000")

    @unittest.skipUnless(NATIVE, "requires native compiler")
    def test_directory_and_missing_output_parent(self):
        parent = self.cwd / "directory.63"
        parent.mkdir()
        self.fail_cli("61", parent, error=b"20040000")
        self.fail_cli("61", self.source, "-o", parent, error=b"20020000")
        self.fail_cli("61", self.source, "-o", self.cwd / "missing" / "file.s")

    @unittest.skipUnless(NATIVE, "requires native compiler")
    def test_append_redirect_does_not_damage_source_or_destination(self):
        # Even syntax/argument failures must not write diagnostics into source
        # or the existing destination through an inherited alias.
        self.output.write_bytes(OLD)
        for raw, args in [(PROGRAM, ["61", self.source]),
                          (b"5009901200", ["61", self.source]),
                          (PROGRAM, ["61", self.source, "-o", self.output, "-o"])]:
            self.source.write_bytes(raw)
            for target in (self.source, self.output):
                with self.subTest(raw=raw, target=target):
                    with target.open("ab") as sink:
                        p = self.cli(*args, stdout=subprocess.PIPE, stderr=sink)
                    self.assertEqual(p.returncode, 1)
                    self.assertEqual(p.stdout, b"")
                    self.assertEqual(self.source.read_bytes(), raw)
                    self.assertEqual(self.output.read_bytes(), OLD)
                    self.assertEqual(self.files(), {self.source.name, self.output.name})

    @unittest.skipUnless(NATIVE, "requires native compiler")
    def test_legacy_argument_failure_does_not_append_to_source(self):
        for args in [("-s", self.source, "-o"), (self.source, "other.63", "-s")]:
            with self.subTest(args=args):
                with self.source.open("ab") as sink:
                    p = self.cli(*args, stdout=subprocess.PIPE, stderr=sink)
                self.assertEqual(p.returncode, 1)
                self.assertEqual(p.stdout, b"")
                self.assertEqual(self.source.read_bytes(), PROGRAM)
                self.assertEqual(self.files(), {self.source.name})

    def test_argument_errors_do_not_modify_implicit_assembly_destination(self):
        self.output.write_bytes(OLD)
        # The output name is relative to cwd, even for an absolute source path.
        nested = self.cwd / "nested"
        nested.mkdir()
        source = nested / self.source.name
        self.source.rename(source)
        modes = [("61", source), ("61", source, "-o"), ("61", source, "other.63")]
        if NATIVE:
            modes = [("61", source, "-s"), *modes[1:],
                     ("-s", source, "-o"), (source, "other.63", "-s")]
        for args in modes:
            with self.subTest(args=args):
                with self.output.open("ab") as sink:
                    p = self.cli(*args, stdout=subprocess.PIPE, stderr=sink)
                self.assertEqual(p.returncode, 1)
                self.assertEqual(p.stdout, b"")
                self.assertEqual(self.output.read_bytes(), OLD)
                self.assertEqual(source.read_bytes(), PROGRAM)
                self.assertEqual(self.files(), {nested.name, self.output.name})

    @unittest.skipUnless(NATIVE, "requires native compiler")
    def test_stdout_alias_and_stderr_hardlink_are_rejected(self):
        self.output.write_bytes(OLD)
        hardlink = self.cwd / "diagnostics"
        os.link(self.source, hardlink)
        for mode in ("61", "-s"):
            with self.subTest(mode=mode):
                for target in (self.source, self.output):
                    with target.open("ab") as sink:
                        p = self.cli(mode, self.source, stdout=sink, stderr=subprocess.PIPE)
                    self.assertEqual((p.returncode, p.stderr), (1, b"20060000" + NL))
                    self.assertEqual(self.source.read_bytes(), PROGRAM)
                    self.assertEqual(self.output.read_bytes(), OLD)
                with hardlink.open("ab") as sink:
                    p = self.cli(mode, self.source, stdout=subprocess.PIPE, stderr=sink)
                self.assertEqual(p.returncode, 1)
                self.assertTrue(os.path.samefile(hardlink, self.source))
                self.assertEqual(self.source.read_bytes(), PROGRAM)
                self.assertEqual(self.output.read_bytes(), OLD)

    @unittest.skipIf(NATIVE, "requires VM-only compiler")
    def test_vm_legacy_assembly_rejection_preserves_aliases(self):
        self.output.write_bytes(OLD)
        for args in (("-s", self.source), (self.source, "-s"),
                     ("-s", self.source, "-o")):
            for target in (self.source, self.output):
                with self.subTest(args=args, target=target):
                    self.source.write_bytes(PROGRAM)
                    self.output.write_bytes(OLD)
                    alias = self.cwd / "redirect"
                    os.link(target, alias)
                    try:
                        with alias.open("ab") as sink:
                            p = self.cli(*args, stdout=subprocess.PIPE, stderr=sink)
                        self.assertEqual((p.returncode, p.stdout), (1, b""))
                        self.assertEqual(self.source.read_bytes(), PROGRAM)
                        self.assertEqual(self.output.read_bytes(), OLD)
                    finally:
                        alias.unlink()

    @unittest.skipUnless(NATIVE, "requires native compiler")
    def test_compile_diagnostic_preserves_source_and_executable_aliases(self):
        self.source.write_bytes(b"5009901200")
        output = self.cwd / ("63.out.exe" if os.name == "nt" else "63.out")
        output.write_bytes(OLD)
        for args in ((self.source,), (self.source, "-o", output),
                     (self.source, "-o", output, "-o")):
            for target in (self.source, output):
                with self.subTest(args=args, target=target):
                    self.source.write_bytes(b"5009901200")
                    output.write_bytes(OLD)
                    alias = self.cwd / "redirect"
                    os.link(target, alias)
                    try:
                        with alias.open("ab") as sink:
                            p = self.cli(*args, stdout=subprocess.PIPE, stderr=sink, no_tools=False)
                        self.assertEqual((p.returncode, p.stdout), (1, b""))
                        self.assertEqual(self.source.read_bytes(), b"5009901200")
                        self.assertEqual(output.read_bytes(), OLD)
                    finally:
                        alias.unlink()

    @unittest.skipUnless(NATIVE and os.name == "posix", "native linker status")
    def test_compile_status_does_not_write_to_source_or_executable_alias(self):
        self.output.write_bytes(OLD)
        for target in (self.source, self.output):
            with self.subTest(target=target):
                self.source.write_bytes(PROGRAM)
                self.output.write_bytes(OLD)
                with target.open("ab") as sink:
                    p = self.cli(self.source, "-o", self.output, stdout=sink,
                                 stderr=subprocess.PIPE, no_tools=False)
                self.assertEqual((p.returncode, p.stderr), (1, b"20060000\n"))
                self.assertEqual(self.source.read_bytes(), PROGRAM)
                self.assertEqual(self.output.read_bytes(), OLD)

    @unittest.skipUnless(NATIVE and os.name == "posix", "POSIX native status messages")
    def test_success_skips_locked_status_stream(self):
        import fcntl
        sink_path = self.cwd / "status"
        sink_path.write_bytes(OLD)
        with sink_path.open("r+b") as holder, sink_path.open("ab") as sink:
            fcntl.lockf(holder, fcntl.LOCK_EX | fcntl.LOCK_NB)
            try:
                for args in (("-s", self.source, "-o", self.output),
                             (self.source, "-o", self.output)):
                    with self.subTest(args=args):
                        p = self.cli(*args, stdout=sink, stderr=subprocess.PIPE, no_tools=False)
                        self.assertEqual((p.returncode, p.stderr), (0, b""))
                        self.assertTrue(self.output.exists())
            finally:
                fcntl.lockf(holder, fcntl.LOCK_UN)
        self.assertEqual(sink_path.read_bytes(), OLD)

    @unittest.skipUnless(NATIVE and os.name == "posix", "POSIX native status messages")
    def test_success_skips_status_larger_than_remaining_file_budget(self):
        import resource
        sink_path = self.cwd / "status"
        # Leave only four bytes for status output, while permitting the actual
        # assembly and executable staging writes in their own files.
        size = 1024 * 1024

        def limit():
            resource.setrlimit(resource.RLIMIT_FSIZE, (size, size))

        for args in (("-s", self.source, "-o", self.output),
                     (self.source, "-o", self.output)):
            with self.subTest(args=args):
                with sink_path.open("wb") as out:
                    out.truncate(size - 4)
                with sink_path.open("ab") as sink:
                    p = self.cli(*args, stdout=sink, stderr=subprocess.PIPE,
                                 no_tools=False, preexec_fn=limit)
                self.assertEqual((p.returncode, p.stderr), (0, b""))
                self.assertTrue(self.output.exists())
                self.assertEqual(sink_path.stat().st_size, size - 4)

    @unittest.skipUnless(NATIVE and sys.platform.startswith("linux"), "Linux linker")
    def test_link_failure_preserves_existing_executable(self):
        # Assembly succeeds, but the final executable has an undefined symbol.
        assembly = self.cwd / "broken.s"
        assembly.write_bytes(b".globl main\nmain:\ncall missing_symbol\nret\n"
                             b'.section .note.GNU-stack,"",@progbits\n')
        self.output.write_bytes(OLD)
        before = self.files()
        p = self.cli(assembly, "-o", self.output, capture_output=True, no_tools=False)
        self.assertEqual((p.returncode, p.stdout, p.stderr), (1, b"", b"70010000\n"))
        self.assertTrue(self.output.exists(), "failed linker deleted existing executable")
        self.assertEqual(self.output.read_bytes(), OLD)
        self.assertEqual(self.files(), before)

    @unittest.skipUnless(NATIVE and sys.platform.startswith("linux"), "Linux compiler staging")
    def test_linker_cannot_reopen_substituted_shared_tmpdir_input(self):
        self.check_linker_substitution(0o777)

    @unittest.skipUnless(NATIVE and sys.platform.startswith("linux"), "Linux compiler staging")
    def test_renamed_private_stage_is_never_used_or_removed_by_name(self):
        self.check_linker_substitution(0o700)

    @unittest.skipUnless(NATIVE and sys.platform.startswith("linux"), "Linux compiler staging")
    def test_renamed_linker_output_stage_is_never_published_or_removed_by_name(self):
        self.check_linker_substitution(0o700, output_stage=True)

    @unittest.skipUnless(NATIVE and sys.platform.startswith("linux"), "Linux compiler staging")
    def test_destination_parent_cannot_redirect_publication_onto_source_before_link(self):
        # Stop the compiler at its first mkdtemp boundary (input staging).
        # Source/output validation has completed, but the linker output stage
        # has not yet been made. Retargeting the output's parent used to make
        # that stage publish an executable over its own source file.
        library = self.cwd / "gate.so"
        shim = self.cwd / "gate.c"
        shim.write_text(r'''
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>
char *mkdtemp(char *name) {
    char *(*real)(char *) = dlsym(RTLD_NEXT, "mkdtemp");
    char *result = real(name);
    const char *ready = getenv("GATE_READY"), *release = getenv("GATE_RELEASE");
    if (result && ready && release && access(ready, F_OK)) {
        int fd = open(ready, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (fd < 0) _exit(99);
        close(fd);
        while (access(release, F_OK)) usleep(1000);
    }
    return result;
}
''')
        gcc = shutil.which("gcc")
        self.assertIsNotNone(gcc)
        subprocess.run([gcc, "-shared", "-fPIC", str(shim), "-o", str(library), "-ldl"],
                       check=True, capture_output=True, timeout=10)
        for command in ((), ("61",), ("-s",)):
            with self.subTest(command=command):
                self.check_destination_change("parent", {"LD_PRELOAD": str(library)},
                                              before_link=True, command=command)

    @unittest.skipUnless(NATIVE and sys.platform.startswith("linux"), "Linux compiler staging")
    def test_destination_parent_and_leaf_changes_during_link_are_not_published(self):
        tools = self.cwd / "tools"
        tools.mkdir()
        gcc = shutil.which("gcc")
        self.assertIsNotNone(gcc)
        wrapper = tools / "gcc"
        wrapper.write_text('#!/bin/sh\ntouch "$GATE_READY"\n'
                           'while [ ! -e "$GATE_RELEASE" ]; do sleep 0.01; done\n'
                           'exec "$REAL_GCC" "$@"\n')
        wrapper.chmod(0o700)
        env = {"PATH": str(tools) + os.pathsep + os.environ["PATH"], "REAL_GCC": gcc}
        for change in ("parent", "leaf", "hardlink", "symlink-target", "create"):
            with self.subTest(change=change):
                self.check_destination_change(change, env)

    def check_destination_change(self, change, extra_env, *, before_link=False, command=()):
        import time
        work = self.cwd / (change + ("-before" if before_link else "-during") + "".join(command))
        work.mkdir()
        original, alternate, tmp = [work / name for name in ("original", "alternate", "tmp")]
        for directory in (original, alternate, tmp):
            directory.mkdir(mode=0o700)
        parent = work / "parent"
        parent.symlink_to(original, target_is_directory=True)
        source = alternate / "program.63"
        source.write_bytes(PROGRAM)
        output = parent / source.name
        if change == "symlink-target":
            target = work / "previous"
            target.write_bytes(OLD)
            output.symlink_to(target)
        elif change != "create":
            output.write_bytes(OLD)
        ready, release = work / "ready", work / "release"
        env = dict(os.environ, TMPDIR=str(tmp), GATE_READY=str(ready),
                   GATE_RELEASE=str(release), **extra_env)
        p = subprocess.Popen([str(CLI), *command, str(source), "-o", str(output)], cwd=work,
                             env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        try:
            deadline = time.monotonic() + 10
            while not ready.exists() and p.poll() is None:
                self.assertLess(time.monotonic(), deadline, "compiler never reached gate")
                time.sleep(0.005)
            self.assertTrue(ready.exists(), "compiler exited before gate")
            if change == "parent":
                parent.unlink()
                parent.symlink_to(alternate, target_is_directory=True)
            elif change == "leaf":
                replacement = work / "replacement"
                replacement.write_bytes(b"another writer's output")
                os.replace(replacement, output)
            elif change == "hardlink":
                output.unlink()
                os.link(source, output)
            elif change == "symlink-target":
                replacement = work / "replacement"
                replacement.write_bytes(b"another writer's target")
                os.replace(replacement, target)
            else:
                output.write_bytes(b"newly created output")
            release.touch()
            out, err = p.communicate(timeout=10)
            self.assertEqual((p.returncode, out, err), (1, b"", b"20030000\n"))
            self.assertEqual(source.read_bytes(), PROGRAM)
            if change == "parent":
                self.assertEqual((original / source.name).read_bytes(), OLD)
            elif change == "leaf":
                self.assertEqual(output.read_bytes(), b"another writer's output")
            elif change == "hardlink":
                self.assertTrue(os.path.samefile(source, output))
            elif change == "symlink-target":
                self.assertTrue(output.is_symlink())
                self.assertEqual(output.read_bytes(), b"another writer's target")
            else:
                self.assertEqual(output.read_bytes(), b"newly created output")
            self.assertEqual(list(tmp.iterdir()), [])
            self.assertEqual(list(original.iterdir()), [original / source.name])
        finally:
            release.touch()
            if p.poll() is None:
                p.kill()
                p.communicate()

    @unittest.skipUnless(NATIVE and sys.platform.startswith("linux"), "Linux compiler staging")
    def test_unchanged_output_symlink_is_replaced_not_followed(self):
        parent = self.cwd / "parent"
        parent.mkdir()
        alias = self.cwd / "alias"
        alias.symlink_to(parent, target_is_directory=True)
        unchanged = self.cwd / "unchanged"
        unchanged.write_bytes(OLD)
        output = alias / "output"
        for command in ((), ("61",), ("-s",)):
            with self.subTest(command=command):
                for target in (unchanged, self.cwd / "missing"):
                    output.symlink_to(target)
                    p = self.cli(*command, self.source, "-o", output, no_tools=False,
                                 capture_output=True)
                    self.assertEqual((p.returncode, p.stderr), (0, b""))
                    self.assertFalse(output.is_symlink())
                    self.assertEqual(unchanged.read_bytes(), OLD)
                    self.assertFalse((self.cwd / "missing").exists())
                    if command:
                        self.assertIn(b".Lop0:", output.read_bytes())
                    else:
                        self.assertEqual(subprocess.check_output([str(output)]), b"42\n")
                    output.unlink()

    def check_linker_substitution(self, mode, *, output_stage=False):
        # Pause the real linker at its argv boundary, then model another
        # directory writer replacing the stage path before GCC opens it.
        # Neither the source nor the private destination is changed.
        import time
        gcc = shutil.which("gcc")
        self.assertIsNotNone(gcc)
        tools = self.cwd / "tools"
        tools.mkdir()
        shared = self.cwd / "shared"
        shared.mkdir(mode=mode)
        shared.chmod(mode)
        ready = self.cwd / "ready"
        release = self.cwd / "release"
        wrapper = tools / "gcc"
        wrapper.write_text('#!/bin/sh\nprintf "%s\\n" "$1" > "$GATE_READY"\n'
                           'while [ ! -e "$GATE_RELEASE" ]; do sleep 0.01; done\n'
                           'exec "$REAL_GCC" "$@"\n')
        wrapper.chmod(0o700)
        assembly = self.cwd / "source.s"
        assembly.write_bytes(b'.text\n.globl main\nmain: xor %eax,%eax; ret\n'
                             b'.section .note.GNU-stack,"",@progbits\n')
        self.output.write_bytes(OLD)
        env = dict(os.environ, PATH=str(tools) + os.pathsep + os.environ["PATH"],
                   TMPDIR=str(shared), GATE_READY=str(ready), GATE_RELEASE=str(release),
                   REAL_GCC=gcc)
        p = subprocess.Popen([str(CLI), str(assembly), "-o", str(self.output)],
                             cwd=self.cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        substitute = None
        try:
            deadline = time.monotonic() + 10
            while not ready.exists() and p.poll() is None:
                self.assertLess(time.monotonic(), deadline)
                time.sleep(0.005)
            if mode == 0o700:
                self.assertTrue(ready.exists(), "linker never entered")
            if ready.exists():
                # In the old implementation this is a standalone temporary
                # file directly in the non-sticky directory. An implementation
                # using a private subdirectory must not allow its pathname to
                # be substituted either.
                directory = self.cwd if output_stage else shared
                entries = list(directory.glob(".63-*") if output_stage else directory.iterdir())
                self.assertEqual(len(entries), 1, entries)
                stage = entries[0]
                replacement = (b'.text\n.globl main\nmain: mov $42,%eax; ret\n'
                               b'.section .note.GNU-stack,"",@progbits\n')
                if stage.is_dir():
                    stage.rename(directory / "moved")
                    stage.mkdir()
                    substitute = stage / ("output" if output_stage else "input.s")
                else:
                    stage.unlink()
                    substitute = stage
                substitute.write_bytes(replacement)
            release.touch()
            out, err = p.communicate(timeout=10)
            if p.returncode == 0:
                self.assertEqual(subprocess.run([str(self.output)], timeout=5).returncode, 0,
                                 "published substituted assembly")
            else:
                self.assertEqual(p.returncode, 1, (out, err))
                self.assertEqual(self.output.read_bytes(), OLD)
            if substitute is not None:
                self.assertTrue(substitute.exists(), "cleanup removed a foreign file")
                self.assertEqual(substitute.read_bytes(), replacement,
                                 "cleanup removed a foreign file")
                # If an original private directory was moved, cleanup must
                # still remove our own staged content via the held descriptor.
                moved = directory / "moved"
                if moved.exists():
                    self.assertEqual(list(moved.iterdir()), [])
            else:
                self.assertEqual(list(shared.iterdir()), [])
        finally:
            release.touch()
            if p.poll() is None:
                p.kill()
                p.communicate()

    @unittest.skipUnless(NATIVE and sys.platform.startswith("linux"), "Linux compiler staging")
    def test_sticky_shared_parent_is_accepted_but_unprotected_parent_is_rejected(self):
        shared = self.cwd / "shared"
        shared.mkdir()
        output = shared / "out"
        output.write_bytes(OLD)
        for mode in (0o777, 0o1777):
            shared.chmod(mode)
            for command in ((), ("61",), ("-s",)):
                with self.subTest(mode=oct(mode), command=command):
                    output.write_bytes(OLD)
                    p = subprocess.run([str(CLI), *command, str(self.source), "-o", str(output)],
                                       cwd=self.cwd, capture_output=True, timeout=10,
                                       env=dict(os.environ, TMPDIR=str(shared)))
                    if mode == 0o777:
                        self.assertEqual(p.returncode, 1, p)
                        self.assertEqual(output.read_bytes(), OLD)
                    else:
                        self.assertEqual(p.returncode, 0, p.stderr)
                        if command:
                            self.assertIn(b".Lop0:", output.read_bytes())
                        else:
                            self.assertEqual(subprocess.check_output([str(output)]), b"42\n")
                    self.assertEqual(list(shared.iterdir()), [output])

    @unittest.skipUnless(NATIVE and sys.platform.startswith("linux"), "POSIX file-size limit")
    def test_native_compile_size_limit_removes_stage(self):
        import resource
        tmp = self.cwd / "tmp"
        tmp.mkdir()
        self.output.write_bytes(OLD)

        def limit():
            resource.setrlimit(resource.RLIMIT_FSIZE, (1024, 1024))

        p = subprocess.run([str(CLI), str(self.source), "-o", str(self.output)], cwd=self.cwd,
                           capture_output=True, preexec_fn=limit, timeout=10,
                           env=dict(os.environ, TMPDIR=str(tmp)))
        self.assertEqual((p.returncode, p.stdout, p.stderr), (1, b"", b"20050000\n"))
        self.assertEqual(self.output.read_bytes(), OLD)
        self.assertEqual(list(tmp.iterdir()), [])
        self.assertEqual(self.files(), {self.source.name, self.output.name, tmp.name})

    def test_run_diagnostic_does_not_modify_source(self):
        for raw, args in ((b"5009901200", ("72", self.source)),
                          (b"800200", ("72", self.source)),
                          (PROGRAM, ("72", self.source, "other.63"))):
            for hardlink in (False, True):
                with self.subTest(args=args, raw=raw, hardlink=hardlink):
                    self.source.write_bytes(raw)
                    target = self.cwd / "redirect" if hardlink else self.source
                    if hardlink:
                        os.link(self.source, target)
                    try:
                        with target.open("ab") as sink:
                            p = self.cli(*args, stderr=sink, stdout=subprocess.PIPE)
                        self.assertEqual((p.returncode, p.stdout), (1, b""))
                        self.assertEqual(self.source.read_bytes(), raw)
                    finally:
                        if hardlink:
                            target.unlink()

    def test_run_output_does_not_modify_source(self):
        for hardlink in (False, True):
            with self.subTest(hardlink=hardlink):
                self.source.write_bytes(PROGRAM)
                target = self.cwd / "redirect" if hardlink else self.source
                if hardlink:
                    os.link(self.source, target)
                try:
                    with target.open("ab") as sink:
                        p = self.cli("72", self.source, stdout=sink, stderr=subprocess.PIPE)
                    self.assertEqual((p.returncode, p.stderr), (1, b"20060000" + NL))
                    self.assertEqual(self.source.read_bytes(), PROGRAM)
                finally:
                    if hardlink:
                        target.unlink()

    @unittest.skipUnless(os.name == "posix", "POSIX pipe signals")
    def test_closed_diagnostic_pipe_exits_normally(self):
        self.source.write_bytes(b"5009901200")
        args_list = [("72", self.source), ("72",), ("66", "77", self.source)]
        if NATIVE:
            args_list.extend([(self.source,), (self.source, "-o"), ("61", self.source)])
        for args in args_list:
            with self.subTest(args=args):
                reader, writer = os.pipe()
                os.close(reader)
                with os.fdopen(writer, "wb") as sink:
                    p = self.cli(*args, stdout=subprocess.PIPE, stderr=sink, no_tools=False)
                self.assertEqual((p.returncode, p.stdout), (1, b""))
                self.assertEqual(self.source.read_bytes(), b"5009901200")

    def test_dispatched_diagnostic_respects_independent_lock(self):
        self.source.write_bytes(b"5009901200")
        sink_path = self.cwd / "diagnostic"
        sink_path.write_bytes(OLD)
        with sink_path.open("r+b") as holder, sink_path.open("ab") as sink:
            if os.name == "nt":
                import msvcrt
                msvcrt.locking(holder.fileno(), msvcrt.LK_NBLCK, 1)
                unlock = lambda: msvcrt.locking(holder.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                import fcntl
                fcntl.lockf(holder, fcntl.LOCK_EX | fcntl.LOCK_NB)
                unlock = lambda: fcntl.lockf(holder, fcntl.LOCK_UN)
            try:
                commands = [("72", self.source), ("66", "77", self.source)]
                if NATIVE:
                    commands.extend([("61", self.source), ("-s", self.source), (self.source,)])
                for args in commands:
                    with self.subTest(args=args):
                        p = self.cli(*args, stderr=sink, stdout=subprocess.PIPE, no_tools=False)
                        self.assertEqual((p.returncode, p.stdout), (1, b""))
            finally:
                unlock()
        self.assertEqual(sink_path.read_bytes(), OLD)

    @unittest.skipUnless(os.name == "posix", "POSIX diagnostic byte budget")
    def test_dispatched_diagnostic_never_partially_appends(self):
        import resource
        self.source.write_bytes(b"5009901200")
        sink_path = self.cwd / "diagnostic"
        sink_path.write_bytes(b"old")

        def limit():
            resource.setrlimit(resource.RLIMIT_FSIZE, (4, 4))

        commands = [("72", self.source), ("66", "77", self.source)]
        if NATIVE:
            commands.extend([("61", self.source), ("-s", self.source), (self.source,)])
        for args in commands:
            with self.subTest(args=args):
                sink_path.write_bytes(b"old")
                with sink_path.open("ab") as sink:
                    p = self.cli(*args, stderr=sink, stdout=subprocess.PIPE, preexec_fn=limit,
                                 no_tools=False)
                self.assertEqual((p.returncode, p.stdout), (1, b""))
                self.assertEqual(sink_path.read_bytes(), b"old")

    @unittest.skipUnless(NATIVE, "requires native compiler")
    def test_emission_works_without_a_sibling_assembler(self):
        standalone = self.cwd / "standalone"
        standalone.mkdir()
        copy = standalone / CLI.name
        shutil.copy2(CLI, copy)
        p = subprocess.run([str(copy), "61", str(self.source)], cwd=self.cwd,
                           env=dict(os.environ, PATH=str(self.cwd / "missing")),
                           capture_output=True, timeout=30)
        self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"", b""))
        self.assertTrue(self.output.is_file())
        self.assertEqual(self.files(), {standalone.name, self.source.name, self.output.name})
        self.assertEqual(set(standalone.iterdir()), {copy})

    @unittest.skipUnless(NATIVE and os.name == "nt", "Windows device paths")
    def test_windows_device_and_alternate_stream_outputs_are_rejected(self):
        self.output.write_bytes(OLD)
        for path in (r"\\.\pipe\charless-no-listener", str(self.source) + ":assembly",
                     "NUL", "NUL.s", "CON.s", "COM1.s", "LPT1.s", "CONOUT$"):
            with self.subTest(path=path):
                self.fail_cli("61", self.source, "-o", path, error=b"20020000")

    @unittest.skipUnless(NATIVE and os.name == "nt", "Windows path normalization")
    def test_windows_normalized_source_name_protects_default_output(self):
        # GetFullPathNameW trims trailing spaces/dots on an ordinary DOS
        # pathname before the compiler checks the .63 suffix.
        spelling = str(self.source) + " ."
        p = self.cli("61", spelling, capture_output=True)
        self.assertEqual((p.returncode, p.stdout, p.stderr), (0, b"", b""))
        original = self.output.read_bytes()
        with self.output.open("ab") as sink:
            p = self.cli("61", spelling, "-s", stdout=subprocess.PIPE, stderr=sink)
        self.assertEqual(p.returncode, 1)
        self.assertEqual(p.stdout, b"")
        self.assertEqual(self.output.read_bytes(), original)
        self.assertEqual(self.source.read_bytes(), PROGRAM)
        self.assertEqual(self.files(), {self.source.name, self.output.name})

    @unittest.skipUnless(NATIVE and os.name == "nt", "Windows read-only destination")
    def test_windows_publication_failure_keeps_readonly_destination(self):
        self.output.write_bytes(OLD)
        self.output.chmod(stat.S_IREAD)
        try:
            for mode in ("61", "-s"):
                with self.subTest(mode=mode):
                    self.fail_cli(mode, self.source, error=b"20030000")
        finally:
            self.output.chmod(stat.S_IREAD | stat.S_IWRITE)

    @unittest.skipUnless(NATIVE and sys.platform.startswith("linux"),
                         "requires POSIX file-size limit")
    def test_write_failure_keeps_existing_output_and_cleans_stage(self):
        import resource
        self.output.write_bytes(OLD)

        def limit():
            resource.setrlimit(resource.RLIMIT_FSIZE, (128, 128))

        for args in (("61", self.source), ("-s", self.source)):
            p = self.cli(*args, capture_output=True, preexec_fn=limit)
            self.assertEqual((p.returncode, p.stderr), (1, b"20050000\n"))
            self.assertEqual(self.source.read_bytes(), PROGRAM)
            self.assertEqual(self.output.read_bytes(), OLD)
            self.assertEqual(self.files(), {self.source.name, self.output.name})


if __name__ == "__main__":
    unittest.main()

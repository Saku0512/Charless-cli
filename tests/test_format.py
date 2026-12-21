"""Byte-level CLI checks shared by the native and VM-only builds."""
import errno
import os
from pathlib import Path
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch


SAMPLES = Path(__file__).resolve().parent
CLI = SAMPLES.parent / "63"
EOL = os.linesep.encode()


def git(cwd, *args):
    # Hooks can redirect even git init/add to the caller's repository or index.
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("GIT_")}
    # Keep the fixture's .gitattributes but ignore system and user settings.
    env.update(HOME=str(cwd), XDG_CONFIG_HOME=str(cwd),
               GIT_CONFIG_NOSYSTEM="1", GIT_ATTR_NOSYSTEM="1")
    return subprocess.check_output(["git", *args], cwd=cwd, env=env, timeout=10)


class Formatter(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.cwd = Path(tmp.name)
        self.source = self.cwd / "例 66.63"

    def invoke(self, *args, data=b"", error=b"", timeout=10):
        # Use pipes even on Windows: text redirection can change jump offsets.
        process = subprocess.run(
            [str(CLI), *args], cwd=self.cwd, input=data, capture_output=True,
            env=dict(os.environ, PATH=str(self.cwd)), timeout=timeout,
        )
        self.assertEqual(process.stderr, error + EOL if error else b"")
        self.assertEqual(process.returncode, 1 if error else 0)
        if error:
            self.assertEqual(process.stdout, b"")
        return process.stdout

    def check(self, raw, expected=None, stdin=None):
        self.source.write_bytes(raw)
        out = self.invoke("66", self.source.name)
        self.assertEqual(self.source.read_bytes(), raw)
        if expected is not None:
            self.assertEqual(out, expected)
        formatted = self.cwd / "66.63"
        formatted.write_bytes(out)
        self.assertEqual(self.invoke("66", formatted.name), out)
        if stdin is not None:
            before = self.invoke("72", self.source.name, data=stdin)
            self.assertEqual(self.invoke("72", formatted.name, data=stdin), before)
        # Both output modes must produce the exact same bytes, even on Windows.
        self.assertEqual(self.invoke("66", "77", self.source.name), b"")
        self.assertEqual(self.source.read_bytes(), out)
        first = self.source.stat()
        self.assertEqual(self.invoke("66", "77", self.source.name), b"")
        second = self.source.stat()
        self.assertEqual((first.st_ino, first.st_mtime_ns), (second.st_ino, second.st_mtime_ns))
        self.assertEqual(self.source.read_bytes(), out)
        self.assertEqual(set(self.cwd.iterdir()), {self.source, formatted})
        return out

    def test_samples(self):
        for i, stdin in enumerate([b"", b"", b"", b"265 265\n", b"39 3\n", b"", b"39 3\n"], 1):
            with self.subTest(sample=i):
                raw = (SAMPLES / f"{i:03}.63").read_bytes()
                out = self.check(raw, stdin=stdin)
                if i == 5:
                    lines = out.splitlines(keepends=True)
                    self.assertEqual(len(lines), 18)
                    self.assertEqual(lines[5], b"7012009900188200\n")
                    self.assertEqual(lines[14], b"7002009900042200\n")
                    self.assertEqual(out[188:], b"".join(lines[15:]))
                    self.assertEqual(out[42:], b"".join(lines[4:]))

    def test_verbatim(self):
        self.check(b"", b"")
        self.check(b" \r\n\t", b"")
        # Encoded NUL, leading zeros, a very long integer and both HALT spellings.
        tokens = [b"01020010265200", b"500200990" + b"0" * 5000 + b"4200",
                  b"5102009900001200", b"000", b"000200"]
        self.check(b"".join(tokens), b"\n".join(tokens) + b"\n", stdin=b"")

    def test_comments(self):
        block = "901200 あ\r\n900200 x 901200".encode()
        line = b"900200   901200  \r\n"
        self.check(b"\t210200" + block + b"  " + line + b"000900200 end",
                   b"210200\n" + block.replace(b"\r\n", b"\n") + b"\n" + line.replace(b"\r\n", b"\n") + b"000\n900200 end\n", stdin=b"")
        self.check(b"  900200 text", b"900200 text\n")

    def test_targets(self):
        # Same jump opcode, distinct destinations: an explicit HALT vs EOF.
        for target in (b"000", b""):
            self.check(b"70020099014200" + target, b"70020099015200\n" +
                       (b"000\n" if target else b""), stdin=b"")
        self.check(b"70020099022200900200 x",
                   b"70020099024200\n900200 x\n", stdin=b"")
        self.check(b" \t7002009902200", b"7002009900200\n")  # loop, never execute
        self.check(b"500200990120070220099033200210200",
                   b"5002009901200\n70220099036200\n210200\n", stdin=b"")
        # UTF-8 bytes and CRLF in a comment count towards the address.
        comment = "900200 例\r\n".encode()
        self.check(b"70020099026200" + comment + b"000",
                   b"70020099026200\n" + comment.replace(b"\r\n", b"\n") + b"000\n", stdin=b"")
        self.check(b"700200990" + b"0" * 63 + b"200", b"700200990" + b"0" * 63 + b"200\n")

    def test_width_growth(self):
        # 92 -> 106 after inserting LF -> 107 after widening the address.
        self.check(b"70020099092200" + b"210200" * 13,
                   b"700200990107200\n" + b"210200\n" * 13, stdin=b"")
        # Shrinking the address must not remove leading zeroes or change the layout again.
        self.check(b" " * 100 + b"700200990100200", b"700200990000200\n")

    def test_cascading_growth(self):
        # First pass puts HALT at 99 and EOF at 103. Widening the second jump
        # pushes HALT to 100, forcing a second expansion of the layout.
        block = b"901200" + b"x" * 56 + b"901200"
        self.check(b"7002009909620070120099099200" + block + b"000",
                   b"700200990101200\n701200990105200\n" + block + b"\n000\n", stdin=b"")

    def test_collision(self):
        # The valid original EOF is 198. The two added LFs would make it 200.
        raw = b"700200990198200" + b"901200" + b"x" * 171 + b"901200"
        self.assertEqual(len(raw), 198)
        self.source.write_bytes(raw)
        self.invoke("72", self.source.name)
        self.invoke("66", self.source.name, error=b"47017001")
        self.invoke("66", "77", self.source.name, error=b"47017001")
        self.assertEqual(self.source.read_bytes(), raw)

        # A later jump would have 1200 inside its address. No valid prefix
        # may reach stdout, and the diagnostic must point to the original byte.
        raw = b"2102007002009901197200901200" + b"x" * 1163 + b"901200"
        self.assertEqual(len(raw), 1197)
        self.source.write_bytes(raw)
        self.invoke("72", self.source.name)
        self.invoke("66", self.source.name, error=b"47017007")
        self.invoke("66", "77", self.source.name, error=b"47017007")
        self.assertEqual(self.source.read_bytes(), raw)
        self.assertEqual(list(self.cwd.iterdir()), [self.source])

    def test_invalid(self):
        for raw, code in [(b"0002005009901200", b"320050010"),
                          (b"7002009901200", b"47007001"),
                          (b"210200901200", b"39019017"),
                          (b"000\0", b"30010004")]:
            with self.subTest(raw=raw):
                self.source.write_bytes(raw)
                self.invoke("66", self.source.name, error=code)
                self.invoke("66", "77", self.source.name, error=code)
                self.assertEqual(self.source.read_bytes(), raw)

    def test_git_preserves_caller_index(self):
        for name in ("index", "worktree"):
            with self.subTest(name=name):
                caller = self.cwd / name / "caller"
                inner = self.cwd / name / "inner"
                caller.mkdir(parents=True)
                inner.mkdir()
                git(caller, "init", "-q")
                source = caller / "77.63"
                source.write_bytes(b"000\n")
                git(caller, "add", "--", source.name)
                staged = git(caller, "ls-files", "--stage")
                source.write_bytes(b"210200000")

                if name == "index":
                    variables = dict(GIT_INDEX_FILE=str(caller / ".git" / "index"))
                else:
                    variables = dict(GIT_DIR=str(caller / ".git"), GIT_WORK_TREE=str(caller))
                with patch.dict(os.environ, variables):
                    git(inner, "init", "-q")
                    (inner / source.name).write_bytes(b"210200\n000\n")
                    git(inner, "add", "--", source.name)
                    self.assertEqual(git(inner, "show", ":77.63"), b"210200\n000\n")
                self.assertEqual(git(caller, "ls-files", "--stage"), staged)
                self.assertEqual(git(caller, "show", ":77.63"), b"000\n")
                self.assertEqual(source.read_bytes(), b"210200000")

    def test_git_ignores_user_config(self):
        home = self.cwd / "home"
        ignore = home / "git" / "ignore"
        ignore.parent.mkdir(parents=True)
        ignore.write_bytes(b"*.63\n")
        config = home / ".gitconfig"
        config.write_bytes(b"[core]\n\texcludesFile = ~/git/ignore\n")
        for name, variables in [
            ("global", dict(HOME=str(home), GIT_CONFIG_GLOBAL=str(config))),
            ("xdg", dict(XDG_CONFIG_HOME=str(home))),
        ]:
            with self.subTest(name=name), patch.dict(os.environ, variables):
                inner = self.cwd / name
                inner.mkdir()
                git(inner, "init", "-q")
                (inner / "77.63").write_bytes(b"000\n")
                git(inner, "add", "--", "77.63")
                self.assertEqual(git(inner, "show", ":77.63"), b"000\n")

    def test_git_round_trip(self):
        git(self.cwd, "init", "-q")
        shutil.copyfile(SAMPLES.parent / ".gitattributes", self.cwd / ".gitattributes")
        path = self.cwd / "77.63"
        for raw in (b"70020099023200900200 x\r",
                    b"70020099070200" + b"900200\r\n" * 7 + b"210200000",
                    b"70020099028200901200\r\n901200000",
                    b"900200 a\r\r\n901200b\r\r\nc\rx901200000"):
            with self.subTest(raw=raw):
                path.write_bytes(raw)
                before = self.invoke("72", path.name)
                out = self.invoke("66", path.name)
                self.assertNotIn(b"\r\n", out)
                self.assertEqual(self.invoke("66", "77", path.name), b"")
                self.assertEqual(path.read_bytes(), out)
                git(self.cwd, "add", "--", path.name)
                staged = git(self.cwd, "show", ":" + path.name)
                self.assertEqual(staged, out)
                path.write_bytes(staged)
                self.assertEqual(self.invoke("72", path.name), before)
                self.assertEqual(self.invoke("66", path.name), staged)

    def test_write_back_failure_does_not_append_to_source_alias(self):
        for raw, args, hardlink in ((b"5009901200", ("66", "77", self.source), False),
                                   (b"000", ("66", "77", self.source, "other.63"), True)):
            with self.subTest(args=args):
                self.source.write_bytes(raw)
                alias = self.cwd / "redirect" if hardlink else self.source
                if hardlink:
                    os.link(self.source, alias)
                try:
                    with alias.open("ab") as sink:
                        result = subprocess.run([str(CLI), *map(str, args)], cwd=self.cwd,
                                                stdout=subprocess.PIPE, stderr=sink, timeout=10)
                    self.assertEqual((result.returncode, result.stdout), (1, b""))
                    self.assertEqual(self.source.read_bytes(), raw)
                    self.assertTrue(alias.samefile(self.source))
                finally:
                    if hardlink:
                        alias.unlink()

    def test_write_arguments(self):
        name = self.source.name
        self.source.write_bytes(b"000")
        for args, code in [
            (["66", "77"], b"10010000"),
            (["66", "77", name, name], b"10020000"),
            (["66", "77", name, "-o", "out"], b"10050000"),
            (["66", "77", "-s", name], b"10050000"),
            (["66", "77", "file.s"], b"10050000"),
            (["66", "77", "file.txt"], b"10630000"),
            (["66", "77", "missing.63"], b"20010000"),
            (["66", name, "77"], b"10020000"),
            (["66", "077", name], b"10020000"),
            (["66", "77", "77", name], b"10020000"),
            (["72", "77", name], b"10020000"),
        ]:
            with self.subTest(args=args):
                self.invoke(*args, error=code)
                self.assertEqual(self.source.read_bytes(), b"000")
                self.assertEqual(list(self.cwd.iterdir()), [self.source])

    @unittest.skipUnless(os.name == "posix", "POSIX input types")
    def test_format_nonregular_input(self):
        directory = self.cwd / "directory.63"
        directory.mkdir()
        pipe = self.cwd / "pipe.63"
        os.mkfifo(pipe)
        link = self.cwd / "link.63"
        link.symlink_to(pipe)
        for path in (directory, pipe, link):
            with self.subTest(path=path.name):
                # No writer will ever open the FIFO.
                self.invoke("66", path.name, error=b"20040000", timeout=3)
        self.assertTrue(directory.is_dir())
        self.assertTrue(stat.S_ISFIFO(pipe.stat().st_mode))
        self.assertTrue(link.is_symlink())
        # Display may follow a link to a regular file. Overwrite still refuses it.
        link.unlink()
        self.source.write_bytes(b"210200000")
        link.symlink_to(self.source)
        self.assertEqual(self.invoke("66", link.name), b"210200\n000\n")
        self.invoke("66", "77", link.name, error=b"20070000")
        self.assertEqual(self.source.read_bytes(), b"210200000")

    def test_write_protection(self):
        self.source.write_bytes(b"000")
        self.source.chmod(stat.S_IREAD)
        try:
            self.invoke("66", "77", self.source.name, error=b"20070000")
            self.assertEqual(self.source.read_bytes(), b"000")
        finally:
            self.source.chmod(stat.S_IREAD | stat.S_IWRITE)
        link = self.cwd / "link.63"
        os.link(self.source, link)
        self.invoke("66", "77", link.name, error=b"20070000")
        self.assertTrue(link.samefile(self.source))
        link.unlink()
        if os.name == "posix":
            link.symlink_to(self.source)
            self.invoke("66", "77", link.name, error=b"20070000")
            self.assertTrue(link.is_symlink())
            link.unlink()
            os.mkfifo(link)
            self.invoke("66", "77", link.name, error=b"20070000")
            link.unlink()
        self.assertEqual(self.source.read_bytes(), b"000")
        self.assertEqual(list(self.cwd.iterdir()), [self.source])

    @unittest.skipUnless(os.name == "posix", "POSIX permissions and file size limit")
    def test_write_failure(self):
        import resource

        def limit():
            resource.setrlimit(resource.RLIMIT_FSIZE, (4, 4))

        self.source.write_bytes(b"210200000")
        self.source.chmod(0o640)
        original = self.source.stat()
        result = subprocess.run([str(CLI), "66", "77", self.source.name], cwd=self.cwd,
                                capture_output=True, timeout=10, preexec_fn=limit)
        self.assertEqual((result.returncode, result.stdout, result.stderr), (1, b"", b"20050000\n"))
        self.assertEqual(self.source.stat().st_ino, original.st_ino)
        self.assertEqual(self.source.read_bytes(), b"210200000")
        self.assertEqual(list(self.cwd.iterdir()), [self.source])
        self.assertEqual(self.invoke("66", "77", self.source.name), b"")
        self.assertEqual(self.source.read_bytes(), b"210200\n000\n")
        self.assertEqual(stat.S_IMODE(self.source.stat().st_mode), 0o640)

    @unittest.skipUnless(os.name == "posix", "POSIX output limits")
    def test_stdout_limit(self):
        import resource

        def limit():
            resource.setrlimit(resource.RLIMIT_FSIZE, (4, 4))

        for raw in (b"210200000", b"900200" + b"x" * 65536):
            with self.subTest(size=len(raw)):
                self.source.write_bytes(raw)
                dest = self.cwd / "out.63"
                with dest.open("wb") as out:
                    result = subprocess.run([str(CLI), "66", self.source.name], cwd=self.cwd,
                                            stdout=out, stderr=subprocess.PIPE, timeout=10,
                                            preexec_fn=limit)
                self.assertEqual((result.returncode, result.stderr), (1, b"20050000\n"))
                self.assertLessEqual(dest.stat().st_size, 4)
                self.assertEqual(self.source.read_bytes(), raw)

    def test_regular_stdout_respects_output_lock(self):
        raw = b"210200000"
        self.source.write_bytes(raw)
        dest = self.cwd / "out.63"
        dest.write_bytes(b"keep")
        with dest.open("r+b") as holder, dest.open("ab") as out:
            if os.name == "nt":
                import msvcrt
                # A byte outside the append range must still block a writer:
                # the entire regular file is locked, just as for a listing.
                msvcrt.locking(holder.fileno(), msvcrt.LK_NBLCK, 1)
                unlock = lambda: msvcrt.locking(holder.fileno(), msvcrt.LK_UNLCK, 1)
            else:
                import fcntl
                fcntl.lockf(holder, fcntl.LOCK_EX | fcntl.LOCK_NB)
                unlock = lambda: fcntl.lockf(holder, fcntl.LOCK_UN)
            try:
                for stderr in (subprocess.PIPE, subprocess.STDOUT):
                    result = subprocess.run([str(CLI), "66", self.source.name], cwd=self.cwd,
                                            stdout=out, stderr=stderr, timeout=5)
                    self.assertEqual(result.returncode, 1)
                    if stderr == subprocess.PIPE:
                        self.assertEqual(result.stderr, b"20050000" + EOL)
            finally:
                unlock()
            self.assertEqual(dest.read_bytes(), b"keep")
            result = subprocess.run([str(CLI), "66", self.source.name], cwd=self.cwd,
                                    stdout=out, stderr=subprocess.PIPE, timeout=5)
            self.assertEqual((result.returncode, result.stderr), (0, b""))
        self.assertEqual(dest.read_bytes(), b"keep210200\n000\n")
        self.assertEqual(self.source.read_bytes(), raw)

    @unittest.skipUnless(os.name == "posix", "POSIX closed pipe")
    def test_closed_pipe(self):
        self.source.write_bytes(b"210200000")
        reader, writer = os.pipe()
        os.close(reader)
        with os.fdopen(writer, "wb") as out:
            result = subprocess.run([str(CLI), "66", self.source.name], cwd=self.cwd,
                                    stdout=out, stderr=subprocess.PIPE, timeout=10)
        self.assertEqual((result.returncode, result.stderr), (1, b"20050000\n"))
        self.assertEqual(self.source.read_bytes(), b"210200000")

    @unittest.skipUnless(os.name == "posix", "POSIX mode bits")
    def test_special_modes(self):
        for bit in (stat.S_ISVTX, stat.S_ISUID, stat.S_ISGID):
            with self.subTest(bit=bit):
                self.source.write_bytes(b"210200000")
                mode = bit | 0o750
                self.source.chmod(mode)
                if stat.S_IMODE(self.source.stat().st_mode) != mode:
                    self.skipTest("filesystem does not retain this mode")
                original = self.source.stat()
                if bit == stat.S_ISVTX:
                    self.assertEqual(self.invoke("66", "77", self.source.name), b"")
                    self.assertEqual(self.source.read_bytes(), b"210200\n000\n")
                else:
                    self.invoke("66", "77", self.source.name, error=b"20070000")
                    self.assertEqual(self.source.stat().st_ino, original.st_ino)
                    self.assertEqual(self.source.read_bytes(), b"210200000")
                self.assertEqual(stat.S_IMODE(self.source.stat().st_mode), mode)
                self.assertEqual(list(self.cwd.iterdir()), [self.source])

    @unittest.skipUnless(sys.platform == "linux", "Linux user attributes")
    def test_write_xattrs(self):
        self.source.write_bytes(b"210200000")
        attrs = {"user.charless": b"QA\x00\xff", "user.empty": b""}
        for key, value in attrs.items():
            try:
                os.setxattr(self.source, key, value)
            except OSError as error:
                if error.errno == errno.ENOTSUP:
                    self.skipTest("filesystem lacks user xattrs")
                raise
        self.invoke("66", "77", self.source.name)
        self.assertEqual(self.source.read_bytes(), b"210200\n000\n")
        for key, value in attrs.items():
            self.assertEqual(os.getxattr(self.source, key), value)

    @unittest.skipUnless(sys.platform == "linux", "Linux POSIX ACLs")
    def test_write_acl(self):
        # Linux ACL xattr v2: owner rw-, group ---, mask r--, other ---.
        # Mode 0640 alone would grant read access to the owning group.
        acl = struct.pack("<I", 2) + b"".join(
            struct.pack("<HHI", tag, perm, 0xffffffff)
            for tag, perm in [(1, 6), (4, 0), (16, 4), (32, 0)])
        access = "system.posix_acl_access"
        # /tmp may be a tmpfs without ACL support. Try the checkout as well.
        for base in (None, SAMPLES):
            with tempfile.TemporaryDirectory(dir=base) as directory:
                source = Path(directory).resolve() / "1.63"
                source.write_bytes(b"210200000")
                try:
                    os.setxattr(source, access, acl)
                except OSError as error:
                    if error.errno in (errno.ENOTSUP, errno.EINVAL):
                        continue
                    raise
                self.invoke("66", "77", str(source))
                self.assertEqual(source.read_bytes(), b"210200\n000\n")
                self.assertEqual(stat.S_IMODE(source.stat().st_mode), 0o640)
                self.assertEqual(os.getxattr(source, access), acl)

                # A new file may inherit a default ACL that the original lacks.
                os.removexattr(source, access)
                source.write_bytes(b"000")
                os.setxattr(directory, "system.posix_acl_default", acl)
                self.invoke("66", "77", str(source))
                self.assertEqual(source.read_bytes(), b"000\n")
                self.assertNotIn(access, os.listxattr(source))
                self.assertEqual(stat.S_IMODE(source.stat().st_mode), 0o640)
                return
        self.skipTest("filesystem lacks POSIX ACL support")

    @unittest.skipUnless(sys.platform == "darwin", "macOS inherited ACLs")
    def test_changed_parent_acl(self):
        self.source.write_bytes(b"210200000")
        self.source.chmod(0o600)
        original = self.source.stat()
        # Only files created after this change inherit the new read permission.
        subprocess.run(["/bin/chmod", "+a", "everyone allow read,file_inherit", self.cwd],
                       check=True, timeout=10)
        try:
            self.invoke("66", "77", self.source.name, error=b"20070000")
            self.assertEqual(self.source.stat().st_ino, original.st_ino)
            self.assertEqual(self.source.read_bytes(), b"210200000")
            self.assertEqual(list(self.cwd.iterdir()), [self.source])
        finally:
            subprocess.run(["/bin/chmod", "-N", self.cwd], check=True, timeout=10)

    @unittest.skipUnless(sys.platform == "darwin", "macOS parent ACL protection")
    def test_parent_acl_that_grants_child_deletion_is_unsafe(self):
        self.source.write_bytes(b"210200000")
        original = self.source.stat()
        subprocess.run(["/bin/chmod", "+a", "everyone allow delete_child", self.cwd],
                       check=True, timeout=10)
        try:
            self.invoke("66", "77", self.source.name, error=b"20070000")
            self.assertEqual(self.source.stat().st_ino, original.st_ino)
            self.assertEqual(self.source.read_bytes(), b"210200000")
            self.assertEqual(list(self.cwd.iterdir()), [self.source])
        finally:
            subprocess.run(["/bin/chmod", "-N", self.cwd], check=True, timeout=10)

    @unittest.skipUnless(sys.platform == "linux", "Linux directory permissions")
    def test_searchable_parent(self):
        self.source.write_bytes(b"210200000")
        self.cwd.chmod(0o300)
        try:
            if os.access(self.cwd, os.R_OK):
                self.skipTest("privileged user can still list the directory")
            self.invoke("66", "77", str(self.source))
            self.assertEqual(self.source.read_bytes(), b"210200\n000\n")
        finally:
            self.cwd.chmod(0o700)
        self.assertEqual(list(self.cwd.iterdir()), [self.source])

    @unittest.skipUnless(os.name == "posix", "POSIX parent protection")
    def test_unsafe_shared_parent_rejects_changes_but_not_noop(self):
        self.source.write_bytes(b"210200000")
        original = self.source.stat()
        self.cwd.chmod(0o777)
        try:
            self.invoke("66", "77", str(self.source), error=b"20070000")
            self.assertEqual(self.source.stat().st_ino, original.st_ino)
            self.assertEqual(self.source.read_bytes(), b"210200000")
            self.assertEqual(list(self.cwd.iterdir()), [self.source])
            self.source.write_bytes(b"210200\n000\n")
            self.invoke("66", "77", str(self.source))
            self.assertEqual(self.source.stat().st_ino, original.st_ino)
            self.source.write_bytes(b"210200000")
            self.cwd.chmod(0o1777)
            self.invoke("66", "77", str(self.source))
            self.assertEqual(self.source.read_bytes(), b"210200\n000\n")
        finally:
            self.cwd.chmod(0o700)
        self.assertEqual(list(self.cwd.iterdir()), [self.source])

    @unittest.skipUnless(os.name == "posix", "POSIX advisory locks")
    def test_busy_target(self):
        import fcntl

        self.source.write_bytes(b"210200000")
        with self.source.open("r+b") as other:
            fcntl.flock(other, fcntl.LOCK_EX)
            self.invoke("66", "77", self.source.name, error=b"20070000")
        self.assertEqual(self.source.read_bytes(), b"210200000")
        self.assertEqual(list(self.cwd.iterdir()), [self.source])

    @unittest.skipUnless(os.name == "nt", "Windows file sharing")
    def test_windows_replace_failure(self):
        self.source.write_bytes(b"210200000")
        # The open handle allows ordinary access but not replacement.
        with self.source.open("rb"):
            self.invoke("66", "77", self.source.name, error=b"20030000")
        self.assertEqual(self.source.read_bytes(), b"210200000")
        self.assertEqual(list(self.cwd.iterdir()), [self.source])

    def test_arguments(self):
        self.source.write_bytes(b"000")
        name = self.source.name
        for mode in ("fmt", "066", "66x", "0x66"):
            result = subprocess.run([str(CLI), mode, name], cwd=self.cwd, input=b"",
                                    capture_output=True, timeout=10)
            self.assertEqual(result.returncode, 1)
            self.assertEqual(result.stdout, b"")
            self.assertRegex(result.stderr, rb"\A[0-9]{8,}\r?\n\Z")
        self.invoke("66", error=b"10010000")
        self.invoke("66", name, name, error=b"10020000")
        self.invoke("66", name, "-o", "out", error=b"10050000")
        self.invoke("66", "-s", name, error=b"10050000")
        self.invoke("66", "file.s", error=b"10050000")
        self.invoke("66", "file.txt", error=b"10630000")
        self.invoke("66", "missing.63", error=b"20010000")
        self.assertEqual(list(self.cwd.iterdir()), [self.source])


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        CLI = Path(sys.argv.pop(1)).resolve()
    unittest.main()

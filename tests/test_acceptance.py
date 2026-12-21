#!/usr/bin/env python3
"""Independent acceptance vectors shared with the real Web Playground UI.

CLI input has a finite EOF; the GUI waits for additional input. All error
vectors supply enough input to elicit a genuine diagnostic on both platforms.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent
CASES = json.loads((ROOT / 'acceptance_cases.json').read_text(encoding='utf-8'))

parser = argparse.ArgumentParser()
parser.add_argument('cli', type=Path)
parser.add_argument('--native', action='store_true')
args, remaining = parser.parse_known_args()
CLI = args.cli.resolve()


class Acceptance(unittest.TestCase):
    def test_vectors(self):
        for case in CASES:
            with self.subTest(case=case['name']), tempfile.TemporaryDirectory() as directory:
                directory = Path(directory)
                source = directory / 'acceptance.63'
                source.write_bytes((ROOT / case['file']).read_bytes() if 'file' in case
                                   else case['source'].encode('utf-8'))
                data = case['stdin'].encode('ascii')
                stdout = case['stdout'].encode('utf-8')
                diagnostic = (case['diagnostic'] + os.linesep).encode('ascii') if 'diagnostic' in case else b''
                expected = (int(bool(diagnostic)), stdout, diagnostic)
                result = subprocess.run([str(CLI), '72', str(source)], input=data,
                                        capture_output=True, cwd=directory, timeout=20)
                self.assertEqual((result.returncode, result.stdout, result.stderr), expected)
                if args.native:
                    # Syntax failures are emitted at compilation; runtime failures
                    # must come from the executable (not the compiler).
                    exe = directory / ('acceptance.exe' if os.name == 'nt' else 'acceptance')
                    compiled = subprocess.run([str(CLI), str(source), '-o', str(exe)],
                                              capture_output=True, cwd=directory, timeout=20)
                    if case['name'] == 'syntax-error-after-halt':
                        self.assertEqual((compiled.returncode, compiled.stdout, compiled.stderr), expected)
                        self.assertFalse(exe.exists())
                    else:
                        self.assertEqual((compiled.returncode, compiled.stderr), (0, b''))
                        native = subprocess.run([str(exe)], input=data, capture_output=True,
                                                cwd=directory, timeout=20)
                        self.assertEqual((native.returncode, native.stdout, native.stderr), expected)


if __name__ == '__main__':
    unittest.main(argv=[__file__, *remaining])

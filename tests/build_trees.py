#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""The ninja trees tools/build keeps start over with another toolchain or LLVM: ninja itself sees only times and commands."""
import os
from pathlib import Path
import runpy
import tempfile
import tomllib
import unittest
from unittest.mock import patch

TOOLS = Path(__file__).resolve().parents[1] / 'tools'


class BuildTrees(unittest.TestCase):
    def test_shared_inputs_select_the_tests_that_build_them(self):
        tests = tomllib.loads(Path(__file__).with_name('host-tests.toml').read_text())['test']
        paths = {test['name']: tuple(test['paths']) for test in tests}
        for name in ('compiler', 'backend'):
            for source in ('nir_commands.h', 'tools/metal_backend.py', 'pins/mesa.lock.toml'):
                with self.subTest(test=name, source=source):
                    self.assertTrue(source.startswith(paths[name]))
        self.assertTrue('SurfacePixels.h'.startswith(paths['backend']))

    def test_ninja_trees_start_over_with_another_toolchain_or_llvm(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)

        def ninja_tree(script, tree, make):
            """Whether MAKE, a build in TREE, kept what an earlier one left there."""
            def run(*command, **_):
                tree.mkdir(parents=True, exist_ok=True)
                (tree / 'compile_commands.json').write_text('[]')

            def kept(toolchain):
                with patch.dict(script['main'].__globals__, run=run, ROOT=root), patch.dict(os.environ, TOOLCHAIN=toolchain):
                    make(script)
                left = (tree / 'object.o').is_file()
                (tree / 'object.o').write_bytes(b'')
                return left
            return kept

        archive = root / 'llvm/llvm.sha256'
        archive.parent.mkdir()
        archive.write_text('1' * 64)
        compiler = ninja_tree(runpy.run_path(str(TOOLS / 'metal_compiler.py')), root / 'llvm-build',
                              lambda script: script['build_llvm']('/macos-sdk', [], '1'))
        backend = ninja_tree(runpy.run_path(str(TOOLS / 'metal_backend.py')), root / 'driver',
                             lambda script: script['Build'](root / 'mesa', root / 'driver', []))
        for kept in (compiler, backend):
            self.assertEqual([kept('image-a sdk'), kept('image-a sdk'), kept('image-b sdk'), kept('image-b sdk')],
                             [False, True, False, True])
        archive.write_text('2' * 64)
        self.assertEqual([compiler('image-b sdk'), compiler('image-b sdk')], [False, True])


if __name__ == '__main__':
    unittest.main()

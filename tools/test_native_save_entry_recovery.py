#!/usr/bin/env python3
"""Check interrupted checkpoints recover before public multiplayer entry checks."""

import argparse
import os
import pathlib
import tempfile

from test_native_map_exit_preflight import (
    compile_command, link_command, run_bounded, without_dependency_outputs,
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build_directory', type=pathlib.Path)
    args = parser.parse_args()
    build = args.build_directory.resolve()
    source = pathlib.Path(__file__).resolve().parents[1]
    compile_arguments, compile_directory = compile_command(build, source, 'src/game/loadsave.cc')
    compile_arguments = without_dependency_outputs(compile_arguments)
    link_arguments = without_dependency_outputs(link_command(build))
    excluded_suffixes = ('/game/loadsave.cc.o', '/plib/gnw/winmain.cc.o')
    excluded = [argument for argument in link_arguments if argument.endswith(excluded_suffixes)]
    if len(excluded) != 2 or '-o' not in link_arguments:
        parser.error('could not identify native save and desktop entry objects')
    link_arguments = [argument for argument in link_arguments if argument not in excluded]
    temporary_root = os.environ.get('TMPDIR')
    if temporary_root is None and pathlib.Path('/var/tmp').is_dir():
        temporary_root = '/var/tmp'
    with tempfile.TemporaryDirectory(prefix='fallout-save-entry-recovery-', dir=temporary_root) as directory:
        root = pathlib.Path(directory)
        obj = root / 'probe.o'
        binary = root / 'probe'
        data = root / 'data'
        data.mkdir()
        compile_arguments[compile_arguments.index('-c') + 1] = str(source / 'tests/native_save_entry_recovery_test.cc')
        compile_arguments[compile_arguments.index('-o') + 1] = str(obj)
        run_bounded(compile_arguments, cwd=compile_directory, timeout=240)
        link_arguments[link_arguments.index('-o') + 1] = str(binary)
        link_arguments.insert(link_arguments.index('-o'), str(obj))
        run_bounded(link_arguments, cwd=build, timeout=60)
        run_bounded([str(binary), str(data)], timeout=30)
    print('NATIVE_SAVE_ENTRY_RECOVERY_PASS controls=8 temporary_build_removed=1', flush=True)


if __name__ == '__main__':
    main()

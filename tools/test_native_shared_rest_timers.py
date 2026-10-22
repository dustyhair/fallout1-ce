#!/usr/bin/env python3
"""Check native timer dispatch stops at shared defeat without consuming later effects."""

import argparse
import os
import pathlib
import subprocess
import tempfile

from test_native_map_exit_preflight import (
    compile_command, link_command, without_dependency_outputs,
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build_directory', type=pathlib.Path)
    args = parser.parse_args()
    build = args.build_directory.resolve()
    source = pathlib.Path(__file__).resolve().parents[1]
    link_arguments = without_dependency_outputs(link_command(build))
    excluded_suffixes = (
        '/multiplayer/network_world.cc.o', '/game/queue.cc.o',
        '/game/critter.cc.o', '/plib/gnw/winmain.cc.o',
    )
    excluded = [argument for argument in link_arguments if argument.endswith(excluded_suffixes)]
    if len(excluded) != len(excluded_suffixes) or '-o' not in link_arguments:
        parser.error('could not identify native world, queue, critter, and desktop entry objects')
    link_arguments = [argument for argument in link_arguments if argument not in excluded]
    temporary_root = os.environ.get('TMPDIR')
    if temporary_root is None and pathlib.Path('/var/tmp').is_dir():
        temporary_root = '/var/tmp'
    with tempfile.TemporaryDirectory(prefix='fallout-shared-rest-timers-', dir=temporary_root) as directory:
        root = pathlib.Path(directory)
        objects = []
        for original, replacement, name in (
            ('src/multiplayer/network_world.cc', 'tests/native_shared_rest_timers_test.cc', 'world'),
            ('src/game/critter.cc', 'tests/native_shared_rest_timers_critter.cc', 'critter'),
            ('src/game/queue.cc', 'src/game/queue.cc', 'queue'),
        ):
            arguments, cwd = compile_command(build, source, original)
            arguments = without_dependency_outputs(arguments)
            if '-c' not in arguments or '-o' not in arguments:
                parser.error('unsupported native compiler command')
            obj = root / (name + '.o')
            arguments[arguments.index('-c') + 1] = str(source / replacement)
            arguments[arguments.index('-o') + 1] = str(obj)
            subprocess.run(arguments, cwd=cwd, check=True, timeout=120)
            objects.append(str(obj))
        binary = root / 'probe'
        link_arguments[link_arguments.index('-o') + 1] = str(binary)
        position = link_arguments.index('-o')
        link_arguments[position:position] = objects
        subprocess.run(link_arguments, cwd=build, check=True, timeout=60)
        subprocess.run([str(binary)], check=True, timeout=15)
    print('NATIVE_SHARED_REST_TIMERS_PASS controls=10 native_callbacks=1 temporary_build_removed=1', flush=True)


if __name__ == '__main__':
    main()

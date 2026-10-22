#!/usr/bin/env python3
"""Check partial peer loss reaches native world-map controller takeover."""

import argparse
import os
import pathlib
import subprocess
import tempfile

from test_native_map_exit_preflight import compile_command, link_command, without_dependency_outputs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build_directory', type=pathlib.Path)
    args = parser.parse_args()
    build = args.build_directory.resolve()
    source = pathlib.Path(__file__).resolve().parents[1]
    link_arguments = without_dependency_outputs(link_command(build))
    excluded_suffixes = ('/multiplayer/network_world.cc.o',
                         '/multiplayer/network_runtime.cc.o', '/plib/gnw/winmain.cc.o')
    excluded = [argument for argument in link_arguments if argument.endswith(excluded_suffixes)]
    if len(excluded) != 3 or '-o' not in link_arguments:
        parser.error('could not identify native world, runtime and desktop entry objects')
    link_arguments = [argument for argument in link_arguments if argument not in excluded]
    temporary_root = os.environ.get('TMPDIR')
    if temporary_root is None and pathlib.Path('/var/tmp').is_dir():
        temporary_root = '/var/tmp'
    with tempfile.TemporaryDirectory(prefix='fallout-worldmap-disconnect-', dir=temporary_root) as directory:
        root = pathlib.Path(directory)
        objects = []
        for unit in ('world', 'runtime'):
            arguments, working_directory = compile_command(
                build, source, f'src/multiplayer/network_{unit}.cc')
            arguments = without_dependency_outputs(arguments)
            if '-c' not in arguments or '-o' not in arguments:
                parser.error('unsupported native compiler command')
            obj = root / f'{unit}.o'
            arguments[arguments.index('-c') + 1] = str(source / f'tests/native_worldmap_disconnect_{unit}.cc')
            arguments[arguments.index('-o') + 1] = str(obj)
            subprocess.run(arguments, cwd=working_directory, check=True, timeout=120)
            objects.append(str(obj))
        binary = root / 'probe'
        link_arguments[link_arguments.index('-o') + 1] = str(binary)
        insertion = link_arguments.index('-o')
        link_arguments[insertion:insertion] = objects
        subprocess.run(link_arguments, cwd=build, check=True, timeout=90)
        subprocess.run([str(binary)], check=True, timeout=15)
    print('NATIVE_WORLDMAP_DISCONNECT_PASS controls=4 runtime_ingress=1 temporary_build_removed=1', flush=True)


if __name__ == '__main__':
    main()

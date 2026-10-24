#!/usr/bin/env python3
"""Check rejected map exits preserve native actors and queued effects."""

import argparse
import json
import os
import pathlib
import shlex
import signal
import subprocess
import tempfile


def run_bounded(arguments, *, cwd=None, timeout):
    """Stop the complete compiler or probe process group on timeout."""
    with subprocess.Popen(arguments, cwd=cwd, start_new_session=True) as process:
        try:
            result = process.wait(timeout=timeout)
        except BaseException:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            process.wait()
            raise
        if result != 0:
            raise subprocess.CalledProcessError(result, arguments)


def unwrap_command(arguments):
    if arguments[:2] == [':', '&&']:
        arguments = arguments[2:]
    if arguments[-2:] == ['&&', ':']:
        arguments = arguments[:-2]
    if any(argument in ('&&', '||', ';', '|') for argument in arguments):
        raise RuntimeError('unsupported shell wrapper in native build command')
    return arguments


def ninja_commands(build):
    return subprocess.check_output(
        ['ninja', '-C', str(build), '-t', 'commands', 'fallout-ce'],
        text=True, timeout=30).splitlines()


def compile_command(build, source, sourcefile='src/multiplayer/network_world.cc'):
    target = source / sourcefile
    database = build / 'compile_commands.json'
    if database.is_file():
        for entry in json.loads(database.read_text()):
            directory = pathlib.Path(entry['directory'])
            filename = pathlib.Path(entry['file'])
            if not filename.is_absolute():
                filename = directory / filename
            if filename.resolve() == target:
                arguments = entry.get('arguments')
                if arguments is None:
                    arguments = shlex.split(entry['command'])
                return unwrap_command(arguments), directory
        raise RuntimeError(f'compile database has no command for {sourcefile}')
    # Older Makefile build directories may predate compile-command export.
    flags_file = build / 'CMakeFiles/fallout-ce.dir/flags.make'
    if flags_file.is_file():
        lines = flags_file.read_text().splitlines()
        cache = (build / 'CMakeCache.txt').read_text().splitlines()
        compiler = next(line.split('=', 1)[1] for line in cache
                        if line.startswith('CMAKE_CXX_COMPILER:FILEPATH='))
        arguments = [compiler]
        for variable in ('CXX_DEFINES', 'CXX_INCLUDES', 'CXX_FLAGS'):
            line = next(line for line in lines if line.startswith(variable + ' ='))
            arguments.extend(shlex.split(line.split('=', 1)[1]))
        arguments.extend(['-c', str(target), '-o', 'probe.o'])
        return arguments, build
    for command in ninja_commands(build):
        arguments = unwrap_command(shlex.split(command))
        if '-c' in arguments:
            filename = pathlib.Path(arguments[arguments.index('-c') + 1])
            if not filename.is_absolute():
                filename = build / filename
            if filename.resolve() == target:
                return arguments, build
    raise RuntimeError(f'could not locate compilation for {sourcefile}')


def link_command(build):
    link_file = build / 'CMakeFiles/fallout-ce.dir/link.txt'
    if link_file.is_file():
        return unwrap_command(shlex.split(link_file.read_text()))
    for command in reversed(ninja_commands(build)):
        arguments = unwrap_command(shlex.split(command))
        if '-o' in arguments and pathlib.Path(arguments[arguments.index('-o') + 1]).name == 'fallout-ce':
            return arguments
    raise RuntimeError('could not locate native game link command')


def without_dependency_outputs(arguments):
    result = []
    index = 0
    while index < len(arguments):
        argument = arguments[index]
        if argument in ('-MF', '-MT', '-MQ'):
            index += 2
            continue
        if argument not in ('-MD', '-MMD', '-MP') and not argument.startswith('-Wl,--dependency-file='):
            result.append(argument)
        index += 1
    return result


def main(probe_filename='native_map_exit_preflight_test.cc', label='NATIVE_MAP_EXIT_PREFLIGHT'):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build_directory', type=pathlib.Path)
    args = parser.parse_args()
    build = args.build_directory.resolve()
    source = pathlib.Path(__file__).resolve().parents[1]
    compile_arguments, compile_directory = compile_command(build, source)
    compile_arguments = without_dependency_outputs(compile_arguments)
    link_arguments = without_dependency_outputs(link_command(build))
    excluded_suffixes = ('/multiplayer/network_world.cc.o', '/plib/gnw/winmain.cc.o')
    excluded = [argument for argument in link_arguments if argument.endswith(excluded_suffixes)]
    if len(excluded) != 2:
        parser.error('could not identify native world bridge and desktop entry objects')
    link_arguments = [argument for argument in link_arguments if argument not in excluded]
    if '-c' not in compile_arguments or '-o' not in compile_arguments or '-o' not in link_arguments:
        parser.error('unsupported native compiler or linker command')
    temporary_root = os.environ.get('TMPDIR')
    if temporary_root is None and pathlib.Path('/var/tmp').is_dir():
        temporary_root = '/var/tmp'
    with tempfile.TemporaryDirectory(prefix='fallout-map-exit-preflight-', dir=temporary_root) as directory:
        root = pathlib.Path(directory)
        obj = root / 'probe.o'
        binary = root / 'probe'
        compile_arguments[compile_arguments.index('-c') + 1] = str(source / 'tests' / probe_filename)
        compile_arguments[compile_arguments.index('-o') + 1] = str(obj)
        run_bounded(compile_arguments, cwd=compile_directory, timeout=240)
        link_arguments[link_arguments.index('-o') + 1] = str(binary)
        link_arguments.insert(link_arguments.index('-o'), str(obj))
        run_bounded(link_arguments, cwd=build, timeout=60)
        run_bounded([str(binary)], timeout=15)
    print(f'{label}_PASS native_callbacks=1 temporary_build_removed=1', flush=True)


if __name__ == '__main__':
    main()

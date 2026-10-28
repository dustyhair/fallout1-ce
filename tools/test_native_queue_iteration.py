#!/usr/bin/env python3
"""Check callback-safe native queue traversal with AddressSanitizer on queue.cc."""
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
    compile_args, compile_directory = compile_command(build, source, 'src/game/queue.cc')
    compile_args = without_dependency_outputs(compile_args)
    link = without_dependency_outputs(link_command(build))
    excluded = [arg for arg in link
                if arg.endswith(('/game/queue.cc.o', '/plib/gnw/winmain.cc.o'))]
    if len(excluded) != 2:
        parser.error('could not identify native queue and desktop entry objects')
    link = [arg for arg in link if arg not in excluded]
    if '-c' not in compile_args or '-o' not in compile_args or '-o' not in link:
        parser.error('unsupported native compiler or linker command')
    with tempfile.TemporaryDirectory(prefix='fallout-native-queue-iteration-',
                                     dir=os.environ.get('TMPDIR')) as directory:
        root = pathlib.Path(directory)
        obj = root / 'probe.o'
        binary = root / 'probe'
        compile_args[1:1] = ['-I', str(source / 'src')]
        compile_args[compile_args.index('-c') + 1] = str(source / 'tests/native_queue_iteration_test.cc')
        compile_args[compile_args.index('-o') + 1] = str(obj)
        compile_args += ['-fsanitize=address', '-g', '-O1']
        run_bounded(compile_args, cwd=compile_directory, timeout=60)
        link[link.index('-o') + 1] = str(binary)
        link.insert(1, str(obj))
        link.append('-fsanitize=address')
        run_bounded(link, cwd=build, timeout=60)
        previous_asan = os.environ.get('ASAN_OPTIONS')
        os.environ['ASAN_OPTIONS'] = 'detect_leaks=0'
        try:
            run_bounded([str(binary)], timeout=30)
        finally:
            if previous_asan is None:
                os.environ.pop('ASAN_OPTIONS', None)
            else:
                os.environ['ASAN_OPTIONS'] = previous_asan
    print('NATIVE_QUEUE_ITERATION_PASS sanitizer_scope=native_queue callback_mutation=safe')


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""Check native visited-map doors against a pristine replica in private profiles."""

import argparse
import os
import pathlib
import re
import shutil
import signal
import socket
import subprocess
import tempfile
import time

import test_native_multiplayer_snapshot_creation as creation
from test_native_map_exit_preflight import (
    compile_command, link_command, without_dependency_outputs,
)


def compile_fixture(build, source, root):
    link = without_dependency_outputs(link_command(build))
    pinned = root / 'source'
    shutil.copytree(source / 'src', pinned / 'src')
    shutil.copytree(source / 'tests', pinned / 'tests',
                    ignore=shutil.ignore_patterns('__pycache__'))
    originals = {}
    for index, argument in enumerate(link):
        if not argument.endswith(('.o', '.a')):
            continue
        original = pathlib.Path(argument)
        if not original.is_absolute():
            original = build / original
        target = root / f'linked-{index}-{original.name}'
        shutil.copy2(original, target)
        originals[original.name] = index
        link[index] = str(target)
    fixtures = dict(creation.FIXTURES)
    fixtures['src/multiplayer/network_world.cc'] = 'native_visited_map_doors_world.cc'
    for relative, fixture in fixtures.items():
        arguments, working_directory = compile_command(build, source, relative)
        arguments = without_dependency_outputs(arguments)
        output = root / (fixture + '.o')
        arguments[arguments.index('-c') + 1] = str(pinned / 'tests' / fixture)
        arguments[arguments.index('-o') + 1] = str(output)
        arguments[1:1] = ['-I', str(pinned / 'src'), '-I', str(pinned / 'tests')]
        subprocess.run(arguments, cwd=working_directory, check=True, timeout=240)
        link[originals[pathlib.Path(relative).name + '.o']] = str(output)
    binary = root / 'fallout-ce-fixture'
    link[link.index('-o') + 1] = str(binary)
    subprocess.run(link, cwd=build, check=True, timeout=120)
    return binary


def prepare_profile(directory, binary, data_root):
    directory.mkdir()
    shutil.copy2(binary, directory / 'fallout-ce')
    shutil.copytree(
        creation.installed_file(data_root, 'data'),
        directory / 'DATA',
        ignore=shutil.ignore_patterns('SAVEGAME', 'savegame', '*.SAV', '*.sav'),
    )
    for name in ('master.dat', 'critter.dat'):
        (directory / name).symlink_to(creation.installed_file(data_root, name))
    config = creation.installed_file(data_root, 'fallout.cfg').read_text()
    settings = (
        ('master_dat', 'master.dat'),
        ('critter_dat', 'critter.dat'),
        ('master_patches', 'DATA'),
        ('critter_patches', 'DATA'),
        ('width', '640'),
        ('height', '480'),
    )
    for key, value in settings:
        config = re.sub(r'(?m)^' + key + r'\s*=.*$', key + '=' + value, config)
    config = re.sub(r'(?m)^enabled\s*=\s*1\s*$', 'enabled=0', config)
    (directory / 'fallout.cfg').write_text(config)


def stop_processes(processes):
    for _, process in processes:
        if process.poll() is not None:
            continue
        os.killpg(process.pid, signal.SIGTERM)
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            os.killpg(process.pid, signal.SIGKILL)
            process.wait(timeout=5)


def run_fixture(root, binary, data_root):
    with socket.socket() as reservation:
        reservation.bind(('127.0.0.1', 0))
        port = reservation.getsockname()[1]
    processes = []
    environment = dict(os.environ, SDL_AUDIODRIVER='dummy', SDL_RENDER_DRIVER='software')
    try:
        for role in ('host', 'guest'):
            directory = root / role
            prepare_profile(directory, binary, data_root)
            endpoint = (
                f'--multiplayer-host={port}'
                if role == 'host'
                else f'--multiplayer-join=127.0.0.1:{port}'
            )
            command = [
                'xvfb-run', '-a', '--server-args=-screen 0 640x480x24',
                './fallout-ce', endpoint, '--multiplayer-smoke-test',
            ]
            with (directory / 'game.log').open('w') as output:
                process = subprocess.Popen(
                    command, cwd=directory, env=environment, stdout=output,
                    stderr=subprocess.STDOUT, start_new_session=True,
                )
            processes.append((directory, process))
            if role == 'host':
                deadline = time.monotonic() + 25
                while 'WAITING ON PORT' not in (directory / 'game.log').read_text():
                    if process.poll() is not None or time.monotonic() > deadline:
                        raise RuntimeError('host startup failed')
                    time.sleep(0.1)
        deadline = time.monotonic() + 150
        while any(process.poll() is None for _, process in processes):
            if time.monotonic() > deadline:
                raise RuntimeError('visited-map fixture timed out')
            time.sleep(0.1)
        for directory, process in processes:
            log = (directory / 'game.log').read_text(errors='replace')
            if process.returncode != 0 or 'MULTIPLAYER_SMOKE_TEST_PASS' not in log:
                raise RuntimeError(
                    f'{directory.name} exited {process.returncode}:\n{log[-12000:]}'
                )
        guest_log = (root / 'guest/game.log').read_text(errors='replace')
        for line in guest_log.splitlines():
            if line.startswith(('NATIVE_VISITED_DOOR_REJECT', 'NATIVE_VISITED_DOORS_PASS')):
                print(line, flush=True)
        if 'NATIVE_VISITED_DOORS_PASS' not in guest_log:
            raise RuntimeError('visited-map control did not run')
        print('NATIVE_VISITED_MAP_DOORS_PASS clean_exits=0/0', flush=True)
    finally:
        stop_processes(processes)


def retain_failure_logs(root):
    logs = [path for path in root.glob('*/game.log') if path.is_file()]
    if not logs:
        return
    destination = pathlib.Path(tempfile.mkdtemp(prefix='fallout-visited-door-logs-', dir='/var/tmp'))
    for path in logs:
        (destination / (path.parent.name + '.log')).write_text(
            path.read_text(errors='replace')[-200000:]
        )
    print(f'NATIVE_VISITED_DOORS_FAILURE_LOGS {destination}', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build_directory', type=pathlib.Path)
    parser.add_argument('data_root', type=pathlib.Path)
    arguments = parser.parse_args()
    source = pathlib.Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory(prefix='fallout-visited-doors-', dir='/var/tmp') as temporary:
        root = pathlib.Path(temporary)
        print(f'NATIVE_VISITED_DOORS_TEMPORARY {root}', flush=True)
        try:
            binary = compile_fixture(arguments.build_directory.resolve(), source, root)
            run_fixture(root, binary, arguments.data_root.resolve())
        except Exception:
            retain_failure_logs(root)
            raise


if __name__ == '__main__':
    main()

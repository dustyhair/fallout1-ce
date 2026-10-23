#!/usr/bin/env python3
"""Run three local native players and remote player 4 through a private SSH tunnel.

The remote binary and clean data root must already exist in isolated scratch.
This wrapper reuses the native roster driver's state and authority assertions.
"""

import argparse
import json
import os
import pathlib
import re
import shlex
import shutil
import signal
import subprocess
import sys
import tempfile
import time

import test_native_multiplayer_roster as roster
from native_tcp_relay import OpaqueTcpRelay


PREPARE = r'''
import pathlib, re, shutil, sys
profile, binary, data = map(pathlib.Path, sys.argv[1:])
profile.parent.mkdir(parents=True, exist_ok=True)
profile.mkdir()
shutil.copy2(binary, profile / 'fallout-ce')
shutil.copytree(data / 'data', profile / 'DATA')
for archive in ('master.dat', 'critter.dat'):
    (profile / archive).symlink_to(data / archive)
config = (data / 'fallout.cfg').read_text()
for key, value in [('master_dat', 'master.dat'), ('critter_dat', 'critter.dat'),
                   ('master_patches', 'DATA'), ('critter_patches', 'DATA'),
                   ('width', '640'), ('height', '480')]:
    config = re.sub(r'(?m)^' + key + r'\s*=.*$', key + '=' + value, config)
(profile / 'fallout.cfg').write_text(config.replace('enabled=1', 'enabled=0'))
'''

LAUNCH = r'''
import os, pathlib, signal, subprocess, sys
profile = pathlib.Path(sys.argv[1])
env = dict(os.environ, TMPDIR=str(profile.parent), SDL_AUDIODRIVER='dummy', SDL_RENDER_DRIVER='software')
process = subprocess.Popen(sys.argv[2:], cwd=profile, env=env, start_new_session=True)
(profile / 'run.pid').write_text(str(process.pid))
try:
    result = process.wait()
finally:
    if process.poll() is None:
        os.killpg(process.pid, signal.SIGTERM)
        process.wait(timeout=8)
raise SystemExit(result)
'''

CLEAN_PROCESS = r'''
import os, pathlib, signal, sys, time
profile = pathlib.Path(sys.argv[1]).resolve()
pidfile = profile / 'run.pid'
if pidfile.exists():
    pid = int(pidfile.read_text())
    try:
        # Never signal an unrelated process if the recorded PID was reused.
        if pathlib.Path('/proc/' + str(pid) + '/cwd').resolve() == profile:
            os.killpg(pid, signal.SIGTERM)
            time.sleep(0.2)
            if pathlib.Path('/proc/' + str(pid) + '/cwd').resolve() == profile:
                os.killpg(pid, signal.SIGKILL)
    except (ProcessLookupError, FileNotFoundError):
        pass
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=pathlib.Path)
    parser.add_argument('data_root', type=pathlib.Path)
    parser.add_argument('--remote', required=True, help='SSH destination, including non-root user')
    parser.add_argument('--remote-root', required=True, type=pathlib.PurePosixPath)
    parser.add_argument('--remote-binary', required=True, type=pathlib.PurePosixPath)
    parser.add_argument('--remote-data-root', required=True, type=pathlib.PurePosixPath)
    parser.add_argument('--port', type=int, default=26980)
    parser.add_argument('--remote-port', type=int, default=27780)
    parser.add_argument('--relay', action='store_true', help='Add a loopback opaque TCP relay on the remote-player path: 50 ms each direction, writes at most 4096 bytes, 1 ms write gaps.')
    parser.add_argument('--travel', action='store_true')
    parser.add_argument('--reconnect', action='store_true')
    for feature in ('combat', 'rest', 'trade', 'rewards', 'encounter', 'companions', 'loot'):
        parser.add_argument('--' + feature, action='store_true')
    parser.add_argument('--dialogue', type=int, choices=(3, 4), default=0)
    parser.add_argument('--keep-profiles', action='store_true')
    args = parser.parse_args()
    if not args.remote.startswith('jwagner@'):
        parser.error('--remote must explicitly use jwagner')
    if not str(args.remote_root).startswith('/var/tmp/') or '..' in args.remote_root.parts:
        parser.error('--remote-root must be isolated /var/tmp scratch')
    if not all(1024 <= port <= 65535 for port in (args.port, args.remote_port)):
        parser.error('ports must be between 1024 and 65535')
    for name in ('master.dat', 'critter.dat', 'fallout.cfg', 'data'):
        if not roster.data_path(args.data_root, name).exists():
            parser.error(f'missing clean game data: {name}')
    ssh = ['ssh', '-o', 'BatchMode=yes', '-o', 'ConnectTimeout=5']
    real_popen = subprocess.Popen
    root = pathlib.Path(tempfile.mkdtemp(prefix='fallout-crosshost-roster-', dir='/var/tmp'))
    remote_profile = args.remote_root / 'runs' / root.name / 'player-4'
    pinned = root / 'fallout-ce-fixture'
    shutil.copy2(args.binary.resolve(), pinned)
    success = False
    remote_started = False
    tunnel = None
    relay = None
    local_processes = {}

    def remote_python(code, *arguments, timeout=30):
        return subprocess.run(ssh + [args.remote, shlex.join(['python3', '-c', code, *map(str, arguments)])],
                              check=True, timeout=timeout)

    def launch(command, *positional, **kwargs):
        nonlocal remote_started
        cwd = pathlib.Path(kwargs.get('cwd', '.'))
        if cwd != root / 'player-4':
            process = real_popen(command, *positional, **kwargs)
            local_processes[cwd] = process
            return process
        # Authentication assigns the next free slot. Reserve the first two
        # guest slots locally before the second host can authenticate as 4.
        for local_guest in (2, 3):
            directory = root / f'player-{local_guest}'
            deadline = time.monotonic() + 25
            while 'CHARACTERS READY' not in (directory / 'game.log').read_text(errors='replace'):
                if local_processes[directory].poll() is not None:
                    raise RuntimeError(f'local guest {local_guest} exited before authenticated admission')
                if time.monotonic() >= deadline:
                    raise RuntimeError(f'local guest {local_guest} timed out before authenticated admission')
                time.sleep(0.1)
        remote_python(PREPARE, remote_profile, args.remote_binary, args.remote_data_root)
        remote_started = True
        command = [f'--agent-journal={remote_profile}/journal.jsonl'
                   if argument.startswith('--agent-journal=')
                   else argument.replace(f'--multiplayer-join=127.0.0.1:{args.port}',
                                         f'--multiplayer-join=127.0.0.1:{args.remote_port}')
                   for argument in command]
        remote_command = shlex.join(['python3', '-c', LAUNCH, str(remote_profile), *command])
        return real_popen(ssh + [args.remote, remote_command], *positional, **kwargs)

    print(f'NATIVE_CROSSHOST_START local_root={root} remote_root={remote_profile}', flush=True)
    try:
        tunnel_target = args.port
        if args.relay:
            relay = OpaqueTcpRelay(args.port).start()
            tunnel_target = relay.port
        tunnel = real_popen(ssh + ['-o', 'ExitOnForwardFailure=yes', '-N',
                                  '-R', f'127.0.0.1:{args.remote_port}:127.0.0.1:{tunnel_target}', args.remote],
                            start_new_session=True)
        time.sleep(0.5)
        if tunnel.poll() is not None:
            raise RuntimeError('private reverse tunnel failed to start')
        roster.subprocess.Popen = launch
        roster.run_fixture(pinned, args.data_root.resolve(), 4, args.port,
                           args.travel, root, reconnect=args.reconnect,
                           combat=args.combat, rest=args.rest, trade=args.trade,
                           rewards=args.rewards, encounter=args.encounter,
                           companions=args.companions, dialogue=args.dialogue, loot=args.loot)
        if 'MULTIPLAYER: ALL PLAYERS READY' not in (root / 'player-1/game.log').read_text(errors='replace'):
            raise RuntimeError('cross-host authority did not release the initial native world readiness barrier')
        remote_log = (root / 'player-4/game.log').read_text(errors='replace')
        proofs = re.findall(r'MULTIPLAYER_ROSTER_SMOKE_PASS[^\n]*', remote_log)
        proof = dict(re.findall(r'(\w+)=(\d+)', proofs[-1]))
        if proof.get('player') != '4':
            raise RuntimeError('the remote process did not authenticate as player 4')
        print('NATIVE_MULTIPLAYER_CROSSHOST_PASS ' + json.dumps({
            'players': 4, 'local_processes': 3, 'remote_processes': 1,
            'remote_player': 4, 'travel': args.travel, 'reconnect': args.reconnect,
            'initial_world_ready': True,
            'combat': args.combat, 'rest': args.rest, 'trade': args.trade,
            'rewards': args.rewards, 'encounter': args.encounter,
            'companions': args.companions, 'dialogue': args.dialogue, 'loot': args.loot,
            'relay': args.relay,
            'digest': proof['digest'], 'guest_rules': 0, 'transport': 'native TLS over private SSH reverse tunnel',
        }, sort_keys=True), flush=True)
        success = True
    finally:
        original_exception = sys.exc_info()[0] is not None
        cleanup_failures = []
        roster.subprocess.Popen = real_popen
        try:
            if remote_started:
                remote_python(CLEAN_PROCESS, remote_profile)
        except Exception as error:
            cleanup_failures.append(('remote process', error))
        try:
            if tunnel is not None and tunnel.poll() is None:
                os.killpg(tunnel.pid, signal.SIGTERM)
                tunnel.wait(timeout=8)
        except Exception as error:
            cleanup_failures.append(('private tunnel', error))
        try:
            if relay is not None:
                relay.stop()
                print('NATIVE_CROSSHOST_RELAY_METRICS ' + json.dumps(relay.metrics(), sort_keys=True), flush=True)
        except Exception as error:
            cleanup_failures.append(('opaque loopback relay', error))
        if success and not cleanup_failures and not args.keep_profiles:
            remote_python('import pathlib,shutil,sys; shutil.rmtree(pathlib.Path(sys.argv[1]).parent)', remote_profile)
            shutil.rmtree(root)
            print('NATIVE_CROSSHOST_PROFILES_REMOVED local=1 remote=1', flush=True)
        if cleanup_failures:
            resources = ', '.join(name for name, _ in cleanup_failures)
            if not original_exception:
                raise RuntimeError(f'cross-host cleanup failed for {resources}') from cleanup_failures[0][1]
            print(f'NATIVE_CROSSHOST_CLEANUP_FAILED resources={resources} profiles_retained=1', file=sys.stderr)


if __name__ == '__main__':
    main()

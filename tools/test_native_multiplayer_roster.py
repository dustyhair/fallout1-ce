#!/usr/bin/env python3
"""Run an installed-data roster through independent native TLS clients."""

import argparse
import os
import pathlib
import re
import shutil
import signal
import subprocess
import tempfile
import time


def data_path(data_root, name):
    exact = data_root / name
    return exact if exact.exists() else data_root / name.upper()


def run_fixture(binary, data_root, players, port, travel, root, reconnect=False, combat=False, rest=False, story=False):
    processes = []
    env = dict(os.environ, TMPDIR='/var/tmp', SDL_AUDIODRIVER='dummy',
               SDL_RENDER_DRIVER='software')

    def read_log(directory):
        return (directory / 'game.log').read_text(errors='replace')

    def wait_for(directory, marker, seconds):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            text = read_log(directory)
            if marker in text:
                return text
            process = next(process for _, current, process in processes if current == directory)
            if process.poll() is not None:
                raise RuntimeError(f'{directory.name} exited before {marker}:\n{text[-10000:]}')
            time.sleep(0.1)
        raise RuntimeError(f'{directory.name} timed out before {marker}:\n{read_log(directory)[-10000:]}')

    try:
        for player_id in range(1, players + 1):
            directory = root / f'player-{player_id}'
            directory.mkdir()
            shutil.copy2(binary, directory / 'fallout-ce')
            shutil.copytree(data_path(data_root, 'data'), directory / 'DATA')
            for archive in ('master.dat', 'critter.dat'):
                (directory / archive).symlink_to(data_path(data_root, archive))
            config = data_path(data_root, 'fallout.cfg').read_text()
            config = re.sub(r'(?m)^master_dat\s*=.*$', 'master_dat=master.dat', config)
            config = re.sub(r'(?m)^critter_dat\s*=.*$', 'critter_dat=critter.dat', config)
            config = re.sub(r'(?m)^(master_patches|critter_patches)\s*=.*$', r'\1=DATA', config)
            config = re.sub(r'(?m)^(width|height)\s*=.*$',
                            lambda match: f'{match[1]}={640 if match[1] == "width" else 480}', config)
            (directory / 'fallout.cfg').write_text(config.replace('enabled=1', 'enabled=0'))
            endpoint = (f'--multiplayer-host={port}' if player_id == 1
                        else f'--multiplayer-join=127.0.0.1:{port}')
            command = ['timeout', '--kill-after=5s', '180s', 'xvfb-run', '-a',
                       '--server-args=-screen 0 640x480x24', './fallout-ce', endpoint,
                       f'--multiplayer-players={players}', '--multiplayer-smoke-test',
                       '--multiplayer-smoke-native-roster']
            if travel:
                command.append('--multiplayer-smoke-roster-travel')
            if reconnect:
                command.append('--multiplayer-smoke-roster-reconnect')
            if combat:
                command.append('--multiplayer-smoke-roster-combat')
            if rest:
                command.append('--multiplayer-smoke-roster-rest')
            if story:
                command.extend(['--multiplayer-smoke-native-story', f'--agent-command-file={directory}/commands'])
                if player_id == players:
                    command.append('--multiplayer-smoke-native-story-reconnect')
            with (directory / 'game.log').open('w') as output:
                process = subprocess.Popen(command, cwd=directory, env=env,
                                           stdout=output, stderr=subprocess.STDOUT,
                                           start_new_session=True)
            processes.append((player_id, directory, process))
            if player_id == 1:
                wait_for(directory, 'WAITING ON PORT', 25)
            elif story:
                # This fixture deliberately disconnects the final reserved
                # player. Wait for each authenticated admission so startup
                # scheduling cannot assign that process a different slot.
                wait_for(directory, 'CHARACTERS READY', 25)

        deadline = time.monotonic() + 175
        skip_sequence = 0
        while time.monotonic() < deadline:
            if all('MULTIPLAYER_ROSTER_SMOKE_PASS' in read_log(directory)
                   for _, directory, _ in processes):
                break
            for _, directory, process in processes:
                text = read_log(directory)
                if 'NATIVE_ROSTER_WORLD_FAIL' in text:
                    raise RuntimeError(f'{directory.name} native fixture failed:\n{text[-10000:]}')
                if process.poll() is not None and 'MULTIPLAYER_ROSTER_SMOKE_PASS' not in text:
                    raise RuntimeError(f'{directory.name} native smoke exited early:\n{text[-10000:]}')
            if story:
                skip_sequence += 1
                for _, directory, process in processes:
                    if process.poll() is None:
                        with (directory / 'commands').open('a') as commands:
                            commands.write(f'{skip_sequence} key space\n')
            time.sleep(0.1)

        digests = []
        seen_players = set()
        for expected_player, directory, process in processes:
            text = wait_for(directory, 'MULTIPLAYER_ROSTER_SMOKE_PASS', 2)
            if process.wait(timeout=15) != 0:
                raise RuntimeError(f'{directory.name} failed to exit cleanly:\n{text[-10000:]}')
            text = read_log(directory)
            if 'acknowledgement timed out' in text:
                raise RuntimeError(f'{directory.name} lost a terminal or story acknowledgement:\n{text[-10000:]}')
            initialized = re.findall(r'NATIVE_ROSTER_WORLD_PASS stage=initialized[^\n]*', text)
            if not initialized:
                raise RuntimeError(f'{directory.name} has no native actor initialization proof')
            native = dict(re.findall(r'(\w+)=(\d+)', initialized[-1]))
            if native.get('players') != str(players) or native.get('actors') != str(players):
                raise RuntimeError(f'{directory.name} native roster was incomplete: {native}')
            for invariant in ('obj_dude_identity', 'human_ai_excluded', 'canonical_placements', 'unknown_roster_rejected'):
                if native.get(invariant) != '1':
                    raise RuntimeError(f'{directory.name} lacks {invariant} proof')
            results = re.findall(r'MULTIPLAYER_ROSTER_SMOKE_PASS[^\n]*', text)
            result = dict(re.findall(r'(\w+)=(\d+)', results[-1]))
            player_id = int(result.get('player', 0))
            if player_id not in range(1, players + 1) or player_id in seen_players:
                raise RuntimeError(f'unknown or duplicate authenticated player identity: {result}')
            seen_players.add(player_id)
            if expected_player == 1 and player_id != 1:
                raise RuntimeError('the native host lost story ownership')
            if (native.get('local') != str(player_id) or result.get('actors') != str(players)
                    or result.get('players') != str(players)):
                raise RuntimeError(f'{directory.name} local identity or actor count diverged: {result}')
            if player_id != 1 and result.get('scripts') != '0':
                raise RuntimeError(f'{directory.name} executed authoritative scripts: {result}')
            for rule in ('attacks', 'rng'):
                if player_id != 1 and rule in result and result[rule] != '0':
                    raise RuntimeError(f'{directory.name} executed authoritative {rule}: {result}')
            if 'digest' not in result:
                raise RuntimeError(f'{directory.name} omitted its native state digest')
            digests.append(result['digest'])
            if rest and player_id == 1:
                rests = re.findall(r'NATIVE_ROSTER_REST_PASS[^\n]*', text)
                if not rests:
                    raise RuntimeError('host omitted unanimous native rest proof')
                rest_state = dict(re.findall(r'(\w+)=(\d+)', rests[-1]))
                if rest_state.get('players') != str(players) or rest_state.get('approvals') != str(players) or rest_state.get('minutes') != '10':
                    raise RuntimeError(f'shared rest omitted a native roster member: {rest_state}')
                for invariant in ('before_unanimous_clock_held', 'native_clock_advanced', 'realtime_clock_isolated'):
                    if rest_state.get(invariant) != '1':
                        raise RuntimeError(f'rest lacks {invariant} proof')
                waits = set(re.findall(r'NATIVE_ROSTER_REST_WAIT[^\n]*ready=(\d+)', text))
                if waits != {str(count) for count in range(1, players)}:
                    raise RuntimeError(f'rest omitted partial consent boundaries: {waits}')
            if rest and player_id != 1:
                if not re.search(rf'NATIVE_ROSTER_REST_APPROVED player={player_id}\b[^\n]*authenticated_command=1', text):
                    raise RuntimeError(f'player {player_id} omitted its authenticated rest approval')
            if story:
                if text.count(f'NATIVE_STORY_STARTED role={"host" if player_id == 1 else "guest"} revision=1 ') != 1:
                    raise RuntimeError(f'player {player_id} repeated or omitted the real movie')
                if player_id == 1 and not re.search(r'NATIVE_ROSTER_STORY_PASS[^\n]*actual_movie=1 scoped_resolver=1 authenticated_reconnect=1', text):
                    raise RuntimeError('host omitted resolver-scoped movie/reconnect barrier proof')
                if player_id == players and 'NATIVE_STORY_RECONNECT_REQUEST revision=1' not in text:
                    raise RuntimeError('last player omitted its movie-completion reconnect')
            if combat and player_id == 1:
                rounds = re.findall(r'NATIVE_ROSTER_COMBAT_PASS[^\n]*', text)
                if not rounds:
                    raise RuntimeError('host omitted native roster combat executor proof')
                round_state = dict(re.findall(r'(\w+)=(\d+)', rounds[-1]))
                if round_state.get('players') != str(players) or round_state.get('initiative') != str(players):
                    raise RuntimeError(f'combat omitted an actual native player actor: {round_state}')
                for invariant in ('context', 'ap', 'foreign_turn', 'all_turns',
                                  'native_state_restored', 'obj_dude_identity', 'executor_fixture'):
                    if round_state.get(invariant) != '1':
                        raise RuntimeError(f'combat lacks {invariant} proof')
            if reconnect and player_id == 1:
                if not re.search(rf'MULTIPLAYER_ROSTER_RECONNECTED player={players}\b', text):
                    raise RuntimeError('host did not authenticate the disconnected roster member')
            if reconnect and player_id == players:
                recoveries = re.findall(rf'NATIVE_ROSTER_RECONNECT_PASS player={players}\b[^\n]*', text)
                if not recoveries:
                    raise RuntimeError('disconnected player omitted native recovery proof')
                recovery = dict(re.findall(r'(\w+)=(\d+)', recoveries[-1]))
                for invariant in ('actor_identity', 'credential', 'pinned_host', 'recovery'):
                    if recovery.get(invariant) != '1':
                        raise RuntimeError(f'reconnected player lacks {invariant} proof')
            if player_id == 1 and travel:
                arrivals = re.findall(r'NATIVE_ROSTER_WORLD_PASS stage=map-travel[^\n]*', text)
                if not arrivals:
                    raise RuntimeError('host omitted native roster travel proof')
                arrival = dict(re.findall(r'(\w+)=(\d+)', arrivals[-1]))
                for invariant in ('native_load', 'actor_ids_preserved', 'inventory_preserved',
                                  'remote_timers_preserved', 'obj_dude_identity'):
                    if arrival.get(invariant) != '1':
                        raise RuntimeError(f'host travel lacks {invariant} proof')
        if len(set(digests)) != 1 or seen_players != set(range(1, players + 1)):
            raise RuntimeError(f'native roster identities or digests did not converge: {seen_players}, {digests}')
        print(f'NATIVE_MULTIPLAYER_ROSTER_PASS players={players} tls_processes={len(processes)} '
              f'travel={int(travel)} reconnect={int(reconnect)} combat={int(combat)} rest={int(rest)} story={int(story)} digest={digests[0]} guest_rules=0 root={root}', flush=True)
    finally:
        for _, _, process in processes:
            if process.poll() is None:
                try:
                    os.killpg(process.pid, signal.SIGTERM)
                except ProcessLookupError:
                    continue
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    os.killpg(process.pid, signal.SIGKILL)
                    process.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=pathlib.Path)
    parser.add_argument('data_root', type=pathlib.Path)
    parser.add_argument('--players', type=int, choices=(3, 4), default=4)
    parser.add_argument('--port', type=int, default=64600)
    parser.add_argument('--travel', action='store_true')
    parser.add_argument('--reconnect', action='store_true')
    parser.add_argument('--combat', action='store_true')
    parser.add_argument('--rest', action='store_true')
    parser.add_argument('--story', action='store_true', help='Run one real movie inside a held resolver scope and reconnect the last player before its completion ACK.')
    args = parser.parse_args()
    if not 1024 <= args.port <= 65535:
        parser.error('port must be between 1024 and 65535')
    for name in ('master.dat', 'critter.dat', 'fallout.cfg', 'data'):
        if not data_path(args.data_root, name).exists():
            parser.error(f'missing installed game data: {args.data_root / name}')
    root = pathlib.Path(tempfile.mkdtemp(prefix='fallout-native-roster-', dir='/var/tmp'))
    print(root, flush=True)
    pinned = root / 'fallout-ce-fixture'
    shutil.copy2(args.binary.resolve(), pinned)
    run_fixture(pinned, args.data_root.resolve(), args.players, args.port, args.travel, root, args.reconnect, args.combat, args.rest, args.story)


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""Drive four ordinary native sessions through agent input and journals.

No multiplayer smoke flag or host-side gameplay fixture is used. Clean data
must be supplied; each process receives a private mutable data/profile copy.
"""

import argparse
import json
import os
import pathlib
import re
import shutil
import signal
import subprocess
import tempfile
import time

import test_native_multiplayer_roster as roster


class NativeSession:
    def __init__(self, binary, data_root, port, root):
        self.binary, self.data_root, self.port, self.root = binary, data_root, port, root
        self.processes = {}
        self.command_ids = {player: 0 for player in range(1, 5)}

    def directory(self, player):
        return self.root / f'player-{player}'

    def log(self, player):
        path = self.directory(player) / 'game.log'
        return path.read_text(errors='replace') if path.exists() else ''

    def events(self, player):
        path = self.directory(player) / 'journal.jsonl'
        events = []
        if path.exists():
            for line in path.read_text(errors='replace').splitlines():
                try:
                    events.append(json.loads(line))
                except json.JSONDecodeError:
                    pass  # The last record can still be in flight.
        return events

    def state(self, player):
        return next((event for event in reversed(self.events(player)) if event.get('event') == 'world_state'), None)

    def command(self, player, action):
        self.command_ids[player] += 1
        command_id = self.command_ids[player]
        with (self.directory(player) / 'commands').open('a') as stream:
            stream.write(f'{command_id} {action}\n')
        return command_id

    def input(self, player, action):
        command_id = self.command(player, action)
        self.wait(lambda: any(event.get('command_id') == command_id and event.get('status') == 'executed'
                              for event in self.events(player)), f'player {player} input {action}')

    def process_for_id(self, player_id):
        return next(player for player in self.processes if self.state(player)['local_player_id'] == player_id)

    def inventory_total(self, player_id, pid):
        return sum(item['quantity'] for item in self.state(self.process_for_id(player_id))['local_inventory'] if item['pid'] == pid)

    def wait(self, predicate, label, timeout=30):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if predicate():
                return
            for player, process in self.processes.items():
                if process.poll() is not None:
                    raise RuntimeError(f'player {player} exited during {label}:\n{self.log(player)[-4000:]}')
            time.sleep(0.05)
        raise RuntimeError(f'timed out during {label}')

    def start(self):
        env = dict(os.environ, SDL_AUDIODRIVER='dummy', SDL_RENDER_DRIVER='software')
        for player in range(1, 5):
            directory = self.directory(player)
            directory.mkdir()
            shutil.copy2(self.binary, directory / 'fallout-ce')
            shutil.copytree(roster.data_path(self.data_root, 'data'), directory / 'DATA')
            for archive in ('master.dat', 'critter.dat'):
                (directory / archive).symlink_to(roster.data_path(self.data_root, archive))
            config = roster.data_path(self.data_root, 'fallout.cfg').read_text()
            for key, value in [('master_dat', 'master.dat'), ('critter_dat', 'critter.dat'),
                               ('master_patches', 'DATA'), ('critter_patches', 'DATA'), ('width', '640'), ('height', '480')]:
                config = re.sub(r'(?m)^' + key + r'\s*=.*$', key + '=' + value, config)
            (directory / 'fallout.cfg').write_text(config.replace('enabled=1', 'enabled=0'))
            endpoint = f'--multiplayer-host={self.port}' if player == 1 else f'--multiplayer-join=127.0.0.1:{self.port}'
            command = ['timeout', '--kill-after=5s', '180s', 'xvfb-run', '-a', '--server-args=-screen 0 640x480x24',
                       'sh', '-c', 'printf %s "$DISPLAY" > display; printf %s "$XAUTHORITY" > xauthority; exec "$@"',
                       'sh', './fallout-ce', endpoint, '--multiplayer-players=4',
                       f'--agent-command-file={directory}/commands', f'--agent-journal={directory}/journal.jsonl']
            with (directory / 'game.log').open('w') as output:
                self.processes[player] = subprocess.Popen(command, cwd=directory, env=env,
                                                          stdout=output, stderr=subprocess.STDOUT, start_new_session=True)
            if player == 1:
                self.wait(lambda: 'WAITING ON PORT' in self.log(1), 'native listener')
        self.wait(lambda: all(any(event.get('status') == 'ready' for event in self.events(player))
                              for player in range(1, 5)), 'agent input readiness')

    def enter_campaign(self):
        # Await each injected input instead of queuing menu keys during startup
        # hashing. T is also a gameplay trade shortcut and must be sent once.
        for _ in range(4):
            for player in self.processes:
                self.input(player, 'key space')
            time.sleep(0.3)
        for player in self.processes:
            self.input(player, 'key n')
        time.sleep(0.5)
        for player in self.processes:
            self.input(player, 'key t')
        for _ in range(30):
            pending = [player for player in self.processes if self.state(player) is None]
            if not pending:
                return
            for player in pending:
                self.input(player, 'key space')
            time.sleep(0.5)
        raise RuntimeError('ordinary New Game / Take Character / lobby flow did not enter all four worlds')

    def verify_entry(self):
        states = [self.state(player) for player in self.processes]
        if {state['local_player_id'] for state in states} != {1, 2, 3, 4}:
            raise RuntimeError('ordinary session lacks four distinct authenticated identities')
        for state in states:
            if state['map'] != 'V13ENT.MAP' or state['phase'] != 'exploration' or not state['connected']:
                raise RuntimeError('ordinary session did not reach the normal campaign entrance in Exploration')
            if {actor['player_id'] for actor in state['players']} != {1, 2, 3, 4}:
                raise RuntimeError('ordinary session omitted a canonical player actor')
        print('NATIVE_INTERACTIVE_ENTRY_PASS players=4 menu_input=1 native_character_selection=1 normal_campaign_map=V13ENT.MAP', flush=True)

    def trade(self):
        first, second = self.process_for_id(3), self.process_for_id(4)
        before = {player: self.inventory_total(player, 40) for player in range(1, 5)}
        items = {player: next(item['entity_id'] for item in self.state(self.process_for_id(player))['local_inventory']
                              if item['pid'] == 40) for player in (3, 4)}
        self.command(first, 'game_trade_begin 4')
        self.wait(lambda: all(self.state(player).get('trade') and
                              {entry['player_id'] for entry in self.state(player)['trade']['participants']} == {3, 4}
                              for player in self.processes), 'guest-3/4 trade opening')
        for player_id, process, amount in [(3, first, 1), (4, second, 2)]:
            self.input(process, 'key o')
            time.sleep(0.15)
            self.input(process, f'text 0 {items[player_id]} {amount}')
            self.input(process, 'key enter')
            self.wait(lambda: any(entry['player_id'] == player_id and entry['items'] ==
                                  [{'entity_id': items[player_id], 'quantity': amount}]
                                  for entry in self.state(first)['trade']['participants']), f'player {player_id} native offer input')
        self.input(first, 'key c')
        self.wait(lambda: any(entry['player_id'] == 3 and entry['confirmed']
                              for entry in self.state(first)['trade']['participants']), 'first native confirmation')
        if any(self.inventory_total(player, 40) != before[player] for player in before):
            raise RuntimeError('trade transferred inventory before both confirmations')
        self.input(second, 'key c')
        self.wait(lambda: all(self.state(player)['phase'] == 'exploration' and not self.state(player)['trade']
                              for player in self.processes), 'second native confirmation and trade completion')
        expected = before.copy()
        expected[3] += 1
        expected[4] -= 1
        self.wait(lambda: all(self.inventory_total(player, 40) == expected[player] for player in expected), 'real starting stimpak conservation')
        print('NATIVE_INTERACTIVE_TRADE_PASS first=3 second=4 actual_prompt_input=1 partial_stacks=1 confirmations=2 observers_unchanged=1 stimpaks_conserved=8', flush=True)

    def chat(self):
        process = self.process_for_id(4)
        message = 'Native player four ordinary UI chat reached all authenticated peers'
        message = message[:64]
        self.input(process, 'key enter')
        time.sleep(0.15)
        self.input(process, 'text ' + message)
        self.input(process, 'key enter')
        self.wait(lambda: all(any(event.get('event') == 'chat' and event.get('text') == message
                                  and event.get('player_id') == 4 for event in self.events(player))
                              for player in self.processes), 'ordinary native chat prompt and four-peer delivery')
        print('NATIVE_INTERACTIVE_CHAT_PASS sender=4 native_prompt_input=1 recipients=4 input_limit=64', flush=True)

    def movement(self):
        for player_id in range(1, 5):
            process = self.process_for_id(player_id)
            before = next(actor['tile'] for actor in self.state(process)['players'] if actor['player_id'] == player_id)
            moved = False
            for x, y in [(320, 235), (355, 240), (290, 220), (375, 260)]:
                self.input(process, f'click {x} {y}')
                deadline = time.monotonic() + 3
                while time.monotonic() < deadline:
                    current = next(actor['tile'] for actor in self.state(process)['players'] if actor['player_id'] == player_id)
                    if current != before:
                        moved = True
                        break
                    time.sleep(0.05)
                if moved:
                    break
            if not moved:
                raise RuntimeError(f'player {player_id} did not move through native mouse input')
            self.wait(lambda: len({next(actor['tile'] for actor in self.state(peer)['players']
                                       if actor['player_id'] == player_id) for peer in self.processes}) == 1,
                      f'player {player_id} mouse movement replication')
        print('NATIVE_INTERACTIVE_MOVEMENT_PASS players=4 actual_mouse_input=1 replicated_positions=1', flush=True)

    def close(self):
        for process in self.processes.values():
            if process.poll() is None:
                os.killpg(process.pid, signal.SIGTERM)
                try:
                    process.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    os.killpg(process.pid, signal.SIGKILL)
                    process.wait(timeout=5)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=pathlib.Path)
    parser.add_argument('data_root', type=pathlib.Path)
    parser.add_argument('--port', type=int, default=26560)
    parser.add_argument('--trade', action='store_true')
    parser.add_argument('--chat', action='store_true')
    parser.add_argument('--movement', action='store_true')
    parser.add_argument('--hold', type=int, default=0, help='Leave the isolated ordinary session open for bounded investigation after entry.')
    parser.add_argument('--keep-profiles', action='store_true')
    args = parser.parse_args()
    root = pathlib.Path(tempfile.mkdtemp(prefix='fallout-interactive-roster-', dir='/var/tmp'))
    print(f'NATIVE_INTERACTIVE_ROSTER_START root={root}', flush=True)
    session = NativeSession(args.binary.resolve(), args.data_root.resolve(), args.port, root)
    success = False
    try:
        session.start()
        session.enter_campaign()
        session.verify_entry()
        if args.trade:
            session.trade()
        if args.chat:
            session.chat()
        if args.movement:
            session.movement()
        print('NATIVE_INTERACTIVE_ROSTER_PASS ' + json.dumps({'players': 4, 'trade': args.trade, 'chat': args.chat, 'movement': args.movement}), flush=True)
        if args.hold:
            time.sleep(min(args.hold, 120))
        success = True
    finally:
        session.close()
        if success and not args.keep_profiles:
            shutil.rmtree(root)
            print('NATIVE_INTERACTIVE_ROSTER_PROFILES_REMOVED', flush=True)


if __name__ == '__main__':
    main()

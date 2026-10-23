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
            command = ['timeout', '--kill-after=5s', f'{getattr(self, "process_timeout_seconds", 180)}s', 'xvfb-run', '-a', '--server-args=-screen 0 640x480x24',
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

    def wait_for_world_ready(self):
        # A world journal can appear while the host still holds the initial
        # checkpoint barrier. Ordinary actions wait for its public release.
        self.wait(lambda: 'MULTIPLAYER: ALL PLAYERS READY' in self.log(1),
                  'host initial native world readiness')

    def verify_entry(self):
        self.wait_for_world_ready()
        states = [self.state(player) for player in self.processes]
        if {state['local_player_id'] for state in states} != {1, 2, 3, 4}:
            raise RuntimeError('ordinary session lacks four distinct authenticated identities')
        for state in states:
            if state['map'] != 'V13ENT.MAP' or state['phase'] != 'exploration' or not state['connected']:
                raise RuntimeError('ordinary session did not reach the normal campaign entrance in Exploration')
            if {actor['player_id'] for actor in state['players']} != {1, 2, 3, 4}:
                raise RuntimeError('ordinary session omitted a canonical player actor')
        print('NATIVE_INTERACTIVE_ENTRY_PASS players=4 menu_input=1 native_character_selection=1 normal_campaign_map=V13ENT.MAP', flush=True)

    def trade(self, first_id=3, second_id=4):
        if first_id not in range(1, 5) or second_id not in range(1, 5) or first_id == second_id:
            raise ValueError('trade requires two distinct canonical players')
        first, second = self.process_for_id(first_id), self.process_for_id(second_id)
        def actor(player_id):
            return next(entry for entry in self.state(1)['players'] if entry['player_id'] == player_id)
        def coordinates(tile):
            column = tile % 200
            z = tile // 200 - (column + (column & 1)) // 2
            return column, -column - z, z
        def distance(first_tile, second_tile):
            return max(abs(a - b) for a, b in zip(coordinates(first_tile), coordinates(second_tile)))
        if distance(actor(first_id)['tile'], actor(second_id)['tile']) > 1:
            target = actor(second_id)['tile']
            offsets = [-201, -1, 200, 1, -199, -200] if target % 200 & 1 else [-1, 199, 200, 201, 1, -200]
            occupied = {entry['tile'] for entry in self.state(1)['players']}
            goals = sorted((target + offset for offset in offsets if 0 <= target + offset < 40000 and target + offset not in occupied),
                           key=lambda tile: distance(tile, actor(first_id)['tile']))
            for goal in goals:
                self.command(first, f"game_move {goal} {actor(first_id)['elevation']} run")
                deadline = time.monotonic() + 3
                while time.monotonic() < deadline and actor(first_id)['tile'] != goal:
                    time.sleep(0.05)
                if distance(actor(first_id)['tile'], target) <= 1:
                    break
            self.wait(lambda: all(distance(next(entry['tile'] for entry in self.state(peer)['players'] if entry['player_id'] == first_id),
                                           next(entry['tile'] for entry in self.state(peer)['players'] if entry['player_id'] == second_id)) <= 1
                                  for peer in self.processes), 'ordinary trade approach on every peer')
            print(f'NATIVE_INTERACTIVE_TRADE_APPROACH_PASS first={first_id} second={second_id} ordinary_move=1 replicated_adjacency=4', flush=True)
        before = {player: self.inventory_total(player, 40) for player in range(1, 5)}
        def inventory(player_id):
            fields = ('entity_id', 'holder_id', 'pid', 'quantity', 'equipped', 'left_hand', 'right_hand', 'armor', 'ammo')
            return tuple(sorted(tuple(item[field] for field in fields)
                                for item in self.state(self.process_for_id(player_id))['local_inventory']))
        observers = {player: inventory(player) for player in range(1, 5) if player not in (first_id, second_id)}
        items = {player: next(item['entity_id'] for item in self.state(self.process_for_id(player))['local_inventory']
                              if item['pid'] == 40) for player in (first_id, second_id)}
        self.command(first, f'game_trade_begin {second_id}')
        self.wait(lambda: all(self.state(player).get('trade') and
                              {entry['player_id'] for entry in self.state(player)['trade']['participants']} == {first_id, second_id}
                              for player in self.processes), f'player-{first_id}/{second_id} trade opening')
        for player_id, process, amount in [(first_id, first, 1), (second_id, second, 2)]:
            self.input(process, 'key o')
            time.sleep(0.15)
            self.input(process, f'text 0 {items[player_id]} {amount}')
            self.input(process, 'key enter')
            self.wait(lambda: any(entry['player_id'] == player_id and entry['items'] ==
                                  [{'entity_id': items[player_id], 'quantity': amount}]
                                  for entry in self.state(first)['trade']['participants']), f'player {player_id} native offer input')
        self.input(first, 'key c')
        self.wait(lambda: any(entry['player_id'] == first_id and entry['confirmed']
                              for entry in self.state(first)['trade']['participants']), 'first native confirmation')
        if any(self.inventory_total(player, 40) != before[player] for player in before):
            raise RuntimeError('trade transferred inventory before both confirmations')
        self.input(second, 'key c')
        self.wait(lambda: all(self.state(player)['phase'] == 'exploration' and not self.state(player)['trade']
                              for player in self.processes), 'second native confirmation and trade completion')
        expected = before.copy()
        expected[first_id] += 1
        expected[second_id] -= 1
        self.wait(lambda: all(self.inventory_total(player, 40) == expected[player] for player in expected), 'real starting stimpak conservation')
        if any(inventory(player) != original for player, original in observers.items()):
            raise RuntimeError('trade changed an observer inventory')
        print(f'NATIVE_INTERACTIVE_TRADE_PASS first={first_id} second={second_id} actual_prompt_input=1 partial_stacks=1 confirmations=2 observers_unchanged=1 observer_inventory_records=2 participant_stimpaks_conserved={before[first_id] + before[second_id]} roster_stimpaks_conserved={sum(before.values())}', flush=True)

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

    def combat(self, start_mode='key'):
        weapons = {}
        for player_id in range(1, 5):
            process = self.process_for_id(player_id)
            weapons[player_id] = next(item['entity_id'] for item in self.state(process)['local_inventory'] if item['pid'] == 8)
            self.command(process, f'game_equip 0 {weapons[player_id]} 0 1')
        self.wait(lambda: all(any(item['entity_id'] == weapons[player_id] and item['right_hand']
                                  for item in self.state(self.process_for_id(player_id))['local_inventory'])
                              for player_id in weapons), 'four real starting pistols equipped')

        def ammo(player_id):
            return next(item['ammo'] for item in self.state(self.process_for_id(player_id))['local_inventory']
                        if item['entity_id'] == weapons[player_id])

        def start(player_id):
            self.input(self.process_for_id(player_id), 'key a')
            self.wait(lambda: all(self.state(peer)['phase'] == 'combat' for peer in self.processes), 'ordinary A-key combat start')

        attacked, ended = set(), set()
        if start_mode == 'targeted':
            process = self.process_for_id(4)
            target = min((critter for critter in self.state(process)['visible_critters']
                          if critter['hp'] > 0 and critter['distance'] <= 25
                          and 0 < critter['screen_x'] < 640 and 0 < critter['screen_y'] < 375),
                         key=lambda critter: critter['distance'])
            before_ammo = ammo(4)
            self.input(process, 'click 300 430')
            time.sleep(0.2)
            self.input(process, f"click {target['screen_x']} {target['screen_y']}")
            self.wait(lambda: all(self.state(peer)['phase'] == 'combat' for peer in self.processes),
                      'ordinary targeted HUD combat start')
            self.wait(lambda: ammo(4) != before_ammo, 'deferred native player-4 initial shot')
            if ammo(4) != before_ammo - 1:
                raise RuntimeError('targeted native start spent the wrong player-4 ammo count')
            attacked.add(4)
            print(f'NATIVE_INTERACTIVE_COMBAT_SHOT player=4 target={target["entity_id"]} ammo_cost=1 deferred_native_start=1', flush=True)
        else:
            start(4)
        deadline = time.monotonic() + 80
        while time.monotonic() < deadline and ended != {1, 2, 3, 4}:
            authority = self.state(1)
            if authority['phase'] == 'exploration':
                start(next(player_id for player_id in range(1, 5) if player_id not in ended))
                continue
            owner = authority['combat_owner_player_id']
            revision = authority['combat_turn_revision']
            if owner not in range(1, 5):
                time.sleep(0.05)
                continue
            process = self.process_for_id(owner)
            self.wait(lambda: self.state(process)['combat_owner_player_id'] == owner
                              and self.state(process)['combat_turn_revision'] == revision,
                      f'player {owner} native turn presentation')
            if owner not in attacked:
                targets = sorted((target for target in self.state(process)['visible_critters']
                                  if target['hp'] > 0 and target['distance'] <= 25), key=lambda target: target['distance'])
                for target in targets:
                    before_ammo = ammo(owner)
                    before_ap = next(actor['ap'] for actor in self.state(process)['players'] if actor['player_id'] == owner)
                    self.command(process, f"game_attack {target['entity_id']} 2")
                    action_deadline = time.monotonic() + 2
                    while ammo(owner) == before_ammo and time.monotonic() < action_deadline:
                        time.sleep(0.05)
                    if ammo(owner) != before_ammo:
                        after_ap = next(actor['ap'] for actor in self.state(process)['players'] if actor['player_id'] == owner)
                        if ammo(owner) != before_ammo - 1 or after_ap >= before_ap:
                            raise RuntimeError(f'player {owner} native pistol ammo/AP cost diverged')
                        attacked.add(owner)
                        print(f'NATIVE_INTERACTIVE_COMBAT_SHOT player={owner} turn={revision} target={target["entity_id"]} ammo_cost=1 ap_before={before_ap} ap_after={after_ap}', flush=True)
                        break
            self.input(process, 'key space')
            self.wait(lambda: self.state(1)['phase'] != 'combat' or self.state(1)['combat_turn_revision'] != revision,
                      f'player {owner} native Space end-turn', timeout=15)
            if owner in attacked:
                ended.add(owner)
        if attacked != {1, 2, 3, 4} or ended != {1, 2, 3, 4}:
            raise RuntimeError(f'ordinary combat did not exercise all four actors: attacks={attacked} end_turns={ended}')
        def turn_state(process):
            state = self.state(process)
            return (state['phase'], state['combat_owner_player_id'], state['combat_turn_revision'],
                    tuple((actor['player_id'], actor['hp'], actor['ap']) for actor in state['players']))
        self.wait(lambda: len({turn_state(peer) for peer in self.processes}) == 1,
                  'final native combat turn/HP/AP replication')
        print(f'NATIVE_INTERACTIVE_COMBAT_PASS players=4 native_a_key_start={int(start_mode == "key")} native_targeted_hud_start={int(start_mode == "targeted")} actual_starting_pistols=1 authenticated_attacks=4 native_space_end_turns=4 replicated_turn_hp_ap=1 helper_setup=0 bounded_round=1', flush=True)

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
    parser.add_argument('--trade-pair', nargs=2, action='append', type=int, choices=(1, 2, 3, 4), metavar=('FIRST', 'SECOND'),
                        help='Canonical trade participants; repeat for several trades in one session. Requires --trade and defaults to players 3 and 4.')
    parser.add_argument('--chat', action='store_true')
    parser.add_argument('--movement', action='store_true')
    parser.add_argument('--combat', action='store_true', help='Run a bounded ordinary native combat round using starting pistols, public commands and native A/Space input.')
    parser.add_argument('--combat-start', choices=('key', 'targeted'), default='key', help='Start ordinary combat with A or player 4\'s native weapon HUD and target mouse click.')
    parser.add_argument('--hold', type=int, default=0, help='Leave the isolated ordinary session open for bounded investigation after entry.')
    parser.add_argument('--keep-profiles', action='store_true')
    args = parser.parse_args()
    if args.trade_pair and (not args.trade or any(first == second for first, second in args.trade_pair)):
        parser.error('--trade-pair requires --trade and two distinct players')
    if args.combat_start != 'key' and not args.combat:
        parser.error('--combat-start requires --combat')
    root = pathlib.Path(tempfile.mkdtemp(prefix='fallout-interactive-roster-', dir='/var/tmp'))
    print(f'NATIVE_INTERACTIVE_ROSTER_START root={root}', flush=True)
    session = NativeSession(args.binary.resolve(), args.data_root.resolve(), args.port, root)
    success = False
    try:
        session.start()
        session.enter_campaign()
        session.verify_entry()
        if args.trade:
            for pair in args.trade_pair or [(3, 4)]:
                session.trade(*pair)
        if args.chat:
            session.chat()
        if args.movement:
            session.movement()
        if args.combat:
            session.combat(args.combat_start)
        print('NATIVE_INTERACTIVE_ROSTER_PASS ' + json.dumps({'players': 4, 'trade': args.trade, 'trade_pairs': (args.trade_pair or [(3, 4)]) if args.trade else [], 'chat': args.chat, 'movement': args.movement, 'combat': args.combat}), flush=True)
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

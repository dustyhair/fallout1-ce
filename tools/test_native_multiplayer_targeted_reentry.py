#!/usr/bin/env python3
"""Start a second ordinary encounter with a guest whose previous turn left 0 AP."""

import argparse
import json
import pathlib
import shutil
import tempfile
import time

from test_native_multiplayer_interactive_roster import NativeSession
from test_native_multiplayer_ordinary_encounter import (
    actor, distance, encounter, enter_albert_campaign, loot, neighbors,
)


def pistol(session, process):
    return next(item for item in session.state(process)['local_inventory'] if item['pid'] == 8)


def adjacent_target(session, process):
    session.input(process, 'key home')
    for _ in range(8):
        state = session.state(process)
        candidates = [entry for entry in state['visible_critters']
                      if entry['name'] == 'Cave Rat' and entry['hp'] > 0]
        if not candidates:
            raise RuntimeError('no further native rat visible for the short AP control')
        target = min(candidates, key=lambda entry: entry['distance'])
        player = actor(state, 2)
        if distance(player['tile'], target['tile']) <= 1:
            return target
        occupied = {entry['tile'] for entry in state['players'] if entry['player_id'] != 2}
        goals = sorted((tile for tile in neighbors(target['tile']) if tile not in occupied),
                       key=lambda tile: distance(tile, player['tile']))
        session.command(process, f'game_move {goals[0]} 0 run')
        deadline = time.monotonic() + 2
        while (time.monotonic() < deadline
               and actor(session.state(process), 2)['tile'] != goals[0]
               and session.state(1)['phase'] == 'exploration'):
            time.sleep(0.05)
        session.input(process, 'key home')
        time.sleep(0.15)
    raise RuntimeError('ordinary movement did not reach an adjacent second rat')


def verify_reentry(session, expect_rejection):
    process = session.process_for_id(2)
    target = adjacent_target(session, process)
    state = session.state(process)
    player = actor(state, 2)
    weapon = pistol(session, process)
    if (state['phase'] != 'exploration' or player['ap'] != 0
            or distance(player['tile'], target['tile']) > 1
            or not weapon['right_hand'] or weapon['ammo'] <= 0):
        raise RuntimeError('ordinary AP0, adjacent target and loaded-pistol preconditions failed')
    print('NATIVE_TARGETED_REENTRY_PRECONDITION ' + json.dumps({
        'actor': player, 'weapon': weapon, 'target': target,
    }, separators=(',', ':')), flush=True)
    before_sequence = max(event['seq'] for event in session.events(process))
    def rejected():
        return any(event['seq'] > before_sequence
                   and event['event'] == 'multiplayer_command_rejected'
                   and 'reason=6' in event['text'] for event in session.events(process))

    def submitted():
        return rejected() or session.state(process)['phase'] == 'combat' or pistol(session, process)['ammo'] != weapon['ammo']

    session.input(process, 'click 300 430')
    time.sleep(0.2)
    # Rat sprites are small and move between journal frames. Try a few nearby
    # pixels, stopping as soon as a real command result or combat is observed.
    for offset in (0, 2, -2, 4, -4):
        if submitted():
            break
        target = next((entry for entry in session.state(process)['visible_critters']
                       if entry['entity_id'] == target['entity_id'] and entry['hp'] > 0), None)
        if target is None:
            raise RuntimeError('second rat left the actual native view before targeted input')
        session.input(process, f"click {target['screen_x']} {target['screen_y'] + offset}")
        deadline = time.monotonic() + 0.6
        while time.monotonic() < deadline and not submitted():
            time.sleep(0.05)
    if expect_rejection:
        session.wait(rejected, 'old native targeted-start rejection')
        time.sleep(0.3)
        if session.state(process)['phase'] != 'exploration' or pistol(session, process)['ammo'] != weapon['ammo']:
            raise RuntimeError('negative control changed phase or ammunition')
        print('NATIVE_TARGETED_REENTRY_REJECTION_PASS actor=2 prior_ap=0 native_ui=1 ammunition_unchanged=1', flush=True)
        return

    session.wait(lambda: any(session.state(peer)['phase'] == 'combat' for peer in session.processes),
                 'fixed native targeted combat start')
    ended = set()
    deadline = time.monotonic() + 45
    while time.monotonic() < deadline:
        authority = session.state(1)
        if pistol(session, process)['ammo'] == weapon['ammo'] - 1:
            break
        turn = authority['combat_owner_player_id'], authority['combat_turn_revision']
        if turn[0] and turn[0] != 2 and turn not in ended:
            session.input(session.process_for_id(turn[0]), 'key space')
            ended.add(turn)
        time.sleep(0.05)
    else:
        raise RuntimeError('fixed targeted start did not execute its normal deferred shot')
    session.wait(lambda: all(actor(session.state(peer), 2)['ap'] == 1
                             for peer in session.processes), 'four replicated five-AP shot charges')
    if pistol(session, process)['ammo'] != weapon['ammo'] - 1:
        raise RuntimeError('targeted initial attack consumed the wrong ammunition quantity')
    print('NATIVE_TARGETED_REENTRY_PASS actor=2 prior_ap=0 native_turn_ap=6 shot_cost=5 ammunition_consumed=1 replicated_ap=4 native_ui=1 helper_setup=0', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=pathlib.Path)
    parser.add_argument('data_root', type=pathlib.Path)
    parser.add_argument('--port', type=int, default=28810)
    parser.add_argument('--expect-rejection', action='store_true', help='Negative control for a binary with the old exploration AP preflight.')
    parser.add_argument('--keep-profiles', action='store_true')
    args = parser.parse_args()
    root = pathlib.Path(tempfile.mkdtemp(prefix='fallout-targeted-reentry-', dir='/var/tmp'))
    print(f'NATIVE_TARGETED_REENTRY_START root={root}', flush=True)
    session = NativeSession(args.binary.resolve(), args.data_root.resolve(), args.port, root)
    success = False
    try:
        session.start()
        enter_albert_campaign(session)
        corpse = encounter(session)
        loot(session, corpse)  # Real window open/close confirms ordinary native teardown.
        verify_reentry(session, args.expect_rejection)
        success = True
    finally:
        session.close()
        if success and not args.keep_profiles:
            shutil.rmtree(root)
            print('NATIVE_TARGETED_REENTRY_PROFILES_REMOVED', flush=True)


if __name__ == '__main__':
    main()

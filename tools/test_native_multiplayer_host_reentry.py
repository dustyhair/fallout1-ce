#!/usr/bin/env python3
"""Exercise nested ordinary host input during a real native combat walk."""

import argparse
import json
import pathlib
import shutil
import tempfile
import time

from test_native_multiplayer_interactive_roster import NativeSession
from test_native_multiplayer_ordinary_encounter import actor, neighbors


def command_result(session, process, command_id):
    return next((event for event in reversed(session.events(process))
                 if event.get('event') == 'agent_command' and event.get('command_id') == command_id), None)


def host_turn(session):
    deadline = time.monotonic() + 25
    while time.monotonic() < deadline:
        state = session.state(1)
        if state['phase'] == 'exploration':
            session.input(1, 'key a')
            time.sleep(0.3)
            continue
        owner, revision = state['combat_owner_player_id'], state['combat_turn_revision']
        if owner == 1 and actor(state, 1)['ap'] >= 3:
            return revision
        if owner in (2, 3, 4):
            session.input(session.process_for_id(owner), 'key space')
            session.wait(lambda: session.state(1)['combat_turn_revision'] != revision,
                         'ordinary guest turn before host walk', timeout=10)
        else:
            time.sleep(0.05)
    raise RuntimeError('no ordinary host combat turn with movement AP')


def check(session, expect_sequence_gap):
    session.enter_campaign()
    session.verify_entry()
    revision = host_turn(session)
    before = actor(session.state(1), 1)
    inventories = {peer: session.state(peer)['local_inventory'] for peer in session.processes}
    occupied = {entry['tile'] for entry in session.state(1)['players']}
    occupied.update(entry['tile'] for entry in session.state(1)['visible_critters'] if entry['hp'] > 0)
    goals = [tile for tile in neighbors(before['tile']) if tile not in occupied]
    if not goals:
        raise RuntimeError('ordinary spawn has no free adjacent walking tile')
    # Both lines are present before the first is consumed. Native combatMove
    # pumps process_bk while walking, which consumes the second public input.
    move_id = session.command(1, f'game_move {goals[0]} 0 walk')
    nested_id = session.command(1, f"game_face {(before['rotation'] + 2) % 6}")
    session.wait(lambda: command_result(session, 1, move_id) is not None
                 and command_result(session, 1, nested_id) is not None,
                 'host walk and nested public facing results', timeout=10)
    session.wait(lambda: actor(session.state(1), 1)['tile'] != before['tile'],
                 'real native host combat walk', timeout=5)
    after = actor(session.state(1), 1)
    if after['ap'] >= before['ap'] or session.state(1)['combat_turn_revision'] != revision:
        raise RuntimeError('walk did not spend native AP in the same host turn')
    nested = command_result(session, 1, nested_id)
    if nested['seq'] >= command_result(session, 1, move_id)['seq']:
        raise RuntimeError('queued facing ran after the native walk returned, so reentry was not exercised')
    if nested['status'] != 'rejected':
        raise RuntimeError(f'nested facing did not reach the in-flight command boundary: {nested}')
    # A rejected in-flight input must not consume a command sequence. Subsequent
    # legal facing has no path, ammunition or AP-cost precondition.
    for attempt in range(3):
        rotation = (actor(session.state(1), 1)['rotation'] + 1) % 6
        probe_id = session.command(1, f'game_face {rotation}')
        session.wait(lambda: command_result(session, 1, probe_id) is not None,
                     'post-walk host facing result')
        result = command_result(session, 1, probe_id)
        if session.state(1)['combat_turn_revision'] != revision:
            raise RuntimeError('native turn advanced before facing verification')
        if expect_sequence_gap:
            if result['status'] != 'rejected':
                raise RuntimeError('counterfactual host stream recovered unexpectedly')
        else:
            if result['status'] != 'accepted':
                raise RuntimeError(f'host stream rejected a legal post-walk command: {result}')
            session.wait(lambda: all(actor(session.state(peer), 1)['rotation'] == rotation
                                     for peer in session.processes),
                         'authoritative post-walk facing on all four peers')
    session.wait(lambda: all(actor(session.state(peer), 1)['tile'] == after['tile']
                             and actor(session.state(peer), 1)['ap'] == after['ap']
                             for peer in session.processes), 'native host walk/AP replication on all four peers')
    if any(session.state(peer)['local_inventory'] != inventories[peer] for peer in session.processes):
        raise RuntimeError('walk/facing reentry changed a player inventory')
    # Ordinary native Space still advances the turn; verify another authenticated
    # actor can face as well, rather than accepting a globally stopped session.
    session.input(1, 'key space')
    session.wait(lambda: session.state(1)['combat_turn_revision'] != revision,
                 'native host Space after nested input', timeout=10)
    deadline = time.monotonic() + 15
    while time.monotonic() < deadline:
        state = session.state(1)
        owner = state['combat_owner_player_id']
        if owner in (2, 3, 4):
            process = session.process_for_id(owner)
            turn = state['combat_turn_revision']
            session.wait(lambda: session.state(process)['combat_turn_revision'] == turn,
                         'guest native turn presentation')
            rotation = (actor(session.state(process), owner)['rotation'] + 1) % 6
            session.command(process, f'game_face {rotation}')
            session.wait(lambda: all(actor(session.state(peer), owner)['rotation'] == rotation
                                     for peer in session.processes), 'guest facing after host nested input')
            print('NATIVE_HOST_REENTRY_' + ('GAP_REPRODUCED' if expect_sequence_gap else 'PASS')
                  + ' ' + json.dumps({'players': 4, 'real_combat_walk': True,
                                      'nested_input_rejected': True, 'post_walk_probes': 3,
                                      'host_stream_usable': not expect_sequence_gap,
                                      'guest_stream_usable': True}), flush=True)
            return
        time.sleep(0.05)
    raise RuntimeError('no guest turn after ordinary native host Space')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=pathlib.Path)
    parser.add_argument('data_root', type=pathlib.Path)
    parser.add_argument('--port', type=int, default=28920)
    parser.add_argument('--expect-sequence-gap', action='store_true')
    parser.add_argument('--keep-profiles', action='store_true')
    args = parser.parse_args()
    root = pathlib.Path(tempfile.mkdtemp(prefix='fallout-ordinary-host-reentry-', dir='/var/tmp'))
    session = NativeSession(args.binary.resolve(), args.data_root.resolve(), args.port, root)
    print(f'NATIVE_HOST_REENTRY_PROFILES {root}', flush=True)
    success = False
    try:
        session.start()
        check(session, args.expect_sequence_gap)
        success = True
    finally:
        session.close()
        if success and not args.keep_profiles:
            shutil.rmtree(root)
            print('NATIVE_HOST_REENTRY_PROFILES_REMOVED', flush=True)


if __name__ == '__main__':
    main()

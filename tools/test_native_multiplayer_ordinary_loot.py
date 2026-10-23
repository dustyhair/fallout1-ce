#!/usr/bin/env python3
"""Take the installed entrance Bones contents through player four's native UI.

Starts four ordinary campaigns without a smoke flag, placement override or
created items. The stock Bones is a populated item container, not a rat drop.
"""

import argparse
import collections
import pathlib
import shutil
import tempfile
import time

from test_native_multiplayer_interactive_roster import NativeSession


def inventory(session, player_id):
    state = session.state(session.process_for_id(player_id))
    fields = ('entity_id', 'holder_id', 'pid', 'quantity', 'equipped', 'left_hand', 'right_hand', 'armor', 'ammo')
    return tuple(sorted(tuple(item[field] for field in fields) for item in state['local_inventory']))


def counts(session, player_id):
    result = collections.Counter()
    for item in session.state(session.process_for_id(player_id))['local_inventory']:
        result[item['pid']] += item['quantity']
    return result


def human_state(session, process):
    state = session.state(process)
    return state['phase'], tuple((actor['player_id'], actor['tile'], actor['hp'], actor['ap']) for actor in state['players'])


def verify_empty_bones(session):
    """Reopen the installed Bones by native identity, including after load."""
    process = session.process_for_id(4)
    target = next((item for item in session.state(process)['visible_interactables']
                   if item['pid'] == 211 and item['tile'] == 17488 and item['kind'] == 'container'), None)
    if target is None:
        raise RuntimeError('installed entrance Bones container is not visible for empty reopen')
    before = {player_id: inventory(session, player_id) for player_id in range(1, 5)}
    session.command(process, f"game_loot {target['entity_id']}")
    session.wait(lambda: session.state(process)['loot_window_open'], 'ordinary empty Bones reopen')
    session.input(process, 'key A')
    time.sleep(0.5)
    session.input(process, 'key escape')
    session.wait(lambda: not session.state(process)['loot_window_open'] and
                 len({human_state(session, peer) for peer in session.processes}) == 1,
                 'empty Bones native UI close and replicated human state')
    if {player_id: inventory(session, player_id) for player_id in range(1, 5)} != before:
        raise RuntimeError('reopening the emptied stock container duplicated or moved inventory')


def verify_loot(session):
    process = session.process_for_id(4)
    state = session.state(process)
    if 'loot_window_open' not in state:
        raise RuntimeError('binary lacks the native loot-window journal observer')
    target = next((item for item in state['visible_interactables']
                   if item['pid'] == 211 and item['tile'] == 17488 and item['kind'] == 'container'), None)
    if target is None:
        raise RuntimeError('installed entrance Bones container is not visible')
    before_inventory = {player_id: inventory(session, player_id) for player_id in range(1, 5)}
    before = {player_id: counts(session, player_id) for player_id in range(1, 5)}
    expected = before[4].copy()
    expected.update({4: 1, 30: 1})  # Stock Knife and one 10mm AP clip.
    session.command(process, f"game_loot {target['entity_id']}")
    session.wait(lambda: session.state(process)['loot_window_open'], 'ordinary player-4 Bones approach and native window', timeout=20)
    if any(session.state(peer)['loot_window_open'] for peer in session.processes if peer != process):
        raise RuntimeError('Bones loot opened another player window')
    session.input(process, 'key A')
    session.wait(lambda: counts(session, 4) == expected, 'native Take All stock Knife and ammo transfer')
    for player_id in (1, 2, 3):
        if inventory(session, player_id) != before_inventory[player_id]:
            raise RuntimeError(f'container loot changed observer player {player_id} inventory')
    owner = next(actor['entity_id'] for actor in session.state(process)['players'] if actor['player_id'] == 4)
    for item in session.state(process)['local_inventory']:
        if item['pid'] in (4, 30) and item['holder_id'] != owner:
            raise RuntimeError('received stock item has the wrong canonical native holder')
    if sum(session.inventory_total(player_id, 4) for player_id in range(1, 5)) != sum(before[player_id][4] for player_id in before) + 1:
        raise RuntimeError('roster Knife quantity is not conserved from the stock container')
    session.input(process, 'key escape')
    session.wait(lambda: not session.state(process)['loot_window_open'] and
                 all(session.state(peer)['phase'] == 'exploration' for peer in session.processes)
                 and len({human_state(session, peer) for peer in session.processes}) == 1,
                 'native Bones UI close and replicated ordinary approach')
    # Reopening and taking again must not duplicate the native contents.
    time.sleep(0.3)
    verify_empty_bones(session)
    print('NATIVE_ORDINARY_POPULATED_CONTAINER_PASS players=4 looter=4 installed_bones_tile=17488 stock_knife_added=1 stock_ammo_clip_added=1 canonical_holder=4 observers_unchanged=3 native_take_all=1 native_window_open_close=1 replicated_human_state=4 empty_reopen_no_duplicate=1 helper_setup=0', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=pathlib.Path)
    parser.add_argument('data_root', type=pathlib.Path)
    parser.add_argument('--port', type=int, default=26588)
    parser.add_argument('--keep-profiles', action='store_true')
    args = parser.parse_args()
    root = pathlib.Path(tempfile.mkdtemp(prefix='fallout-ordinary-loot-', dir='/var/tmp'))
    print(f'NATIVE_ORDINARY_POPULATED_CONTAINER_START root={root}', flush=True)
    session = NativeSession(args.binary.resolve(), args.data_root.resolve(), args.port, root)
    success = False
    try:
        session.start()
        session.enter_campaign()
        session.verify_entry()
        verify_loot(session)
        success = True
    finally:
        session.close()
        if success and not args.keep_profiles:
            shutil.rmtree(root)
            print('NATIVE_ORDINARY_POPULATED_CONTAINER_PROFILES_REMOVED', flush=True)


if __name__ == '__main__':
    main()

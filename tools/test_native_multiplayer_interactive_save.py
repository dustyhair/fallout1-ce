#!/usr/bin/env python3
"""Save and resume four ordinary native sessions through the real menus."""

import argparse
import json
import os
import pathlib
import shutil
import subprocess
import tempfile
import time

from test_native_multiplayer_interactive_roster import NativeSession
from test_native_multiplayer_roster_save import inspect_saved_slot
from test_native_multiplayer_ordinary_loot import verify_empty_bones, verify_loot


# Stock MASTER.DAT PREMADE/*.GCD base fields, independently decoded using
# critter_read_data's layout. These are raw SPECIAL values before traits.
PRESETS = {
    1: ('Max Stone', (8, 4, 9, 4, 4, 7, 4), 23, 0, 0),
    2: ('Natalia', (3, 5, 5, 6, 7, 9, 5), 17, 1, 1),
    3: ('Albert', (5, 6, 4, 9, 6, 4, 6), 27, 0, 2),
    4: ('Natalia', (3, 5, 5, 6, 7, 9, 5), 17, 1, 1),
}


def enter_mixed_campaign(session):
    for _ in range(4):
        for process in session.processes:
            session.input(process, 'key space')
        time.sleep(0.3)
    for process in session.processes:
        session.input(process, 'key n')
    time.sleep(0.5)
    for process, preset in PRESETS.items():
        for _ in range(preset[4]):
            session.input(process, 'key right')
            time.sleep(0.15)
    for process in session.processes:
        session.input(process, 'key t')
    for _ in range(30):
        pending = [process for process in session.processes if session.state(process) is None]
        if not pending:
            break
        for process in pending:
            session.input(process, 'key space')
        time.sleep(0.5)
    session.verify_entry()
    expected = {}
    for process, preset in PRESETS.items():
        state = session.state(process)
        player_id = state['local_player_id']
        actor = next(actor for actor in state['players'] if actor['player_id'] == player_id)
        if actor['name'] != preset[0]:
            raise RuntimeError(f'physical process {process} did not retain its selected {preset[0]} preset')
        expected[player_id] = preset
    return expected


def verify_mixed_builds(saved, expected):
    if len({preset[0] for preset in expected.values()}) != 3 or len(set(saved['base_stats'].values())) != 3:
        raise RuntimeError('mixed native roster does not contain three distinct preset names and builds')
    for player_id, (name, special, age, gender, _) in expected.items():
        stats = saved['base_stats'][player_id]
        if (stats[:7], stats[33], stats[34]) != (special, age, gender):
            raise RuntimeError(f'saved player {player_id} build does not match independently decoded {name} GCD')
        # Stock CRITTER.DAT ART/CRITTERS/CRITTERS.LST gives hfjmps=4 and
        # hmjmps=11. Ignore native rotation, animation, and weapon-pose bits.
        if player_id != 1 and (saved['native_records'][player_id][0]['fid'] & 0xFFF) != (4 if gender else 11):
            raise RuntimeError(f'saved player {player_id} unarmored native body art differs from {name} gender')
    print('NATIVE_MIXED_PRESETS_DISK_PASS players=4 distinct_presets=3 natalia_female_slots=2 '
          'gcd_special_age_gender=1 native_gender_body_art=1 physical_to_authenticated_binding=1', flush=True)


def snapshot(session):
    authority = session.state(1)
    fields = ('player_id', 'entity_id', 'name', 'tile', 'elevation', 'rotation', 'hp', 'ap', 'poison', 'radiation')
    actors = tuple(tuple(actor[field] for field in fields) for actor in authority['players'])
    inventories = {}
    # Inventory network IDs are rebuilt when loading the native map. Compare
    # complete item state and canonical ownership instead of session IDs.
    item_fields = ('holder_id', 'pid', 'quantity', 'equipped', 'left_hand', 'right_hand', 'armor', 'ammo')
    for player_id in range(1, 5):
        state = session.state(session.process_for_id(player_id))
        inventories[player_id] = tuple(sorted(tuple(item[field] for field in item_fields) for item in state['local_inventory']))
    # Native loading changes the extension to .SAV for the same map.
    return {'map': pathlib.Path(authority['map']).stem.upper(), 'actors': actors, 'inventories': inventories}


def converged(session):
    states = [session.state(player) for player in session.processes]
    if any(state is None for state in states):
        return False
    fields = ('player_id', 'entity_id', 'tile', 'elevation', 'rotation', 'hp', 'ap', 'poison', 'radiation')
    actors = [tuple(tuple(actor[field] for field in fields) for actor in state['players']) for state in states]
    return (len(set(actors)) == 1 and all(state['connected'] and state['phase'] == 'exploration' for state in states)
            and {state['local_player_id'] for state in states} == {1, 2, 3, 4})


def restart(session, port):
    session.close()
    session.processes.clear()
    session.port = port
    session.command_ids = {player: 0 for player in range(1, 5)}
    env = dict(os.environ, SDL_AUDIODRIVER='dummy', SDL_RENDER_DRIVER='software')
    for player in range(1, 5):
        directory = session.directory(player)
        for name in ('game.log', 'journal.jsonl', 'commands'):
            path = directory / name
            if path.exists():
                path.rename(directory / ('saved-' + name))
        endpoint = f'--multiplayer-host={port}' if player == 1 else f'--multiplayer-join=127.0.0.1:{port}'
        command = ['timeout', '--kill-after=5s', f'{getattr(session, "process_timeout_seconds", 180)}s', 'xvfb-run', '-a', '--server-args=-screen 0 640x480x24',
                   'sh', '-c', 'printf %s "$DISPLAY" > display; printf %s "$XAUTHORITY" > xauthority; exec "$@"',
                   'sh', './fallout-ce', endpoint, '--multiplayer-players=4',
                   f'--agent-command-file={directory}/commands', f'--agent-journal={directory}/journal.jsonl']
        with (directory / 'game.log').open('w') as output:
            session.processes[player] = subprocess.Popen(command, cwd=directory, env=env,
                stdout=output, stderr=subprocess.STDOUT, start_new_session=True)
        if player == 1:
            session.wait(lambda: 'WAITING ON PORT' in session.log(1), 'fresh native host listener')
    session.wait(lambda: all(any(event.get('status') == 'ready' for event in session.events(player))
                            for player in session.processes), 'fresh agent readiness')


def native_save(session, slot_number=1):
    directory = session.directory(1)
    # Use the ordinary options menu. Agent input supports printable/native
    # navigation keys, avoiding X11 focus dependence for an F4 shortcut.
    session.input(1, 'key escape')
    time.sleep(0.3)
    session.input(1, 'key s')
    time.sleep(0.5)
    session.input(1, 'key home')
    for _ in range(slot_number - 1):
        session.input(1, 'key down')
    session.input(1, 'key enter')
    time.sleep(0.3)
    session.input(1, 'text Ordinary four-player save')
    session.input(1, 'key enter')
    slot = directory / f'DATA/SAVEGAME/SLOT{slot_number:02d}'
    session.wait(lambda: (slot / 'MULTI.DAT').is_file() and (slot / 'SAVE.DAT').is_file()
                 and not (slot / 'SAVE.RBK').exists(), 'actual native save-menu publication', timeout=30)
    session.wait(lambda: converged(session), 'post-save canonical actor convergence')
    time.sleep(0.4)
    baseline = snapshot(session)
    names = {actor['player_id']: actor['name'] for actor in session.state(1)['players']}
    saved = inspect_saved_slot(directory, 4, names, slot_number)
    if saved['actor_ids'] != {actor['player_id']: actor['entity_id'] for actor in session.state(1)['players']}:
        raise RuntimeError('saved sidecar actor identities differ from the ordinary native roster')
    for player_id, records in saved['native_records'].items():
        disk = records[0]
        actor = next(actor for actor in session.state(1)['players'] if actor['player_id'] == player_id)
        if (disk['tile'], disk['elevation'], disk['rotation'], disk['data'][8], disk['data'][3], disk['data'][10], disk['data'][9]) != (
                actor['tile'], actor['elevation'], actor['rotation'], actor['hp'], actor['ap'], actor['poison'], actor['radiation']):
            raise RuntimeError(f'player {player_id} journal state differs from the saved native actor')
    print(f'NATIVE_INTERACTIVE_SAVE_PASS players=4 actual_options_save_menu=1 native_slot={slot_number} independent_disk=1 remote_native_hp_ap_placements=1', flush=True)
    return saved, baseline


def resume(session, slot_number=1):
    for _ in range(4):
        for player in session.processes:
            session.input(player, 'key space')
        time.sleep(0.3)
    session.input(1, 'key l')
    time.sleep(0.5)
    session.input(1, 'key home')
    for _ in range(slot_number - 1):
        session.input(1, 'key down')
    session.input(1, 'key enter')
    for player in range(2, 5):
        session.input(player, 'key n')
    time.sleep(0.5)
    for player in range(2, 5):
        session.input(player, 'key t')
    for _ in range(30):
        pending = [player for player in session.processes if session.state(player) is None]
        if not pending:
            break
        for player in pending:
            session.input(player, 'key space')
        time.sleep(0.5)
    # A guest can still be watching the native intro after the skip loop.
    # Match the host's first-checkpoint readiness window.
    session.wait(lambda: converged(session), 'ordinary host Load Game and guest character-lobby resume', timeout=180)
    session.wait_for_world_ready()


def verify_stock_disk_inventory(session, saved):
    records = [record for record in saved['native_records'][4] if record['pid'] in (4, 30)]
    items = [item for item in session.state(session.process_for_id(4))['local_inventory'] if item['pid'] in (4, 30)]
    disk = sorted((record['pid'], record['quantity'], record['data'][1]) for record in records)
    live = sorted((item['pid'], item['quantity'], item['ammo']) for item in items)
    if {record['pid'] for record in records} != {4, 30} or any(record['depth'] != 1 for record in records) or disk != live:
        raise RuntimeError('saved player-4 native Knife/ammo records differ from owned journal inventory')
    print('NATIVE_STOCK_CONTAINER_DISK_PASS owner=4 knife_pid=4 ammo_pid=30 quantities_and_ammo=1 strict_native_tree=1', flush=True)


def verify_restored_chat(session, sender_name):
    process = session.process_for_id(4)
    message = 'Mixed character identities survived native resume'
    session.input(process, 'key enter')
    time.sleep(0.15)
    session.input(process, 'text ' + message)
    session.input(process, 'key enter')
    session.wait(lambda: all(any(event.get('event') == 'chat' and event.get('player_id') == 4
                                and event.get('text') == message and event.get('player_name') == sender_name
                                for event in session.events(peer)) for peer in session.processes),
                 'restored canonical player-four chat name on every peer')
    print('NATIVE_MIXED_PRESETS_CHAT_PASS sender=4 saved_character_name=1 recipients=4 native_prompt_input=1', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=pathlib.Path)
    parser.add_argument('data_root', type=pathlib.Path)
    parser.add_argument('--port', type=int, default=28500)
    parser.add_argument('--keep-profiles', action='store_true')
    parser.add_argument('--stock-container', action='store_true',
                        help='loot the installed Bones before saving and verify it stays empty after loading')
    parser.add_argument('--mixed-presets', action='store_true',
                        help='select Max Stone, Natalia, Albert, and Natalia through the ordinary character arrows')
    args = parser.parse_args()
    if not 1024 <= args.port <= 65534:
        parser.error('port must leave room for two session ports between 1024 and 65535')
    root = pathlib.Path(tempfile.mkdtemp(prefix='fallout-interactive-save-', dir='/var/tmp'))
    print(f'NATIVE_INTERACTIVE_SAVE_START root={root}', flush=True)
    session = NativeSession(args.binary.resolve(), args.data_root.resolve(), args.port, root)
    success = False
    try:
        session.start()
        if args.mixed_presets:
            expected_presets = enter_mixed_campaign(session)
        else:
            session.enter_campaign()
            session.verify_entry()
        session.trade()
        session.movement()
        if args.stock_container:
            verify_loot(session)
        saved, baseline = native_save(session)
        if args.mixed_presets:
            verify_mixed_builds(saved, expected_presets)
        if args.stock_container:
            verify_stock_disk_inventory(session, saved)
        restart(session, args.port + 1)
        resume(session)
        if args.mixed_presets:
            expected_names = {player_id: preset[0] for player_id, preset in expected_presets.items()}
            session.wait(lambda: all({actor['player_id']: actor['name'] for actor in session.state(process)['players']}
                                    == expected_names for process in session.processes),
                         'saved mixed character names on every restored peer')
        restored = snapshot(session)
        if restored != baseline:
            raise RuntimeError('ordinary native save/resume changed journal-visible player state:\n'
                               + json.dumps({'saved': baseline, 'loaded': restored}, sort_keys=True))
        names = {actor['player_id']: actor['name'] for actor in session.state(1)['players']}
        if inspect_saved_slot(session.directory(1), 4, names) != saved:
            raise RuntimeError('ordinary resume modified native saved actor/build/token identities or published sidecar')
        if args.mixed_presets:
            verify_mixed_builds(saved, expected_presets)
        if args.stock_container:
            verify_stock_disk_inventory(session, saved)
            verify_empty_bones(session)
            if snapshot(session) != restored:
                raise RuntimeError('post-load empty Bones Take All changed restored actor or inventory state')
            print('NATIVE_STOCK_CONTAINER_SAVE_RESUME_PASS looter=4 stock_knife_and_ammo_preserved=1 '
                  'installed_bones_tile=17488 empty_after_fresh_load=1 take_all_no_duplicate=1', flush=True)
        if args.mixed_presets:
            verify_restored_chat(session, expected_presets[4][0])
            live_saved, _ = native_save(session, 2)
            verify_mixed_builds(live_saved, expected_presets)
            for field in ('base_stats', 'actor_ids', 'native_records'):
                if live_saved[field] != saved[field]:
                    raise RuntimeError(f'post-load native slot2 changed original mixed character {field}')
            # These are fresh processes with new bootstrap credentials. Saved
            # replacement slots adopt those credentials, not the old tokens.
            if set(live_saved['token_digests']) & set(saved['token_digests']):
                raise RuntimeError('fresh native session reused an original slot1 reconnect credential')
            if inspect_saved_slot(session.directory(1), 4, names) != saved:
                raise RuntimeError('post-load slot2 publication changed original slot1')
            session.movement()
            print('NATIVE_MIXED_PRESETS_SAVE_RESUME_PASS distinct_presets=3 natalia_female_slots=2 '
                  'live_slot2_builds_art_inventory_actor_ids=1 replacement_tokens_rotated=1 original_slot1_unchanged=1 '
                  'all_peer_character_names=1 restored_mouse_movement_players=4', flush=True)
        print('NATIVE_INTERACTIVE_SAVE_RESUME_PASS players=4 actual_new_game=1 native_save_ui=1 host_load_menu=1 '
              'guest_character_lobby=1 canonical_actor_ids=1 local_inventories=4 hp_ap_placements=1 '
              'published_sidecar_unchanged=1 full_world_digest=0', flush=True)
        success = True
    finally:
        session.close()
        if success and not args.keep_profiles:
            shutil.rmtree(root)
            print('NATIVE_INTERACTIVE_SAVE_PROFILES_REMOVED', flush=True)


if __name__ == '__main__':
    main()

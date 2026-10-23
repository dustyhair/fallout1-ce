#!/usr/bin/env python3
"""Finish one ordinary four-player cave encounter and open its native corpse UI.

Uses normal character selection, installed NPCs, starting equipment and public
player commands. No smoke setup, stat changes, forced AI or combat-exit helper.
"""

import argparse
import collections
import json
import os
import pathlib
import re
import shutil
import subprocess
import tempfile
import time

from test_native_multiplayer_interactive_roster import NativeSession


def cube(tile):
    column = tile % 200
    z = tile // 200 - (column + (column & 1)) // 2
    return column, -column - z, z


def distance(first, second):
    return max(abs(a - b) for a, b in zip(cube(first), cube(second)))


def neighbors(tile):
    offsets = [-201, -1, 200, 1, -199, -200] if tile % 200 & 1 else [-1, 199, 200, 201, 1, -200]
    return [tile + offset for offset in offsets if 0 <= tile + offset < 40000]


def actor(state, player_id):
    return next(entry for entry in state['players'] if entry['player_id'] == player_id)


def living_rats(state):
    return [entry for entry in state['visible_critters'] if entry['hp'] > 0 and entry['name'] == 'Cave Rat']


def enter_albert_campaign(session, frontline_player=1):
    # Albert's ordinary preset starts unarmed. His lower punch damage allows a
    # living rat to take its normal turn before the other players shoot.
    for _ in range(4):
        for process in session.processes:
            session.input(process, 'key space')
        time.sleep(0.3)
    for process in session.processes:
        session.input(process, 'key n')
    time.sleep(0.5)
    selected = [1] if frontline_player == 1 else list(session.processes)
    for process in selected:
        session.input(process, 'key right')
        time.sleep(0.15)
        session.input(process, 'key right')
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
    if actor(session.state(1), frontline_player)['name'] != 'Albert':
        raise RuntimeError('normal character arrows did not select Albert for the frontline player')
    return {entry['player_id']: entry['hp'] for entry in session.state(1)['players']}


def settled_state(session, process):
    state = session.state(process)
    return (state['phase'], tuple((entry['player_id'], entry['hp'], entry['ap'], entry['tile'])
                                 for entry in state['players']))


def inventory_state(session, player_id):
    fields = ('entity_id', 'holder_id', 'pid', 'quantity', 'equipped', 'left_hand', 'right_hand', 'armor', 'ammo')
    return tuple(sorted(tuple(item[field] for field in fields)
                        for item in session.state(session.process_for_id(player_id))['local_inventory']))


def ammunition(session, player_id, clip_capacity):
    inventory = session.state(session.process_for_id(player_id))['local_inventory']
    return sum(item['ammo'] for item in inventory if item['pid'] == 8) + sum(
        (item['quantity'] - 1) * clip_capacity + item['ammo'] for item in inventory if item['pid'] == 29)


def unload_starting_pistol(session):
    """Use the ordinary inventory menu, preserving the real starting rounds."""
    if shutil.which('xdotool') is None:
        raise RuntimeError('--require-reload needs xdotool for the native held-button inventory menu')
    process = session.process_for_id(4)
    inventory = session.state(process)['local_inventory']
    weapon = next(item for item in inventory if item['pid'] == 8)
    capacity = next(item['ammo'] for item in inventory if item['pid'] == 29)
    total = ammunition(session, 4, capacity)
    observers = {player_id: inventory_state(session, player_id) for player_id in (1, 2, 3)}
    directory = session.directory(process)
    environment = dict(os.environ, DISPLAY=(directory / 'display').read_text(),
                       XAUTHORITY=(directory / 'xauthority').read_text())
    # All supported ordinary presets start with the pistol in inventory row 1.
    session.input(process, 'key i')
    session.input(process, 'right_click 160 106')
    session.input(process, 'move 160 106')
    try:
        subprocess.run(['xdotool', 'mousedown', '1'], env=environment, check=True, timeout=5)
        time.sleep(0.7)
        session.input(process, 'move 160 125')  # Select Unload below Look.
        time.sleep(0.1)
    finally:
        subprocess.run(['xdotool', 'mouseup', '1'], env=environment, check=True, timeout=5)
    session.wait(lambda: any(item['entity_id'] == weapon['entity_id'] and item['ammo'] == 0
                            for item in session.state(process)['local_inventory']), 'native inventory pistol unload')
    if ammunition(session, 4, capacity) != total or any(
            inventory_state(session, player_id) != observers[player_id] for player_id in observers):
        raise RuntimeError('native unload changed total rounds or another player inventory')
    session.input(process, 'key escape')
    print(f'NATIVE_ORDINARY_UNLOAD_PASS actor=4 native_inventory_menu=1 starting_rounds={total} ammunition_conserved=1 other_inventories_unchanged=3', flush=True)
    return capacity


def encounter(session, require_npc_hit=False, frontline_player=1, require_reload=False, clip_capacity=24):
    previous_corpses = {entry['entity_id'] for peer in session.processes
                        for entry in session.state(peer)['visible_critters']
                        if entry['name'] == 'Cave Rat' and entry['hp'] <= 0}
    new_corpses = set()
    shooters = [player_id for player_id in range(1, 5) if player_id != frontline_player]
    frontline_process = session.process_for_id(frontline_player)
    for player_id in shooters:
        process = session.process_for_id(player_id)
        weapon = next(entry['entity_id'] for entry in session.state(process)['local_inventory'] if entry['pid'] == 8)
        session.command(process, f'game_equip 0 {weapon} 0 1')
    session.wait(lambda: all(any(entry['pid'] == 8 and entry['right_hand']
                                for entry in session.state(session.process_for_id(player_id))['local_inventory'])
                            for player_id in shooters), 'ordinary supporting starting pistols')
    target = min(living_rats(session.state(frontline_process)), key=lambda entry: entry['distance'])
    target_id = target['entity_id']
    for _ in range(6):
        target = next((entry for entry in living_rats(session.state(frontline_process)) if entry['entity_id'] == target_id), target)
        frontline = actor(session.state(frontline_process), frontline_player)
        if distance(frontline['tile'], target['tile']) <= 1:
            break
        goal = min(neighbors(target['tile']), key=lambda tile: distance(tile, frontline['tile']))
        session.command(frontline_process, f'game_move {goal} 0 run')
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline and session.state(1)['phase'] == 'exploration' and actor(session.state(frontline_process), frontline_player)['tile'] != goal:
            time.sleep(0.05)
    if session.state(1)['phase'] != 'combat':
        if frontline_player == 1:
            session.input(frontline_process, 'click 300 430')
            time.sleep(0.2)
            session.input(frontline_process, f"click {target['screen_x']} {target['screen_y']}")
        else:
            # A normal A-key start lets the still-wandering rat approach the
            # guest through native AI rather than chasing a stale mouse pixel.
            session.input(frontline_process, 'key a')
        session.wait(lambda: session.state(1)['phase'] == 'combat', 'ordinary native combat start')
    start = time.monotonic()
    starting_hp = {entry['player_id']: entry['hp'] for entry in session.state(1)['players']}
    event_start = max(entry['seq'] for entry in session.events(1))
    seen_turns, ai_seen, npc_attack, npc_damage = set(), False, False, False
    displays = []
    reloaded_players = set()
    while time.monotonic() - start < 110:
        state = session.state(1)
        new_corpses.update(entry['entity_id'] for peer in session.processes
                           for entry in session.state(peer)['visible_critters']
                           if entry['name'] == 'Cave Rat' and entry['hp'] <= 0
                           and entry['entity_id'] not in previous_corpses)
        displays = [entry.get('text', '') for entry in session.events(1)
                    if entry['seq'] > event_start and entry['event'] == 'display']
        npc_attack = any(text.startswith('Cave Rat ') and ('missed' in text or ' hit ' in text) for text in displays)
        npc_damage = npc_damage or any(entry['hp'] < starting_hp[entry['player_id']] for entry in state['players'])
        npc_attack = npc_attack or npc_damage
        if state['phase'] == 'exploration':
            break
        owner, revision = state['combat_owner_player_id'], state['combat_turn_revision']
        if owner == 0:
            ai_seen = True
            time.sleep(0.05)
            continue
        if (owner, revision) in seen_turns:
            time.sleep(0.05)
            continue
        process = session.process_for_id(owner)
        def authority_changed():
            authority = session.state(1)
            return authority['phase'] != 'combat' or (authority['combat_owner_player_id'], authority['combat_turn_revision']) != (owner, revision)
        session.wait(lambda: authority_changed() or (session.state(process)['combat_turn_revision'] == revision and
                     session.state(process)['combat_owner_player_id'] == owner), 'local native turn', timeout=10)
        if authority_changed():
            continue  # Journal snapshots can coalesce an intermediate revision.
        seen_turns.add((owner, revision))
        local = session.state(process)
        candidates = sorted(living_rats(local), key=lambda entry: entry['distance'])
        initial_guest_strike = frontline_player != 1 and not ai_seen and owner == frontline_player
        frontline_damaged = actor(state, frontline_player)['hp'] < starting_hp[frontline_player]
        if candidates and (initial_guest_strike or (ai_seen and npc_attack and (frontline_damaged or not require_npc_hit))):
            target = candidates[0]
            weapon = next(entry for entry in local['local_inventory'] if entry['pid'] == 8)
            hit_mode, cost = (2, 5) if weapon['right_hand'] else (4, 3)
            if initial_guest_strike:
                # Stop wandering through native combat first, then close the
                # last hex using normal AP before making the opening punch.
                while distance(actor(local, owner)['tile'], target['tile']) > 1 and actor(local, owner)['ap'] > cost:
                    me = actor(local, owner)
                    occupied = {entry['tile'] for entry in local['players']} | {entry['tile'] for entry in living_rats(local)}
                    goals = sorted((tile for tile in neighbors(me['tile']) if tile not in occupied),
                                   key=lambda tile: distance(tile, target['tile']))
                    if not goals or distance(goals[0], target['tile']) >= distance(me['tile'], target['tile']):
                        break
                    session.command(process, f'game_move {goals[0]} 0 walk')
                    session.wait(lambda: actor(session.state(process), owner)['tile'] != me['tile'], 'ordinary opening combat approach', timeout=3)
                    local = session.state(process)
            if weapon['right_hand'] and weapon['ammo'] == 0:
                ammo_before = weapon['ammo']
                ap_before = actor(local, owner)['ap']
                if ap_before >= 2:
                    rounds_before = ammunition(session, owner, clip_capacity)
                    players_before = {entry['player_id']: (entry['hp'], entry['ap'], entry['tile'], entry['rotation'])
                                      for entry in session.state(1)['players']}
                    inventories_before = {player_id: inventory_state(session, player_id)
                                          for player_id in range(1, 5) if player_id != owner}
                    session.command(process, f"game_reload {weapon['entity_id']} right")
                    session.wait(lambda: any(entry['entity_id'] == weapon['entity_id']
                                             and entry['ammo'] > ammo_before
                                             for entry in session.state(process)['local_inventory'])
                                 and actor(session.state(process), owner)['ap'] == ap_before - 2,
                                 'ordinary pistol reload consumes AP and restores ammo', timeout=3)
                    session.wait(lambda: all(actor(session.state(peer), owner)['ap'] == ap_before - 2
                                             for peer in session.processes), 'four replicated reload AP states')
                    if ammunition(session, owner, clip_capacity) != rounds_before:
                        raise RuntimeError('native reload did not conserve real ammunition')
                    for player_id in range(1, 5):
                        after = actor(session.state(1), player_id)
                        hp, ap, tile, rotation = players_before[player_id]
                        if (after['hp'], after['ap'], after['tile'], after['rotation']) != (
                                hp, ap - 2 if player_id == owner else ap, tile, rotation):
                            raise RuntimeError('native reload changed an unrelated human state')
                        if player_id != owner and inventory_state(session, player_id) != inventories_before[player_id]:
                            raise RuntimeError('native reload changed another player inventory')
                    reloaded_players.add(owner)
                    print(f'NATIVE_ORDINARY_RELOAD_PASS actor={owner} authenticated_command=1 ap_spent=2 ammunition_conserved=1 other_player_hp_ap_tiles_inventory_unchanged=3 replicated_ap=4', flush=True)
            elif actor(local, owner)['ap'] >= cost:
                session.command(process, f"game_attack {target['entity_id']} {hit_mode}")
                time.sleep(0.8)
            local = session.state(process)
            me = actor(local, owner)
            if me['ap'] > 0 and distance(me['tile'], target['tile']) > 1:
                occupied = {entry['tile'] for entry in local['players']} | {entry['tile'] for entry in living_rats(local)}
                goals = sorted((tile for tile in neighbors(me['tile']) if tile not in occupied),
                               key=lambda tile: distance(tile, target['tile']))
                if goals and distance(goals[0], target['tile']) < distance(me['tile'], target['tile']):
                    session.command(process, f'game_move {goals[0]} 0 walk')
                    time.sleep(0.25)
        session.input(process, 'key space')
        time.sleep(0.15)
    if session.state(1)['phase'] != 'exploration' or not ai_seen or not npc_attack:
        raise RuntimeError(f'ordinary encounter did not naturally settle after a native NPC attack: ai={ai_seen}, attack={npc_attack}, messages={displays}')
    if require_npc_hit and not npc_damage:
        raise RuntimeError('ordinary NPC did not deal human HP damage within the bounded native encounter')
    experience = [int(match.group(1)) for text in displays
                  if (match := re.search(r'\bearn\s+(\d+)\s+exp\. points\.', text))]
    if not any(value == 25 or (require_reload and value > 0 and value % 25 == 0) for value in experience):
        raise RuntimeError(f'ordinary encounter omitted native victory XP message: {displays}')
    if require_reload and 4 not in reloaded_players:
        raise RuntimeError('ordinary encounter did not exercise canonical player 4 real reload')
    if require_reload and sum(experience) != 25 * len(new_corpses):
        raise RuntimeError(f'native XP does not match witnessed new cave rat corpses: XP={experience}, dead={sorted(new_corpses)}')
    if {owner for owner, _ in seen_turns} != {1, 2, 3, 4}:
        raise RuntimeError('ordinary encounter did not exercise all four native human turns')
    session.wait(lambda: all(session.state(process)['phase'] == 'exploration' for process in session.processes)
                 and len({settled_state(session, process) for process in session.processes}) == 1,
                 'four native exploration/HP/AP/tile states after victory')
    dead = next((entry for entry in session.state(1)['visible_critters']
                 if entry['entity_id'] == target_id and entry['hp'] <= 0), None)
    if dead is None:
        raise RuntimeError('ordinary target corpse is absent after native victory')
    session.wait(lambda: all(any(entry['entity_id'] == target_id and entry['hp'] <= 0
                                for entry in session.state(process)['visible_critters'])
                            for process in session.processes), 'four replicated native corpse states')
    damaged = ','.join(str(player_id) for player_id, hp in starting_hp.items()
                       if actor(session.state(1), player_id)['hp'] < hp) or 'none'
    if require_npc_hit and actor(session.state(1), frontline_player)['hp'] >= starting_hp[frontline_player]:
        raise RuntimeError(f'native NPC did not damage selected canonical player {frontline_player}')
    print(f'NATIVE_ORDINARY_ENCOUNTER_PASS players=4 frontline_player={frontline_player} native_targeted_start={int(frontline_player == 1)} native_a_key_start={int(frontline_player != 1)} native_human_turns=4 npc_attack=1 npc_human_hp_damage={int(npc_damage)} damaged_players={damaged} replicated_npc_dead=4 new_rat_corpses={len(new_corpses)} native_xp_message={sum(experience)} natural_exploration=1 replicated_hp_ap_tiles=1 helper_setup=0 elapsed={time.monotonic() - start:.3f}', flush=True)
    return dead


def loot(session, corpse):
    process = session.process_for_id(4)
    if 'loot_window_open' not in session.state(process):
        raise RuntimeError('binary lacks read-only native loot-window observer')
    # Native combat teardown and last-turn movement can outlive the logical
    # Exploration event. Approach through an ordinary move before requesting UI.
    time.sleep(0.5)
    occupied = {entry['tile'] for entry in session.state(1)['players'] if entry['player_id'] != 4}
    goals = sorted((tile for tile in neighbors(corpse['tile']) if tile not in occupied),
                   key=lambda tile: distance(tile, actor(session.state(process), 4)['tile']))
    for goal in goals:
        if distance(actor(session.state(process), 4)['tile'], corpse['tile']) <= 1:
            break
        session.command(process, f'game_move {goal} 0 run')
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline and actor(session.state(process), 4)['tile'] != goal:
            time.sleep(0.05)
    session.wait(lambda: distance(actor(session.state(process), 4)['tile'], corpse['tile']) <= 1,
                 'ordinary guest-4 corpse approach')
    time.sleep(0.5)
    before = {player_id: sorted((entry['pid'], entry['quantity']) for entry in
                               session.state(session.process_for_id(player_id))['local_inventory'])
              for player_id in range(1, 5)}
    session.command(process, f"game_loot {corpse['entity_id']}")
    session.wait(lambda: session.state(process)['loot_window_open'], 'guest-4 authenticated corpse loot UI', timeout=20)
    if any(session.state(peer)['loot_window_open'] for peer in session.processes if peer != process):
        raise RuntimeError('guest-4 corpse loot unexpectedly opened another native window')
    session.input(process, 'key A')
    time.sleep(0.3)
    session.input(process, 'key escape')
    session.wait(lambda: not session.state(process)['loot_window_open'] and
                 all(session.state(peer)['phase'] == 'exploration' for peer in session.processes)
                 and len({settled_state(session, peer) for peer in session.processes}) == 1, 'native corpse UI close and movement replication')
    after = {player_id: sorted((entry['pid'], entry['quantity']) for entry in
                              session.state(session.process_for_id(player_id))['local_inventory'])
             for player_id in range(1, 5)}
    if after != before:
        raise RuntimeError('empty ordinary rat corpse changed player inventory')
    print('NATIVE_ORDINARY_CORPSE_UI_PASS looter=4 authenticated_command=1 native_window_observed=1 native_take_all_and_escape=1 empty_corpse=1 inventory_unchanged=4', flush=True)


def use_starting_stimpak(session, initial_full_hp):
    process = session.process_for_id(4)
    before_hp = {entry['player_id']: entry['hp'] for entry in session.state(1)['players']}

    def inventory(player_id):
        fields = ('entity_id', 'holder_id', 'pid', 'quantity', 'equipped', 'left_hand', 'right_hand', 'armor', 'ammo')
        return tuple(sorted(tuple(item[field] for field in fields)
                            for item in session.state(session.process_for_id(player_id))['local_inventory']))

    def counts():
        result = collections.Counter()
        for item in session.state(process)['local_inventory']:
            result[item['pid']] += item['quantity']
        return result

    before_inventory = {player_id: inventory(player_id) for player_id in range(1, 5)}
    expected_counts = counts()
    expected_counts[40] -= 1
    state = session.state(process)
    item = next(entry for entry in state['local_inventory'] if entry['pid'] == 40 and entry['quantity'] > 0)
    target = actor(state, 4)['entity_id']
    if item['holder_id'] != target:
        raise RuntimeError('starting stimpak does not belong to canonical player 4')
    session.command(process, f"game_use_item {item['entity_id']} {target}")
    session.wait(lambda: counts() == expected_counts and all(actor(session.state(peer), 4)['hp'] > before_hp[4]
                                                           for peer in session.processes),
                 'canonical guest-4 native starting-stimpak consumption and replicated healing')
    session.wait(lambda: len({settled_state(session, peer) for peer in session.processes}) == 1,
                 'four native HP/AP/tile states after real stimpak use')
    for player_id in (1, 2, 3):
        if actor(session.state(1), player_id)['hp'] != before_hp[player_id] or inventory(player_id) != before_inventory[player_id]:
            raise RuntimeError(f'guest-4 self healing changed observer player {player_id}')
    after_hp = actor(session.state(1), 4)['hp']
    if after_hp > initial_full_hp:
        raise RuntimeError('native stimpak healing exceeded the ordinary full-HP starting actor')
    print(f'NATIVE_ORDINARY_STIMPAK_PASS consumer=4 owned_starting_item=1 authenticated_use=1 consumed=1 hp_before={before_hp[4]} hp_after={after_hp} initial_full_hp={initial_full_hp} hp_cap_preserved=1 other_player_hp_inventory_unchanged=3 replicated_hp_ap_tiles=4 helper_setup=0', flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=pathlib.Path)
    parser.add_argument('data_root', type=pathlib.Path)
    parser.add_argument('--port', type=int, default=26575)
    parser.add_argument('--keep-profiles', action='store_true')
    parser.add_argument('--require-npc-hit', action='store_true', help='Pass normal human turns until a native NPC attack reduces human HP, then finish the encounter. Native RNG remains unchanged.')
    parser.add_argument('--frontline-player', type=int, choices=(1, 4), default=1, help='Canonical player who approaches and starts the encounter. Guest controls select ordinary Albert presets for every player before admission.')
    parser.add_argument('--use-starting-stimpak', action='store_true', help='After real NPC damage and victory, consume one real owned stimpak through player 4\'s authenticated self-use command.')
    parser.add_argument('--require-reload', action='store_true', help='Use player 4\'s native Inventory Unload menu before combat, then require a real authenticated reload with conserved ammunition and two AP spent. Requires xdotool.')
    args = parser.parse_args()
    if args.use_starting_stimpak and (not args.require_npc_hit or args.frontline_player != 4):
        parser.error('--use-starting-stimpak requires --require-npc-hit --frontline-player 4')
    if args.require_reload and args.frontline_player != 1:
        parser.error('--require-reload requires --frontline-player 1 so player 4 uses the starting pistol')
    root = pathlib.Path(tempfile.mkdtemp(prefix='fallout-ordinary-encounter-', dir='/var/tmp'))
    print(f'NATIVE_ORDINARY_ENCOUNTER_START root={root}', flush=True)
    session = NativeSession(args.binary.resolve(), args.data_root.resolve(), args.port, root)
    if args.require_reload:
        session.process_timeout_seconds = 360
    success = False
    try:
        session.start()
        initial_full_hp = enter_albert_campaign(session, args.frontline_player)
        clip_capacity = unload_starting_pistol(session) if args.require_reload else 24
        corpse = encounter(session, args.require_npc_hit, args.frontline_player, args.require_reload, clip_capacity)
        loot(session, corpse)
        if args.use_starting_stimpak:
            use_starting_stimpak(session, initial_full_hp[4])
        success = True
    finally:
        session.close()
        if success and not args.keep_profiles:
            shutil.rmtree(root)
            print('NATIVE_ORDINARY_ENCOUNTER_PROFILES_REMOVED', flush=True)


if __name__ == '__main__':
    main()

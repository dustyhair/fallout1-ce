#!/usr/bin/env python3
"""Check late ordinary campaign entry using input, journals, and opt-in probes."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import tempfile
import time

from test_native_multiplayer_interactive_roster import NativeSession


def probes(session, process):
    result = []
    for event in session.events(process):
        if event.get('event') == 'multiplayer_startup_probe':
            value = json.loads(event['text'])
            value['time_ms'] = event['time_ms']
            result.append(value)
    return result


def latest_probe(session, process):
    values = probes(session, process)
    return values[-1] if values else {}


def actor(session, process, player):
    return next(value for value in session.state(process)['players'] if value['player_id'] == player)


def inventory_signature(state):
    return sorted((item['pid'], item['quantity'], item['ammo'], item['left_hand'], item['right_hand'], item['armor'])
                  for item in state['local_inventory'])


def run(session, late_id, timeout, early_combat=False):
    session.start()
    session.wait(lambda: all(latest_probe(session, p).get('session', 0) and latest_probe(session, p).get('pin_valid')
                             for p in session.processes), 'authenticated startup probes')
    mapping = {latest_probe(session, p)['local']: p for p in session.processes}
    if set(mapping) != {1, 2, 3, 4}:
        raise RuntimeError(f'noncanonical startup assignments {mapping}')
    late = mapping[late_id]
    healthy = [p for p in session.processes if p != late]
    for _ in range(4):
        for p in session.processes:
            session.input(p, 'key space')
        time.sleep(0.3)
    for p in session.processes:
        session.input(p, 'key n')
    time.sleep(0.5)
    for p in session.processes:
        session.input(p, 'key t')
    for _ in range(30):
        pending = [p for p in healthy if session.state(p) is None]
        if not pending:
            break
        for p in pending:
            session.input(p, 'key space')
        time.sleep(0.5)
    session.wait(lambda: all(session.state(p) for p in healthy), 'healthy ordinary entry')
    if session.state(late):
        raise RuntimeError('late guest entered before the healthy sessions, asymmetry not exercised')
    early = {a['player_id']: a['entity_id'] for a in session.state(mapping[1])['players']}
    initial_inventory = inventory_signature(session.state(mapping[1]))
    print(f'NATIVE_DELAYED_ENTRY_WAIT late={late_id} healthy_worlds=3', flush=True)
    moved = []
    for player in (1, 2, 3, 4):
        if player == late_id:
            continue
        process = mapping[player]
        before = actor(session, process, player)['tile']
        for x, y in [(320, 235), (355, 240), (290, 220), (375, 260)]:
            session.input(process, f'click {x} {y}')
            deadline = time.monotonic() + 3
            while time.monotonic() < deadline:
                if actor(session, process, player)['tile'] != before:
                    break
                time.sleep(0.05)
            if actor(session, process, player)['tile'] != before:
                moved.append(player)
                break
        if player not in moved:
            raise RuntimeError(f'healthy player {player} did not move through ordinary input')
        if session.state(late):
            raise RuntimeError('late intro ended before all healthy movement controls')
    startup_turn = None
    if early_combat:
        if session.state(mapping[1])['phase'] == 'exploration':
            session.input(mapping[1], 'key a')
        session.wait(lambda: all(session.state(p)['phase'] == 'combat' for p in healthy),
                     'ordinary early native combat')
        for _ in range(8):
            authority = session.state(mapping[1])
            owner, revision = authority['combat_owner_player_id'], authority['combat_turn_revision']
            if owner == late_id:
                break
            if session.state(late):
                raise RuntimeError('natural intro ended before early combat control')
            if owner not in mapping:
                session.wait(lambda: session.state(mapping[1])['combat_owner_player_id'] in mapping,
                             'early native NPC turn', timeout=10)
                continue
            session.wait(lambda: session.state(mapping[owner])['combat_turn_revision'] == revision,
                         'early healthy turn presentation')
            session.input(mapping[owner], 'key space')
            session.wait(lambda: session.state(mapping[1])['combat_turn_revision'] != revision,
                         'early healthy native Space end-turn', timeout=10)
        authority = session.state(mapping[1])
        if authority['combat_owner_player_id'] != late_id:
            raise RuntimeError('late actor did not receive a native turn during its intro')
        revision = authority['combat_turn_revision']
        startup_turn = dict(revision=revision, turn_started_ms=authority['time_ms'],
                            hp_before=actor(session, mapping[1], late_id)['hp'])
        session.wait(lambda: session.state(late) is not None or
                     session.state(mapping[1])['combat_turn_revision'] != revision,
                     'late native turn deadline or natural intro end', timeout=70)
        authority = session.state(mapping[1])
        startup_turn.update(observed_ms=authority['time_ms'], next_revision=authority['combat_turn_revision'],
                            next_owner=authority['combat_owner_player_id'],
                            expired_before_native_entry=session.state(late) is None and
                            authority['combat_turn_revision'] != revision,
                            hp_after=actor(session, mapping[1], late_id)['hp'])
        print('NATIVE_DELAYED_STARTUP_TURN ' + json.dumps(startup_turn), flush=True)
    session.wait(lambda: session.state(late) is not None, 'natural late intro completion', timeout)
    session.wait(lambda: all(session.state(p)['map'] == 'V13ENT.MAP' and session.state(p)['connected']
                            and session.state(p)['local_player_id'] == player
                            for player, p in mapping.items()), 'normal late campaign entry')
    session.wait(lambda: len({(session.state(p)['phase'], session.state(p)['combat_owner_player_id'],
                              session.state(p)['combat_turn_revision']) for p in session.processes}) == 1,
                 'late native phase and combat boundary convergence')
    arrival_phase = session.state(mapping[1])['phase']
    if arrival_phase not in ('exploration', 'combat'):
        raise RuntimeError(f'unexpected native arrival phase {arrival_phase}')
    session.wait(lambda: latest_probe(session, late).get('replica_ready') and
                 latest_probe(session, late).get('queued_events') == 0,
                 'late guest checkpoint application')
    session.wait(lambda: all({a['player_id']: a['entity_id'] for a in session.state(p)['players']} == early
                            for p in session.processes), 'native actor identity convergence')
    session.wait(lambda: all(len({actor(session, p, player)['tile'] for p in session.processes}) == 1
                            for player in range(1, 5)), 'four-player native position convergence')
    session.wait(lambda: all(len({tuple(actor(session, p, player)[key] for key in ('tile', 'elevation', 'hp', 'ap'))
                                 for p in session.processes}) == 1 for player in range(1, 5)),
                 'four-player native location, HP and AP convergence')
    if any(inventory_signature(session.state(p)) != initial_inventory for p in session.processes):
        raise RuntimeError('ordinary starting inventories changed during delayed entry')
    inventory_ids = [item['entity_id'] for p in session.processes for item in session.state(p)['local_inventory']]
    if len(set(inventory_ids)) != len(inventory_ids):
        raise RuntimeError('canonical players share a native inventory entity identity')
    # Normal host NPCs keep running during the intro and can start combat.
    # Let the late actor take its own real turn before checking mouse input.
    for _ in range(8):
        authority = session.state(mapping[1])
        if authority['phase'] != 'combat' or authority['combat_owner_player_id'] == late_id:
            break
        owner, revision = authority['combat_owner_player_id'], authority['combat_turn_revision']
        if owner not in mapping:
            session.wait(lambda: session.state(mapping[1])['combat_owner_player_id'] in mapping,
                         'native NPC turn completion', timeout=10)
            continue
        session.wait(lambda: session.state(mapping[owner])['combat_turn_revision'] == revision,
                     'native human turn presentation')
        session.input(mapping[owner], 'key space')
        session.wait(lambda: session.state(mapping[1])['phase'] != 'combat' or
                     session.state(mapping[1])['combat_turn_revision'] != revision,
                     'native Space end-turn', timeout=10)
    if session.state(mapping[1])['phase'] == 'combat':
        session.wait(lambda: all(session.state(p)['combat_owner_player_id'] == late_id for p in session.processes),
                     'late player native combat turn', timeout=10)
    # Exercise the formerly delayed guest after its first native checkpoint.
    before = actor(session, late, late_id)['tile']
    for x, y in [(355, 240), (290, 220), (375, 260), (320, 235)]:
        session.input(late, f'click {x} {y}')
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline and actor(session, late, late_id)['tile'] == before:
            time.sleep(0.05)
        if actor(session, late, late_id)['tile'] != before:
            break
    if actor(session, late, late_id)['tile'] == before:
        raise RuntimeError('late player could not move after checkpoint catchup')
    session.wait(lambda: len({actor(session, p, late_id)['tile'] for p in session.processes}) == 1,
                 'late player ordinary movement replication')
    observation_time = int(time.time() * 1000)
    session.wait(lambda: all(latest_probe(session, mapping[player]).get('live_probe_active') and
                            latest_probe(session, mapping[player])['time_ms'] > observation_time for player in (2, 3, 4)),
                 'live guest authority measurements')
    details = {}
    for player, process in mapping.items():
        values = probes(session, process)
        valid = [v for v in values if v['session'] and v['pin_valid']]
        if len({v['session'] for v in valid}) != 1 or not all(v['pin_unchanged'] for v in valid):
            raise RuntimeError(f'player {player} changed its pinned session')
        if player != 1:
            credentials = [v for v in valid if v['credential_valid']]
            if not credentials or not all(v['credential_unchanged'] for v in credentials):
                raise RuntimeError(f'player {player} changed its reconnect credential')
            live = [v for v in values if v['live_probe_active']]
            if not live or any(v[k] for v in live for k in ('live_scripts', 'live_attacks', 'live_rng')):
                raise RuntimeError(f'player {player} executed guest native rules')
        details[player] = dict(queued_events_peak=max(v['queued_events'] for v in values),
                               queued_checkpoints_peak=max(v['queued_checkpoints'] for v in values),
                               last=values[-1])
    first_healthy = min(next(e for e in session.events(p) if e.get('event') == 'world_state')['time_ms'] for p in healthy)
    first_late = next(e for e in session.events(late) if e.get('event') == 'world_state')['time_ms']
    return dict(late_player=late_id, healthy_mouse_movement=moved, entry_skew_ms=first_late-first_healthy,
                arrival_phase=arrival_phase,
                startup_turn=startup_turn,
                first_healthy_world_ms=first_healthy, first_late_world_ms=first_late,
                native_actor_ids_unchanged=True, all_native_positions_converged=True,
                starting_inventories_unchanged=True, native_inventory_ids_distinct=True,
                starting_stimpaks_per_player=session.inventory_total(1, 40),
                late_native_mouse_movement=True, guest_live_rules_zero=True, probes=details)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    parser.add_argument('data_root', type=Path)
    parser.add_argument('--port', type=int, default=64730)
    parser.add_argument('--late-player', type=int, choices=(2, 3, 4), default=4)
    parser.add_argument('--timeout', type=int, default=120)
    parser.add_argument('--early-combat', action='store_true',
                        help='Observe whether the late actor loses a real sixty-second turn before its intro ends.')
    parser.add_argument('--summary', type=Path)
    args = parser.parse_args()
    root = Path(tempfile.mkdtemp(prefix='fallout-delayed-entry-', dir='/var/tmp'))
    os.environ['FALLOUT_AGENT_STARTUP_PROBE'] = '1'
    session = NativeSession(args.binary.resolve(), args.data_root.resolve(), args.port, root)
    success = False
    try:
        result = run(session, args.late_player, args.timeout, args.early_combat)
        result['binary_sha256'] = hashlib.sha256(args.binary.read_bytes()).hexdigest()
        if args.summary:
            args.summary.write_text(json.dumps(result, indent=2) + '\n')
        print('NATIVE_DELAYED_ENTRY_PASS ' + json.dumps(result), flush=True)
        success = True
    finally:
        session.close()
        if success:
            shutil.rmtree(root)
        else:
            print(f'FAILED_PROFILES={root}', flush=True)


if __name__ == '__main__':
    main()

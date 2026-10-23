#!/usr/bin/env python3
"""Check late ordinary campaign entry using input, journals, and opt-in probes."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import socket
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


def cancel_and_retry(session, mapping, late, early_busy=False):
    host = mapping[1]
    before_session = latest_probe(session, host)['session']
    before_exit = {p: sum(e.get('event') == 'world_exit' for e in session.events(p)) for p in session.processes}
    def saved_files():
        return {str(p.relative_to(session.root)): hashlib.sha256(p.read_bytes()).hexdigest()
                for p in session.root.rglob('*') if p.is_file() and 'SAVEGAME' in [part.upper() for part in p.parts]}
    before_saves = saved_files()
    if early_busy:
        for _ in range(30):
            if 'Preparing the initial multiplayer checkpoint.' in session.log(host):
                break
            session.input(host, 'key space')
            time.sleep(0.03)
        session.wait(lambda: 'Preparing the initial multiplayer checkpoint.' in session.log(host),
                     'host begins strict busy checkpoint preparation')
        if 'NATIVE_STARTUP_BUSY_DRAIN_PASS' in session.log(host):
            raise RuntimeError('busy animation finished before the immediate Escape control')
        if any(session.state(p) for p in session.processes if p != host):
            raise RuntimeError('early Busy cancel requires all peers still in intro')
    else:
        session.wait(lambda: latest_probe(session, host).get('startup_waiting') == 1 and
                     any(latest_probe(session, p).get('replica_ready') for p in session.processes if p not in (host, late)),
                     'stable cancel checkpoint with one guest still in intro')
    entered = {p: session.state(p) is not None for p in session.processes}
    session.input(host, 'key escape')
    def canceled(process):
        if sum(e.get('event') == 'world_exit' for e in session.events(process)) > before_exit[process]:
            return True
        if entered[process]:
            return False
        message = 'MULTIPLAYER START CANCELED:' if process == host else 'MULTIPLAYER START CANCELED BY HOST'
        return (session.state(process) is None and message in session.log(process)
                and 'MULTIPLAYER: NOT CONNECTED' in session.log(process))
    session.wait(lambda: all(canceled(p) for p in session.processes),
                 'host cancel returns entered and intro guests to menu', timeout=20)
    if early_busy and 'NATIVE_STARTUP_BUSY_DRAIN_PASS' not in session.log(host):
        raise RuntimeError('early Escape did not retain strict setup drain before terminal checkpoint')
    if early_busy and ('MULTIPLAYER: ALL PLAYERS READY' in session.log(host)
                       or 'ending checkpoint could not capture' in session.log(host)):
        raise RuntimeError('early Busy cancel released gameplay or failed its strict Ending capture')
    if saved_files() != before_saves:
        raise RuntimeError('canceled initial game wrote a recovery or native save')
    connection = socket.socket()
    try:
        if connection.connect_ex(('127.0.0.1', session.port)) == 0:
            raise RuntimeError('canceled initial host retained its listener')
    finally:
        connection.close()
    print('NATIVE_STARTUP_CANCEL_PASS peers=4 intro_guest=1 no_save=1 listener_closed=1', flush=True)
    # Re-host and join through the ordinary lobby UI in the same processes.
    for p in session.processes:
        session.input(p, 'key m')
    def replace_field(process, value, count):
        session.input(process, 'key end')
        for _ in range(count):
            session.input(process, 'key backspace')
        session.input(process, 'text ' + value)
        session.input(process, 'key enter')
    session.input(host, 'key h')
    replace_field(host, str(session.port), 6)
    session.input(host, 'key enter')  # Existing four-player count.
    for p in session.processes:
        if p == host:
            continue
        session.input(p, 'key j')
        replace_field(p, '127.0.0.1:' + str(session.port), 32)
        session.input(p, 'key enter')
    session.wait(lambda: all(latest_probe(session, p).get('session', 0) not in (0, before_session)
                            and latest_probe(session, p).get('pin_valid') for p in session.processes),
                 'same-process fresh four-player admission')
    new_session = latest_probe(session, host)['session']
    for p in session.processes:
        session.input(p, 'key c')
        time.sleep(0.25)
        session.input(p, 'key t')
    session.wait(lambda: session.log(host).count('MULTIPLAYER LOBBY READY: 4 PLAYERS') >= 2,
                 'fresh four-player character selection')
    retry_time = int(time.time() * 1000)
    session.input(host, 'key s')
    for _ in range(30):
        pending = [p for p in session.processes if not session.state(p) or session.state(p)['time_ms'] < retry_time]
        if not pending:
            break
        for p in pending:
            session.input(p, 'key space')
        time.sleep(0.3)
    session.wait(lambda: all(session.state(p) and session.state(p)['time_ms'] >= retry_time for p in session.processes)
                 and latest_probe(session, host).get('startup_waiting') == 0, 'same-process fresh native entry')
    if any(latest_probe(session, p)['session'] != new_session for p in session.processes):
        raise RuntimeError('retry retained an old initial session')
    session.verify_entry()
    return dict(cancel=True, no_save_written=True, listener_closed=True, intro_guest_exited=True,
                same_process_retry=True, new_session=True, fresh_native_roster=True, early_busy_cancel=early_busy)


def run(session, late_id, timeout, early_combat=False, require_readiness=False, cancel_retry=False, full_turn=False, early_busy_cancel=False):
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
    if early_busy_cancel:
        return cancel_and_retry(session, mapping, late, early_busy=True)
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
    if cancel_retry:
        return cancel_and_retry(session, mapping, late)
    early = {a['player_id']: a['entity_id'] for a in session.state(mapping[1])['players']}
    initial_inventory = inventory_signature(session.state(mapping[1]))
    print(f'NATIVE_DELAYED_ENTRY_WAIT late={late_id} healthy_worlds=3', flush=True)
    moved = []
    def move_healthy():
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
            if not require_readiness and session.state(late):
                raise RuntimeError('late intro ended before all healthy movement controls')
    if not require_readiness:
        move_healthy()
    else:
        session.wait(lambda: latest_probe(session, mapping[1]).get('startup_waiting') == 1,
                     'host initial readiness barrier')
        before = tuple((a['player_id'], a['tile'], a['hp'], a['ap']) for a in session.state(mapping[1])['players'])
        session.input(mapping[1], 'key a')
        host_command = session.command(mapping[1], 'game_face 5')
        session.wait(lambda: any(e.get('command_id') == host_command and e.get('status') == 'rejected' for e in session.events(mapping[1])), 'premature public host command rejection')
        early_guest = next(p for p in healthy if p != mapping[1])
        rejection_count = sum(e.get('event') == 'multiplayer_command_rejected' for e in session.events(early_guest))
        session.input(early_guest, 'click 355 240')
        session.wait(lambda: sum(e.get('event') == 'multiplayer_command_rejected' for e in session.events(early_guest)) > rejection_count,
                     'premature native guest move rejection')
        session.wait(lambda: session.state(late) is not None, 'natural late intro during readiness hold', timeout)
        first_late = next(e for e in session.events(late) if e.get('event') == 'world_state')['time_ms']
        held = [e for e in session.events(mapping[1]) if e.get('event') == 'world_state' and e['time_ms'] < first_late]
        if any(e['phase'] != 'exploration' or tuple((a['player_id'], a['tile'], a['hp'], a['ap']) for a in e['players']) != before for e in held):
            raise RuntimeError('host mutated native actors or started combat before late initial readiness')
        session.wait(lambda: latest_probe(session, mapping[1]).get('startup_waiting') == 0,
                     'host releases initial barrier after all native checkpoint ACKs')
        move_healthy()
    startup_turn = None
    if early_combat and not require_readiness:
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
    if early_combat and require_readiness:
        session.input(mapping[1], 'key a')
        session.wait(lambda: all(session.state(p)['phase'] == 'combat' for p in session.processes),
                     'ordinary combat after complete native readiness')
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
    def advance_to_late():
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
    advance_to_late()
    full_turn_observation = None
    if full_turn:
        current = session.state(mapping[1])
        if current['phase'] != 'combat' or current['combat_owner_player_id'] != late_id:
            raise RuntimeError('full-turn observation requires the late actor first real combat turn')
        revision = current['combat_turn_revision']
        started = current['time_ms']
        session.wait(lambda: session.state(mapping[1])['combat_turn_revision'] != revision,
                     'late first post-ready native sixty-second turn', timeout=70)
        expired = session.state(mapping[1])
        duration = expired['time_ms'] - started
        if not 58500 <= duration <= 62500:
            raise RuntimeError(f'late actor first native turn duration was {duration}ms')
        full_turn_observation = dict(revision=revision, started_ms=started, expired_ms=expired['time_ms'], duration_ms=duration,
                                     native_ui_ready_before_turn=True)
        print('NATIVE_STARTUP_FULL_TURN_PASS ' + json.dumps(full_turn_observation), flush=True)
        advance_to_late()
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
                arrival_phase=arrival_phase, initial_readiness_enforced=require_readiness,
                startup_turn=startup_turn, full_turn=full_turn_observation,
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
    parser.add_argument('--early-busy-cancel', action='store_true')
    parser.add_argument('--cancel-retry', action='store_true')
    parser.add_argument('--full-turn', action='store_true')
    parser.add_argument('--require-readiness', action='store_true', default=True)
    parser.add_argument('--expect-readiness-gap', action='store_false', dest='require_readiness',
                        help='Run the legacy counterfactual on a binary without the startup barrier.')
    parser.add_argument('--busy-animation', action='store_true')
    parser.add_argument('--early-combat', action='store_true',
                        help='Observe whether the late actor loses a real sixty-second turn before its intro ends.')
    parser.add_argument('--summary', type=Path)
    args = parser.parse_args()
    root = Path(tempfile.mkdtemp(prefix='fallout-delayed-entry-', dir='/var/tmp'))
    os.environ['FALLOUT_AGENT_STARTUP_PROBE'] = '1'
    if args.busy_animation or args.early_busy_cancel:
        os.environ['FALLOUT_STARTUP_BUSY_TEST'] = '1'
    session = NativeSession(args.binary.resolve(), args.data_root.resolve(), args.port, root)
    if args.cancel_retry or args.full_turn or args.early_busy_cancel:
        session.process_timeout_seconds = 260
    success = False
    try:
        result = run(session, args.late_player, args.timeout, args.early_combat, args.require_readiness, args.cancel_retry, args.full_turn, args.early_busy_cancel)
        if args.busy_animation and 'NATIVE_STARTUP_BUSY_DRAIN_PASS' not in session.log(1):
            raise RuntimeError('busy setup animation did not reach strict checkpoint drain proof')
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

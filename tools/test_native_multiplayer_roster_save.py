#!/usr/bin/env python3
"""Save a native roster, then load it with fresh TLS sessions and the same profiles."""

import argparse
import hashlib
import os
import pathlib
import re
import shutil
import signal
import struct
import subprocess
import tempfile
import time


def fnv_digest(data):
    digest = 14695981039346656037
    for byte in data:
        digest = ((digest ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return digest


class Reader:
    def __init__(self, data):
        self.data = data
        self.offset = 0

    def take(self, size):
        if size < 0 or self.offset + size > len(self.data):
            raise RuntimeError('truncated native multiplayer save sidecar')
        result = self.data[self.offset:self.offset + size]
        self.offset += size
        return result

    def unpack(self, format_string):
        return struct.unpack(format_string, self.take(struct.calcsize(format_string)))


def inspect_native_roster_tree(blob, object_ids, script_ids):
    """Decode every object in the smoke fixture, independently of the engine.

    Native item records omit their item type. The fixture uses these stock
    prototypes, whose update records contain the listed extra 32-bit words.
    Fail on a new prototype until its native record is explicitly covered.
    """
    # PID 30 is the stock 10mm AP ammo prototype. ITEM_TYPE_AMMO writes
    # updated flags plus ammo quantity, unlike a weapon's three-word record.
    # The ordinary dead-traveler encounter also carries a Spear (7) and
    # Iguana-on-a-stick (81), using native weapon and ordinary item records.
    # Stock quest items 55 (chip), 76 (repair book), 92 (tail), and 98
    # (pump parts) are native misc prototypes with updated flags and a charges word.
    item_words = {
        4: 3, 7: 3, 8: 3, 21: 3, 29: 2, 30: 2, 40: 1, 41: 2,
        55: 2, 76: 2, 79: 3, 81: 1, 92: 2, 98: 2, 211: 1,
    }
    reader = Reader(blob)
    records = []

    def visit(depth, quantity):
        if depth > 64 or len(records) >= 4096:
            raise RuntimeError('native smoke inventory exceeds tree bounds')
        header = reader.unpack('>18i')
        object_id, tile, frame, rotation, fid = header[0], header[1], header[6], header[7], header[8]
        flags, elevation, pid, sid = header[9], header[10], header[11], header[16]
        entries, capacity, unused_pointer = reader.unpack('>3i')
        expected_type = 1 if depth == 0 else 0
        if (object_id < 0 or object_id in object_ids or pid >> 24 != expected_type
                or fid >> 24 & 0xF != expected_type or frame < 0 or rotation not in range(6)
                or elevation not in range(3) or not -1 <= tile < 40000
                or header[13] not in range(9) or header[14] < 0
                or flags & 0x4 or entries < 0 or entries > 4096 or capacity < entries
                or unused_pointer != 0 or sid < -1 or sid >= 0x05000000):
            raise RuntimeError(f'invalid native smoke object id={object_id} pid={pid} sid={sid}')
        if sid != -1:
            if sid in script_ids:
                raise RuntimeError(f'duplicate native smoke script identity {sid}')
            script_ids.add(sid)
        object_ids.add(object_id)
        if depth == 0:
            if pid != 0x1000000 or sid != -1 or tile < 0:
                raise RuntimeError('native smoke root is not a placed remote player')
            words = 11
        else:
            if pid not in item_words:
                raise RuntimeError(f'native smoke prototype {pid} is not covered by disk inspection')
            words = item_words[pid]
        data = reader.unpack(f'>{words}i')
        records.append({'id': object_id, 'pid': pid, 'sid': sid, 'flags': flags, 'fid': fid,
                        'depth': depth, 'quantity': quantity, 'data': data,
                        'tile': tile, 'elevation': elevation, 'rotation': rotation})
        for _ in range(entries):
            child_quantity, = reader.unpack('>i')
            if child_quantity <= 0:
                raise RuntimeError('native smoke stack has invalid quantity')
            visit(depth + 1, child_quantity)

    visit(0, 1)
    if reader.offset != len(blob):
        raise RuntimeError('native smoke actor tree has trailing bytes')
    return records


def inspect_saved_slot(host_profile, players, expected_names=None, slot_number=1):
    slot_name = f'SLOT{slot_number:02d}'
    candidates = [path for path in host_profile.rglob('*')
                  if path.name.upper() == 'MULTI.DAT' and path.parent.name.upper() == slot_name]
    if len(candidates) != 1:
        raise RuntimeError(f'expected one native {slot_name}/MULTI.DAT, found {candidates}')
    path = candidates[0]
    data = path.read_bytes()
    if len(data) < 36 or len(data) > 4 * 1024 * 1024:
        raise RuntimeError('native sidecar size is outside codec bounds')
    magic, version, header_size, generation, save_digest, payload_size, checksum = struct.unpack('>4sHHQQIQ', data[:36])
    if magic != b'FCMD' or version != 8 or header_size != 36 or generation == 0:
        raise RuntimeError('native roster fixture did not write a version-eight save')
    payload = data[36:]
    if len(payload) != payload_size or fnv_digest(payload) != checksum:
        raise RuntimeError('native sidecar payload length/checksum differs')
    native_files = [candidate for candidate in path.parent.iterdir() if candidate.name.upper() == 'SAVE.DAT']
    if len(native_files) != 1 or fnv_digest(native_files[0].read_bytes()) != save_digest:
        raise RuntimeError('native SAVE.DAT does not match the sidecar digest')

    reader = Reader(payload)
    count, = reader.unpack('>H')
    if count != players:
        raise RuntimeError(f'saved roster has {count} players, expected {players}')
    remote_blobs = []
    tokens = []
    native_ids = set()
    script_ids = set()
    native_records = {}
    builds = []
    base_stats = {}
    actor_ids = {}
    minimum_inventory_objects = {}
    # Version eight retains 35 base stats, 35 bonuses, 18 skills, 64 perks,
    # four tagged skills, two traits, and four build scalars before the blob.
    build_base_size = (35 * 2 + 18 + 64 + 4 + 2 + 4) * 4
    for expected_id in range(1, players + 1):
        player_id, name_length = reader.unpack('>IB')
        name = reader.take(name_length).decode('ascii')
        base_build = reader.take(build_base_size)
        actor_id, replacement, reserved8, reserved16 = reader.unpack('>IBBH')
        token = reader.take(32)
        blob_size, = reader.unpack('>I')
        blob = reader.take(blob_size)
        build_extension = reader.take(44)  # Healing uses, Sneak, addictions, progression, selected hand.
        if player_id != expected_id or actor_id == 0 or reserved8 != 0 or reserved16 != 0:
            raise RuntimeError('saved player IDs or record headers differ from the canonical roster')
        expected_name = expected_names[expected_id] if expected_names is not None else f'Roster Player {expected_id}'
        if name != expected_name:
            raise RuntimeError(f'wrong character assigned to saved slot {expected_id}: {name}')
        builds.append(hashlib.sha256(base_build + build_extension).hexdigest())
        base_stats[player_id] = struct.unpack_from('>35i', base_build)
        actor_ids[player_id] = actor_id
        if player_id == 1:
            if blob or replacement:
                raise RuntimeError('host native actor must remain in SAVE.DAT')
            continue
        if not replacement or not any(token) or token in tokens or len(blob) < 128:
            raise RuntimeError(f'player {player_id} lacks independent native object data/credentials')
        object_id, = struct.unpack_from('>i', blob, 0)
        tile, = struct.unpack_from('>i', blob, 4)
        pid, = struct.unpack_from('>i', blob, 44)
        sid, = struct.unpack_from('>i', blob, 64)
        if object_id < 0 or object_id in native_ids or pid != 0x1000000 or sid != -1 or not 0 <= tile < 40000:
            raise RuntimeError(f'player {player_id} native actor identity/placement is invalid')
        native_records[player_id] = inspect_native_roster_tree(blob, native_ids, script_ids)
        minimum_inventory_objects[player_id] = len(native_records[player_id]) - 1
        tokens.append(token)
        remote_blobs.append(hashlib.sha256(blob).hexdigest())
    if len(set(remote_blobs)) != players - 1:
        raise RuntimeError('remote slots reused the same serialized native actor tree')

    _, loot_count, reserved, next_caps, next_item = reader.unpack('>IHHII')
    loot_roster = reader.unpack(f'>{loot_count}I')
    if reserved != 0 or loot_roster != tuple(range(1, players + 1)):
        raise RuntimeError('saved loot roster differs from character roster')
    ownership_count, = reader.unpack('>I')
    if ownership_count > 4096:
        raise RuntimeError('saved ownership table exceeds codec bounds')
    ownership = [reader.unpack('>II') for _ in range(ownership_count)]
    if len({entity for entity, _ in ownership}) != ownership_count:
        raise RuntimeError('saved entity ownership contains duplicate identities')
    for player_id, actor_id in actor_ids.items():
        owned = {entity for entity, owner in ownership if owner == player_id}
        if actor_id not in owned or (player_id != 1 and len(owned) - 1 != minimum_inventory_objects[player_id]):
            raise RuntimeError(f'player {player_id} native inventory is missing from saved entity ownership')
    activity_count, = reader.unpack('>I')
    if activity_count > 64:
        raise RuntimeError('saved activity table exceeds codec bounds')
    for _ in range(activity_count):
        _, _, _, name_size, text_size, _, _ = reader.unpack('>QIBBHii')
        reader.take(name_size + text_size)
    if reader.offset != len(payload):
        raise RuntimeError('native sidecar has unexplained trailing data')
    return {'path': path, 'bytes': data, 'generation': generation,
            'blob_digests': remote_blobs, 'build_digests': builds, 'native_records': native_records,
            'actor_ids': actor_ids, 'base_stats': base_stats,
            'loot_cursors': {'caps': next_caps, 'items': next_item},
            'token_digests': [hashlib.sha256(token).hexdigest() for token in tokens]}


def find_native_item_script_record(data, script_id, object_id):
    """Locate the fixed header of an item script in a native map fixture."""
    if script_id >> 24 != 3 or object_id < 0:
        raise RuntimeError('native item script probe requires an item SID and native object ID')
    signature = struct.pack('>i', script_id)
    matches = []
    offset = 0
    while True:
        offset = data.find(signature, offset)
        if offset < 0:
            break
        if offset % 4 == 0 and offset + 24 <= len(data):
            sid, next_script, flags, script_index, program, native_id = struct.unpack_from('>6i', data, offset)
            if script_index >= 0 and program == 0 and native_id == object_id:
                matches.append(offset)
        offset += 1
    return matches


def stage_interrupted_publication(saved, mode):
    """Simulate a stopped native publication after its durable rollback record.

    This modifies only a newly generated fixture slot. The native loader must
    restore every prior file from this backup set before examining SAVE.DAT.
    """
    slot = saved['path'].parent
    native = [path for path in slot.iterdir() if path.name.upper() == 'SAVE.DAT']
    maps = [path for path in slot.iterdir() if path.suffix.upper() == '.SAV']
    if len(native) != 1 or not maps or (slot / 'SAVE.RBK').exists():
        raise RuntimeError('interrupted publication requires a complete committed native fixture')
    paths = native + maps + [saved['path']]
    originals = {path: path.read_bytes() for path in paths}
    backups = {path.with_suffix('.BAK') for path in native + maps}
    if len(backups) != len(native) + len(maps):
        raise RuntimeError('native fixture backup names collide')
    for path in native + maps:
        shutil.copy2(path, path.with_suffix('.BAK'))
    shutil.copy2(saved['path'], slot / 'MULTI.RSV')
    (slot / 'SAVE.RBT').write_text(f'FALLOUT-ROLLBACK-2 {len(maps)} 1\n')
    (slot / 'SAVE.RBT').replace(slot / 'SAVE.RBK')
    if mode == 'missing':
        native[0].unlink()
    elif mode == 'truncated':
        native[0].write_bytes(b'X')
    else:
        raise ValueError(f'unknown interrupted publication mode: {mode}')
    return originals


def probe_corrupt_item_script(profiles, port, saved, record):
    matches = []
    for path in saved['path'].parent.iterdir():
        if path.suffix.upper() != '.SAV':
            continue
        original = path.read_bytes()
        for offset in find_native_item_script_record(original, record['sid'], record['id']):
            matches.append((path, original, offset))
    if len(matches) != 1:
        raise RuntimeError(f'expected one native item script record to corrupt, found {len(matches)}')
    path, original, offset = matches[0]
    corrupted = bytearray(original)
    struct.pack_into('>i', corrupted, offset + 20, record['id'] ^ 0x40000000)
    try:
        path.write_bytes(corrupted)
        try:
            run_wave(profiles, port, 'corrupt-script', False, True)
        except RuntimeError as error:
            host_log = (profiles[0] / 'corrupt-script.log').read_text(errors='replace')
            if 'Multiplayer saved roster restore failed: gate=script_identity.' not in host_log:
                raise RuntimeError(f'corrupt native script missed its pre-adoption rejection gate: {error}') from error
            if 'NATIVE_ROSTER_ENTERED player=1 ' in host_log or 'NATIVE_ROSTER_WORLD_PASS' in host_log:
                raise RuntimeError('corrupt native script was adopted before rejection')
        else:
            raise RuntimeError('corrupt native script was accepted')
    finally:
        path.write_bytes(original)
    if saved['path'].read_bytes() != saved['bytes'] or path.read_bytes() != original:
        raise RuntimeError('native item script probe changed the published save')
    print(f'NATIVE_MULTIPLAYER_ROSTER_SCRIPT_ID_REJECT_PASS players={len(profiles)} '
          f'wrong_native_id=1 before_adoption=1 native_map_restored=1 sidecar_unchanged=1', flush=True)


def prepare_profiles(root, binary, data_root, players):
    profiles = []
    for player_id in range(1, players + 1):
        profile = root / f'player-{player_id}'
        profile.mkdir()
        shutil.copy2(binary, profile / 'fallout-ce')
        shutil.copytree(data_root / 'data', profile / 'DATA')
        for archive in ('master.dat', 'critter.dat'):
            (profile / archive).symlink_to(data_root / archive)
        config = (data_root / 'fallout.cfg').read_text()
        config = re.sub(r'(?m)^(master_patches|critter_patches)\s*=.*$', r'\1=DATA', config)
        config = re.sub(r'(?m)^(width|height)\s*=.*$',
                        lambda match: f'{match[1]}={640 if match[1] == "width" else 480}', config)
        (profile / 'fallout.cfg').write_text(config.replace('enabled=1', 'enabled=0'))
        profiles.append(profile)
    return profiles


def marker_fields(text, marker):
    lines = [line for line in text.splitlines() if line.startswith(marker + ' ')]
    if not lines:
        raise RuntimeError(f'missing {marker} proof')
    return dict(re.findall(r'(\w+)=(-?\d+)', lines[-1]))


def saved_player_states(text, stage, players):
    prefix = f'NATIVE_ROSTER_SAVED_STATE stage={stage} '
    states = {}
    for line in text.splitlines():
        if not line.startswith(prefix):
            continue
        fields = dict(re.findall(r'(\w+)=(-?\d+)', line))
        player_id = int(fields.get('player', 0))
        required = ('inventory', 'hp', 'poison', 'radiation', 'timer')
        if player_id in states or player_id not in range(2, players + 1) or any(field not in fields for field in required):
            raise RuntimeError(f'invalid or duplicate saved-state proof: {line}')
        states[player_id] = {field: fields[field] for field in required}
    if set(states) != set(range(2, players + 1)):
        raise RuntimeError(f'{stage} omitted remote-player native saved-state proofs: {states}')
    return states


def run_wave(profiles, port, wave, travel, real_item_script=False, roundtrip=False):
    players = len(profiles)
    processes = []
    env = dict(os.environ, TMPDIR='/var/tmp', SDL_AUDIODRIVER='dummy', SDL_RENDER_DRIVER='software')
    env.pop('FALLOUT_NATIVE_ROSTER_REAL_ITEM_SCRIPT', None)
    if real_item_script:
        env['FALLOUT_NATIVE_ROSTER_REAL_ITEM_SCRIPT'] = '1'

    def log(profile):
        path = profile / f'{wave}.log'
        return path.read_text(errors='replace') if path.exists() else ''

    def wait_for(profile, predicate, description, seconds):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            text = log(profile)
            if predicate(text):
                return text
            for current, process in processes:
                current_log = log(current)
                if any(marker in current_log for marker in ('NATIVE_ROSTER_WORLD_FAIL', 'NATIVE_ROSTER_SAVE_FAIL',
                                                           'NATIVE_ROSTER_LOAD_FAIL', 'MULTIPLAYER_ROSTER_SMOKE_FAIL')):
                    raise RuntimeError(f'{wave}/{current.name} failed:\n{current_log[-12000:]}')
                if process.poll() is not None:
                    raise RuntimeError(f'{wave}/{current.name} exited with code {process.returncode} before {description}:\n{current_log[-12000:]}')
            time.sleep(0.1)
        raise RuntimeError(f'{wave}/{profile.name} timed out before {description}:\n{log(profile)[-12000:]}')

    try:
        for index, profile in enumerate(profiles):
            endpoint = f'--multiplayer-host={port}' if index == 0 else f'--multiplayer-join=127.0.0.1:{port}'
            command = ['timeout', '--kill-after=5s', '180s', 'xvfb-run', '-a',
                       '--server-args=-screen 0 640x480x24', './fallout-ce', endpoint,
                       f'--multiplayer-players={players}', '--multiplayer-smoke-test', '--multiplayer-smoke-native-roster']
            if wave == 'save':
                command.append('--multiplayer-smoke-roster-save')
                if travel:
                    command.append('--multiplayer-smoke-roster-travel')
                if roundtrip:
                    command.append('--multiplayer-smoke-roster-roundtrip')
            else:
                command.append('--multiplayer-smoke-roster-saved-slot=0')
            with (profile / f'{wave}.log').open('w') as output:
                process = subprocess.Popen(command, cwd=profile, env=env, stdout=output,
                                           stderr=subprocess.STDOUT, start_new_session=True)
            processes.append((profile, process))
            if index == 0:
                wait_for(profile, lambda text: 'WAITING ON PORT' in text, 'host listener', 25)
            elif index < players - 1:
                # Admit each guest before launching the next so the same profile
                # keeps its authenticated slot across the two fresh sessions.
                ready = f'MULTIPLAYER: {index + 1}/{players} CHARACTERS READY'
                wait_for(profiles[0], lambda text, ready=ready: ready in text, f'player {index + 1} admission', 25)

        deadline = time.monotonic() + 175
        while time.monotonic() < deadline:
            if all('MULTIPLAYER_ROSTER_SMOKE_PASS' in log(profile) for profile in profiles):
                break
            for profile, process in processes:
                text = log(profile)
                if 'MULTIPLAYER_ROSTER_SMOKE_FAIL' in text or 'NATIVE_ROSTER_WORLD_FAIL' in text:
                    raise RuntimeError(f'{wave}/{profile.name} failed:\n{text[-12000:]}')
                if process.poll() is not None and 'MULTIPLAYER_ROSTER_SMOKE_PASS' not in text:
                    raise RuntimeError(f'{wave}/{profile.name} exited early with code {process.returncode}:\n{text[-12000:]}')
            time.sleep(0.1)

        digests = []
        for expected_id, (profile, process) in enumerate(processes, 1):
            text = log(profile)
            result = marker_fields(text, 'MULTIPLAYER_ROSTER_SMOKE_PASS')
            initialized = marker_fields(text, 'NATIVE_ROSTER_WORLD_PASS stage=initialized')
            if result.get('player') != str(expected_id) or result.get('players') != str(players) or result.get('actors') != str(players):
                raise RuntimeError(f'{wave}/{profile.name} has wrong authenticated/native roster: {result}')
            if initialized.get('local') != str(expected_id) or initialized.get('actors') != str(players):
                raise RuntimeError(f'{wave}/{profile.name} lost local actor binding: {initialized}')
            for invariant in ('obj_dude_identity', 'human_ai_excluded'):
                if initialized.get(invariant) != '1':
                    raise RuntimeError(f'{wave}/{profile.name} lacks {invariant} proof')
            if expected_id != 1 and any(result.get(rule) != '0' for rule in ('scripts', 'attacks', 'rng')):
                raise RuntimeError(f'{wave}/{profile.name} executed authoritative native rules: {result}')
            if 'digest' not in result:
                raise RuntimeError(f'{wave}/{profile.name} omitted native state digest')
            digests.append(result['digest'])
            if process.wait(timeout=15) != 0:
                raise RuntimeError(f'{wave}/{profile.name} did not exit cleanly:\n{text[-12000:]}')
        if len(set(digests)) != 1:
            raise RuntimeError(f'{wave} native state digests differ: {digests}')
        proof_marker = f'NATIVE_ROSTER_{wave.upper()}_PASS'
        proof = marker_fields(log(profiles[0]), proof_marker)
        for field, expected in (('players', players), ('remote_objects', players - 1), ('sidecar_version', 8)):
            if proof.get(field) != str(expected):
                raise RuntimeError(f'{proof_marker} has wrong {field}: {proof}')
        if wave == 'load':
            for invariant in ('inventories_preserved', 'builds_preserved', 'remote_timers_preserved'):
                if proof.get(invariant) != '1':
                    raise RuntimeError(f'{proof_marker} lacks {invariant} proof: {proof}')
        else:
            if 'Multiplayer save preflight failed: native object identities are ambiguous.' not in log(profiles[0]):
                raise RuntimeError('normal native save API did not reach its identity rejection gate')
            refused = marker_fields(log(profiles[0]), 'NATIVE_ROSTER_SAVE_IDENTITY_REJECT_PASS')
            if refused.get('slot') != '0' or any(refused.get(field) != '1' for field in (
                    'files_unchanged', 'native_forest_unchanged', 'queue_unchanged', 'script_bindings_unchanged',
                    'cursor_unchanged', 'save_context_unchanged')):
                raise RuntimeError(f'native identity rejection changed a published slot or live state: {refused}')
            if travel:
                traveled = marker_fields(log(profiles[0]), 'NATIVE_ROSTER_WORLD_PASS stage=map-travel')
                for field in ('native_load', 'actor_ids_preserved', 'inventory_preserved',
                              'remote_timers_preserved', 'obj_dude_identity', 'native_ids_unique',
                              'nested_script_owner_preserved', 'nested_script_locals_preserved',
                              'nested_timer_exit_applied',
                              'real_item_script_program' if real_item_script else 'synthetic_script_metadata'):
                    if traveled.get(field) != '1':
                        raise RuntimeError(f'native travel fixture omitted {field} proof: {traveled}')
                if roundtrip:
                    returned = marker_fields(log(profiles[0]), 'NATIVE_ROSTER_WORLD_PASS stage=map-roundtrip')
                    if returned.get('legs') != '2' or returned.get('origin') != returned.get('map'):
                        raise RuntimeError(f'native saved-map revisit did not return to its origin: {returned}')
                    for field in ('actor_ids_preserved', 'inventory_preserved', 'remote_timers_preserved',
                                  'native_ids_unique', 'native_actor_scripts_bound',
                                  'nested_script_owner_preserved', 'nested_script_locals_preserved',
                                  'real_item_script_program' if real_item_script else 'synthetic_script_metadata'):
                        if returned.get(field) != '1':
                            raise RuntimeError(f'native saved-map revisit omitted {field} proof: {returned}')
        if wave == 'load' and real_item_script:
            script = marker_fields(log(profiles[0]), 'NATIVE_ROSTER_REAL_ITEM_SCRIPT_PASS stage=loaded')
            if script.get('player') != str(players) or any(script.get(field) != '1' for field in (
                    'script_owner', 'native_id', 'real_program', 'local_vars')):
                raise RuntimeError(f'loaded native item script lost its owner or state: {script}')
        for profile in profiles:
            initialized = marker_fields(log(profile), 'NATIVE_ROSTER_WORLD_PASS stage=initialized')
            if any(initialized.get(field) != '1' for field in (
                    'native_depth_boundary_accepted', 'excessive_native_depth_rejected', 'native_actor_scripts_bound')):
                raise RuntimeError(f'native inventory or actor-script identity guard lacks proof: {initialized}')
        print(f'NATIVE_MULTIPLAYER_ROSTER_{wave.upper()}_WAVE_PASS players={players} '
              f'tls_processes={players} digest={digests[0]} guest_rules=0', flush=True)
        return digests[0], saved_player_states(log(profiles[0]), wave, players)
    finally:
        for _, process in processes:
            if process.poll() is None:
                os.killpg(process.pid, signal.SIGTERM)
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
    parser.add_argument('--port', type=int, default=64620)
    parser.add_argument('--travel', action='store_true')
    parser.add_argument('--roundtrip', action='store_true',
                        help='revisit the native origin before saving; implies --travel')
    parser.add_argument('--interrupt-load', choices=('missing', 'truncated'),
                        help='simulate interrupted publication before fresh load with missing/truncated SAVE.DAT')
    parser.add_argument('--real-item-script', action='store_true',
                        help='retain the stock STIMPACK program on the nested travel item across save/load')
    parser.add_argument('--load-profile-root', type=pathlib.Path,
                        help='retry only the load wave of an existing fixture, retaining its save proofs')
    parser.add_argument('--keep-profiles', action='store_true',
                        help='keep generated game copies after success; failures and --load-profile-root are always retained')
    args = parser.parse_args()
    args.travel = args.travel or args.roundtrip
    if args.real_item_script and not args.travel:
        parser.error('--real-item-script requires --travel')
    if args.interrupt_load and args.load_profile_root is not None:
        parser.error('--interrupt-load requires newly generated fixture profiles')
    if not 1024 <= args.port <= (65533 if args.real_item_script else 65534):
        parser.error('port must leave room for each session port between 1024 and 65535')
    if not args.binary.is_file():
        parser.error(f'missing binary: {args.binary}')
    for name in ('master.dat', 'critter.dat', 'fallout.cfg', 'data'):
        if not (args.data_root / name).exists():
            parser.error(f'missing installed game data: {args.data_root / name}')
    root = args.load_profile_root
    if root is None:
        root = pathlib.Path(tempfile.mkdtemp(prefix='fallout-native-roster-save-', dir='/var/tmp'))
    print(root, flush=True)
    if args.load_profile_root is None:
        profiles = prepare_profiles(root, args.binary.resolve(), args.data_root.resolve(), args.players)
        save_digest, saved_states = run_wave(profiles, args.port, 'save', args.travel, args.real_item_script, args.roundtrip)
        load_port = args.port + 1
    else:
        profiles = [root / f'player-{player_id}' for player_id in range(1, args.players + 1)]
        if any(not profile.is_dir() or not (profile / 'save.log').is_file() for profile in profiles):
            parser.error('existing fixture must contain every player profile and save-wave log')
        save_text = (profiles[0] / 'save.log').read_text(errors='replace')
        save_digest = marker_fields(save_text, 'MULTIPLAYER_ROSTER_SMOKE_PASS')['digest']
        saved_states = saved_player_states(save_text, 'save', args.players)
        for profile in profiles:
            shutil.copy2(args.binary, profile / 'fallout-ce')
        load_port = args.port
    saved = inspect_saved_slot(profiles[0], args.players)
    if args.travel:
        traveled_records = saved['native_records'][args.players]
        bags = [record for record in traveled_records if record['pid'] == 211 and record['depth'] == 1]
        nested_medicine = [record for record in traveled_records if record['pid'] == 40 and record['depth'] == 2]
        if len(bags) != 1 or len(nested_medicine) != 1 or nested_medicine[0]['quantity'] != 1:
            raise RuntimeError('travel fixture did not persist its remote nested bag/stimpak tree')
    print(f'NATIVE_MULTIPLAYER_ROSTER_DISK_PASS players={args.players} remote_objects={args.players - 1} '
          f'sidecar_version=8 independent_blobs=1 save_dat_digest=1 '
          f'native_objects={sum(map(len, saved["native_records"].values()))} '
          f'unique_native_ids=1 exact_inventory_ownership=1 nested_inventory_saved={int(args.travel)} '
          f'path={saved["path"]}', flush=True)
    if args.real_item_script and nested_medicine[0]['sid'] == -1:
        raise RuntimeError('real item script was omitted from the saved native tree')
    interrupted_files = stage_interrupted_publication(saved, args.interrupt_load) if args.interrupt_load else None
    load_digest, loaded_states = run_wave(profiles, load_port, 'load', False, args.real_item_script)
    if interrupted_files is not None:
        if (any(path.read_bytes() != content for path, content in interrupted_files.items())
                or (saved['path'].parent / 'SAVE.RBK').exists()
                or (saved['path'].parent / 'MULTI.RSV').exists()):
            raise RuntimeError('native interruption recovery did not restore the complete prior publication')
        print(f'NATIVE_MULTIPLAYER_ROSTER_INTERRUPT_RECOVERY_PASS players={args.players} '
              f'mode={args.interrupt_load} native_files_restored=1 sidecar_restored=1 rollback_record_removed=1', flush=True)
    for player_id in range(2, args.players + 1):
        if saved_states[player_id] != loaded_states[player_id]:
            raise RuntimeError(f'player {player_id} native inventory/health/timer changed across save/load: '
                               f'{saved_states[player_id]} != {loaded_states[player_id]}')
    loaded = inspect_saved_slot(profiles[0], args.players)
    if saved['bytes'] != loaded['bytes']:
        raise RuntimeError('loading changed the published saved-slot sidecar')
    if args.real_item_script:
        probe_corrupt_item_script(profiles, load_port + 1, saved, nested_medicine[0])
    print(f'NATIVE_MULTIPLAYER_ROSTER_SAVE_LOAD_PASS players={args.players} '
          f'tls_processes={args.players * 2} remote_objects={args.players - 1} '
          f'save_digest={save_digest} load_digest={load_digest} exact_player_states=1 '
          f'saved_slot_unchanged=1 root={root}', flush=True)
    if args.load_profile_root is None and not args.keep_profiles:
        shutil.rmtree(root)
        print(f'NATIVE_ROSTER_SAVE_PROFILES_REMOVED root={root}', flush=True)


if __name__ == '__main__':
    main()

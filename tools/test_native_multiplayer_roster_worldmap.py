#!/usr/bin/env python3
"""Check authenticated roster consent and two native map loads on every peer.

The fixture chooses its destinations directly. Route commands, short native
travel steps, consent, arrival events and replica map loading use game paths.
"""

import argparse
import pathlib
import re
import shutil
import tempfile

from test_native_multiplayer_roster import run_fixture


def fields(line):
    return dict(re.findall(r'(\w+)=(\d+)', line))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=pathlib.Path)
    parser.add_argument('data_root', type=pathlib.Path)
    parser.add_argument('--players', type=int, choices=(3, 4), default=4)
    parser.add_argument('--proposer', type=int, choices=(1, 2, 3, 4), default=4)
    parser.add_argument('--port', type=int, default=28400)
    parser.add_argument('--reconnect', action='store_true')
    parser.add_argument('--takeover', action='store_true', help='Drop the guest controller after route acceptance, then require host takeover and pinned recovery.')
    parser.add_argument('--keep-profiles', action='store_true')
    args = parser.parse_args()
    if args.proposer > args.players:
        parser.error('proposer must be a member of the configured roster')
    if args.takeover and args.proposer == 1:
        parser.error('--takeover requires a guest proposer')
    root = pathlib.Path(tempfile.mkdtemp(prefix='fallout-native-roster-worldmap-', dir='/var/tmp'))
    print(root, flush=True)
    pinned = root / 'fallout-ce-fixture'
    shutil.copy2(args.binary.resolve(), pinned)
    extra = [f'--multiplayer-smoke-roster-worldmap={args.proposer}']
    if args.takeover:
        extra.append('--multiplayer-smoke-roster-worldmap-takeover')
    run_fixture(pinned, args.data_root.resolve(), args.players, args.port, False, root,
                reconnect=args.reconnect,
                extra_arguments=extra)
    digests = {1: [], 2: []}
    host = (root / 'player-1' / 'game.log').read_text(errors='replace')
    initialized = re.findall(r'NATIVE_ROSTER_WORLD_PASS stage=initialized[^\n]*', host)
    origin = fields(initialized[0])['map']
    destination = '13' if origin == '12' else '12'
    seen = set()
    controller_text = None
    for directory in sorted(root.glob('player-*')):
        text = (directory / 'game.log').read_text(errors='replace')
        identity = fields(re.findall(r'MULTIPLAYER_ROSTER_SMOKE_PASS[^\n]*', text)[-1])['player']
        if identity in seen:
            raise RuntimeError('duplicate authenticated player identity')
        seen.add(identity)
        if identity == str(args.proposer):
            controller_text = text
        arrivals = [fields(line) for line in re.findall(r'NATIVE_ROSTER_WORLDMAP_ARRIVAL[^\n]*', text)]
        if len(arrivals) != 2:
            raise RuntimeError(f'player {identity} did not report both native map visits')
        for leg, arrival in enumerate(arrivals, 1):
            expected = {'player': identity, 'leg': str(leg),
                        'map': destination if leg == 1 else origin,
                        'canonical_actor_ids_preserved': '1', 'native_ids_valid': '1', 'inventory_preserved': '1', 'world_position': '1'}
            if any(arrival.get(key) != value for key, value in expected.items()):
                raise RuntimeError(f'player {identity} changed carried state: {arrival}')
            digests[leg].append(arrival['digest'])
    if seen != {str(player) for player in range(1, args.players + 1)}:
        raise RuntimeError('incomplete authenticated roster')
    for leg in (1, 2):
        if len(set(digests[leg])) != 1:
            raise RuntimeError(f'leg {leg} replicas did not converge: {digests[leg]}')
        consents = [fields(line) for line in re.findall(r'NATIVE_ROSTER_WORLDMAP_CONSENT[^\n]*', host)
                    if fields(line).get('leg') == str(leg)]
        if (len(consents) != args.players or consents[0]['player'] != str(args.proposer)
                or {row['player'] for row in consents} != seen
                or [row['count'] for row in consents] != [str(count) for count in range(1, args.players + 1)]
                or any(row.get('valid') != '1' or row.get('authenticated_command') != '1' for row in consents)):
            raise RuntimeError(f'leg {leg} omitted partial consent boundaries: {consents}')
    if not re.search(rf'NATIVE_ROSTER_WORLDMAP_PASS players={args.players} proposer={args.proposer} legs=2\b', host):
        raise RuntimeError('host did not observe every replica on both maps')
    if args.takeover:
        if (not re.search(rf'NATIVE_ROSTER_WORLDMAP_TAKEOVER proposer={args.proposer} leg=1 host_ready=1 native_controller=1 healthy_peers={args.players - 2}\b', host)
                or f'NATIVE_ROSTER_WORLDMAP_DROP player={args.proposer} leg=1 route_accepted=1' not in controller_text
                or f'NATIVE_ROSTER_WORLDMAP_RECONNECT player={args.proposer} leg=1 credential=1 pinned_host=1 recovery=1' not in controller_text):
            raise RuntimeError('guest controller drop, host takeover or pinned recovery was omitted')
    print(f'NATIVE_MULTIPLAYER_ROSTER_WORLDMAP_PASS players={args.players} proposer={args.proposer} '
          f'legs=2 native_visits={args.players * 2} takeover={int(args.takeover)} guest_rules=0 digest1={digests[1][0]} digest2={digests[2][0]}', flush=True)
    if not args.keep_profiles:
        shutil.rmtree(root)
        print(f'NATIVE_ROSTER_PROFILES_REMOVED root={root}', flush=True)


if __name__ == '__main__':
    main()

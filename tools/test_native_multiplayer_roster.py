#!/usr/bin/env python3
"""Run an installed-data roster through independent native TLS clients."""

import argparse
import os
import pathlib
import re
import shutil
import signal
import subprocess
import tempfile
import time


def data_path(data_root, name):
    exact = data_root / name
    return exact if exact.exists() else data_root / name.upper()


def run_fixture(binary, data_root, players, port, travel, root, reconnect=False, combat=False, rest=False, story=False, trade=False, rewards=False, encounter=False, companions=False, dialogue=0, loot=False, roundtrip=False, extra_arguments=()):
    travel = travel or roundtrip
    real_item_script = os.environ.get('FALLOUT_NATIVE_ROSTER_REAL_ITEM_SCRIPT') == '1'
    processes = []
    env = dict(os.environ, TMPDIR='/var/tmp', SDL_AUDIODRIVER='dummy',
               SDL_RENDER_DRIVER='software')

    def read_log(directory):
        return (directory / 'game.log').read_text(errors='replace')

    def wait_for(directory, marker, seconds):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            text = read_log(directory)
            if marker in text:
                return text
            process = next(process for _, current, process in processes if current == directory)
            if process.poll() is not None:
                raise RuntimeError(f'{directory.name} exited before {marker}:\n{text[-10000:]}')
            time.sleep(0.1)
        raise RuntimeError(f'{directory.name} timed out before {marker}:\n{read_log(directory)[-10000:]}')

    try:
        for player_id in range(1, players + 1):
            directory = root / f'player-{player_id}'
            directory.mkdir()
            shutil.copy2(binary, directory / 'fallout-ce')
            shutil.copytree(data_path(data_root, 'data'), directory / 'DATA')
            for archive in ('master.dat', 'critter.dat'):
                (directory / archive).symlink_to(data_path(data_root, archive))
            config = data_path(data_root, 'fallout.cfg').read_text()
            config = re.sub(r'(?m)^master_dat\s*=.*$', 'master_dat=master.dat', config)
            config = re.sub(r'(?m)^critter_dat\s*=.*$', 'critter_dat=critter.dat', config)
            config = re.sub(r'(?m)^(master_patches|critter_patches)\s*=.*$', r'\1=DATA', config)
            config = re.sub(r'(?m)^(width|height)\s*=.*$',
                            lambda match: f'{match[1]}={640 if match[1] == "width" else 480}', config)
            (directory / 'fallout.cfg').write_text(config.replace('enabled=1', 'enabled=0'))
            endpoint = (f'--multiplayer-host={port}' if player_id == 1
                        else f'--multiplayer-join=127.0.0.1:{port}')
            command = ['timeout', '--kill-after=5s', '180s', 'xvfb-run', '-a',
                       '--server-args=-screen 0 640x480x24', './fallout-ce', endpoint,
                       f'--multiplayer-players={players}', '--multiplayer-smoke-test',
                       '--multiplayer-smoke-native-roster']
            command.extend(extra_arguments)
            if travel:
                command.append('--multiplayer-smoke-roster-travel')
            if roundtrip:
                command.append('--multiplayer-smoke-roster-roundtrip')
            if reconnect:
                command.append('--multiplayer-smoke-roster-reconnect')
            if combat:
                command.append('--multiplayer-smoke-roster-combat')
            if rest:
                command.append('--multiplayer-smoke-roster-rest')
            if trade:
                command.append('--multiplayer-smoke-roster-trade')
            if rewards:
                command.append('--multiplayer-smoke-roster-rewards')
            if encounter:
                command.append('--multiplayer-smoke-roster-encounter')
            if companions:
                command.append('--multiplayer-smoke-roster-companions')
            if loot:
                command.append('--multiplayer-smoke-roster-loot')
            if dialogue:
                command.extend([f'--multiplayer-smoke-roster-dialogue={dialogue}', f'--agent-journal={directory}/journal.jsonl'])
            if story:
                command.extend(['--multiplayer-smoke-native-story', f'--agent-command-file={directory}/commands'])
                if player_id == players:
                    command.append('--multiplayer-smoke-native-story-reconnect')
            with (directory / 'game.log').open('w') as output:
                process = subprocess.Popen(command, cwd=directory, env=env,
                                           stdout=output, stderr=subprocess.STDOUT,
                                           start_new_session=True)
            processes.append((player_id, directory, process))
            if player_id == 1:
                wait_for(directory, 'WAITING ON PORT', 25)
            elif story:
                # This fixture deliberately disconnects the final reserved
                # player. Wait for each authenticated admission so startup
                # scheduling cannot assign that process a different slot.
                wait_for(directory, 'CHARACTERS READY', 25)

        deadline = time.monotonic() + 175
        skip_sequence = 0
        while time.monotonic() < deadline:
            if all('MULTIPLAYER_ROSTER_SMOKE_PASS' in read_log(directory)
                   for _, directory, _ in processes):
                break
            for _, directory, process in processes:
                text = read_log(directory)
                if 'NATIVE_ROSTER_WORLD_FAIL' in text:
                    raise RuntimeError(f'{directory.name} native fixture failed:\n{text[-10000:]}')
                if process.poll() is not None and 'MULTIPLAYER_ROSTER_SMOKE_PASS' not in text:
                    raise RuntimeError(f'{directory.name} native smoke exited early:\n{text[-10000:]}')
            if story:
                skip_sequence += 1
                for _, directory, process in processes:
                    if process.poll() is None:
                        with (directory / 'commands').open('a') as commands:
                            commands.write(f'{skip_sequence} key space\n')
            time.sleep(0.1)

        digests = []
        dialogue_rounds = []
        seen_players = set()
        for expected_player, directory, process in processes:
            text = wait_for(directory, 'MULTIPLAYER_ROSTER_SMOKE_PASS', 2)
            if process.wait(timeout=15) != 0:
                raise RuntimeError(f'{directory.name} failed to exit cleanly:\n{text[-10000:]}')
            text = read_log(directory)
            if 'acknowledgement timed out' in text:
                raise RuntimeError(f'{directory.name} lost a terminal or story acknowledgement:\n{text[-10000:]}')
            initialized = re.findall(r'NATIVE_ROSTER_WORLD_PASS stage=initialized[^\n]*', text)
            if not initialized:
                raise RuntimeError(f'{directory.name} has no native actor initialization proof')
            native = dict(re.findall(r'(\w+)=(\d+)', initialized[-1]))
            if native.get('players') != str(players) or native.get('actors') != str(players):
                raise RuntimeError(f'{directory.name} native roster was incomplete: {native}')
            for invariant in ('obj_dude_identity', 'human_ai_excluded', 'canonical_placements', 'unknown_roster_rejected',
                              'native_ids_unique', 'duplicate_native_id_rejected'):
                if native.get(invariant) != '1':
                    raise RuntimeError(f'{directory.name} lacks {invariant} proof')
            results = re.findall(r'MULTIPLAYER_ROSTER_SMOKE_PASS[^\n]*', text)
            result = dict(re.findall(r'(\w+)=(\d+)', results[-1]))
            player_id = int(result.get('player', 0))
            if player_id not in range(1, players + 1) or player_id in seen_players:
                raise RuntimeError(f'unknown or duplicate authenticated player identity: {result}')
            seen_players.add(player_id)
            if expected_player == 1 and player_id != 1:
                raise RuntimeError('the native host lost story ownership')
            if (native.get('local') != str(player_id) or result.get('actors') != str(players)
                    or result.get('players') != str(players)):
                raise RuntimeError(f'{directory.name} local identity or actor count diverged: {result}')
            if player_id != 1 and result.get('scripts') != '0':
                raise RuntimeError(f'{directory.name} executed authoritative scripts: {result}')
            for rule in ('attacks', 'rng'):
                if player_id != 1 and rule in result and result[rule] != '0':
                    raise RuntimeError(f'{directory.name} executed authoritative {rule}: {result}')
            if 'digest' not in result:
                raise RuntimeError(f'{directory.name} omitted its native state digest')
            digests.append(result['digest'])
            if rest and player_id == 1:
                rests = re.findall(r'NATIVE_ROSTER_REST_PASS[^\n]*', text)
                if not rests:
                    raise RuntimeError('host omitted unanimous native rest proof')
                rest_state = dict(re.findall(r'(\w+)=(\d+)', rests[-1]))
                if rest_state.get('players') != str(players) or rest_state.get('approvals') != str(players) or rest_state.get('minutes') != '10':
                    raise RuntimeError(f'shared rest omitted a native roster member: {rest_state}')
                for invariant in ('before_unanimous_clock_held', 'native_clock_advanced', 'realtime_clock_isolated'):
                    if rest_state.get(invariant) != '1':
                        raise RuntimeError(f'rest lacks {invariant} proof')
                waits = set(re.findall(r'NATIVE_ROSTER_REST_WAIT[^\n]*ready=(\d+)', text))
                if waits != {str(count) for count in range(1, players)}:
                    raise RuntimeError(f'rest omitted partial consent boundaries: {waits}')
            if rest and player_id != 1:
                if not re.search(rf'NATIVE_ROSTER_REST_APPROVED player={player_id}\b[^\n]*authenticated_command=1', text):
                    raise RuntimeError(f'player {player_id} omitted its authenticated rest approval')
            if story:
                if text.count(f'NATIVE_STORY_STARTED role={"host" if player_id == 1 else "guest"} revision=1 ') != 1:
                    raise RuntimeError(f'player {player_id} repeated or omitted the real movie')
                if player_id == 1 and not re.search(r'NATIVE_ROSTER_STORY_PASS[^\n]*actual_movie=1 scoped_resolver=1 authenticated_reconnect=1', text):
                    raise RuntimeError('host omitted resolver-scoped movie/reconnect barrier proof')
                if player_id == players and 'NATIVE_STORY_RECONNECT_REQUEST revision=1' not in text:
                    raise RuntimeError('last player omitted its movie-completion reconnect')
            if trade:
                trades = re.findall(rf'NATIVE_ROSTER_TRADE_PASS player={player_id}\b[^\n]*', text)
                if not trades:
                    raise RuntimeError(f'player {player_id} omitted native trade conservation proof')
                trade_state = dict(re.findall(r'(\w+)=(\d+)', trades[-1]))
                expected_results = 0 if player_id == 1 else 2 if player_id == 4 else 3
                expected_values = {'first': 3, 'second': 4, 'caps3': 13, 'caps4': 7,
                                   'items3': 4, 'items4': 2, 'caps_conserved': 20,
                                   'items_conserved': 6, 'targeted_results': expected_results}
                for name, value in expected_values.items():
                    if trade_state.get(name) != str(value):
                        raise RuntimeError(f'player {player_id} trade diverged at {name}: {trade_state}')
                for invariant in ('observers_unchanged', 'authenticated_streams', 'native_executor'):
                    if trade_state.get(invariant) != '1':
                        raise RuntimeError(f'player {player_id} trade lacks {invariant} proof')
                receipts = re.findall(rf'NATIVE_ROSTER_TRADE_RESULT player={player_id}\b[^\n]*', text)
                if len(receipts) != expected_results:
                    raise RuntimeError(f'player {player_id} received the wrong number of targeted trade results')
                if player_id == 1:
                    if 'NATIVE_ROSTER_TRADE_OBSERVERS_PASS players=1,2 rejections=6 revision_held=1 offers_held=1 confirmations_held=1' not in text:
                        raise RuntimeError('host omitted foreign trade rejection proof')
                    outcomes = re.findall(r'NATIVE_ROSTER_TRADE_COMMAND[^\n]*', text)
                    for owner, accepted, expected_count in ((1, 0, 3), (2, 0, 3), (3, 1, 3), (4, 1, 2)):
                        count = sum(f'player={owner} ' in outcome and f'accepted={accepted} ' in outcome for outcome in outcomes)
                        if count != expected_count:
                            raise RuntimeError(f'host omitted player {owner} authenticated executor outcomes: {outcomes}')
            if rewards:
                awards = re.findall(rf'NATIVE_ROSTER_REWARD_PASS player={player_id}\b[^\n]*', text)
                if len(awards) != 1:
                    raise RuntimeError(f'player {player_id} omitted native party reward proof')
                reward_state = dict(re.findall(r'(\w+)=(\d+)', awards[0]))
                for name, value in {'players': 4, 'awards': 2, 'amount_each': 1226,
                                    'party_xp_total': 4904, 'native_level': 2,
                                    'skill_points': 15, 'full_reward_policy': 1,
                                    'replicated_events': 2,
                                    'guest_award_ignored': int(player_id != 1)}.items():
                    if reward_state.get(name) != str(value):
                        raise RuntimeError(f'player {player_id} native party reward diverged at {name}: {reward_state}')
                builds = re.findall(rf'NATIVE_ROSTER_REWARD_BUILD observer={player_id}\b[^\n]*', text)
                if len(builds) != 4 or {int(dict(re.findall(r'(\w+)=(\d+)', build))['player']) for build in builds} != {1, 2, 3, 4}:
                    raise RuntimeError(f'player {player_id} omitted one native progression context')
                events = re.findall(rf'NATIVE_ROSTER_REWARD_EVENT player={player_id}\b[^\n]*', text)
                amounts = [int(dict(re.findall(r'(\w+)=(\d+)', event))['amount']) for event in events]
                if amounts != [1101, 125] or any('valid=1' not in event or 'recipients=4' not in event for event in events):
                    raise RuntimeError(f'player {player_id} party reward attribution diverged: {events}')
                if player_id != 1 and not re.search(rf'NATIVE_ROSTER_REWARD_REPLICA_PASS player={player_id}\b[^\n]*all_builds_unchanged=1 party_entry_point=1', text):
                    raise RuntimeError(f'player {player_id} omitted native guest award suppression')
            if combat and player_id == 1:
                rounds = re.findall(r'NATIVE_ROSTER_COMBAT_PASS[^\n]*', text)
                if not rounds:
                    raise RuntimeError('host omitted native roster combat executor proof')
                round_state = dict(re.findall(r'(\w+)=(\d+)', rounds[-1]))
                if round_state.get('players') != str(players) or round_state.get('initiative') != str(players):
                    raise RuntimeError(f'combat omitted an actual native player actor: {round_state}')
                for invariant in ('context', 'ap', 'foreign_turn', 'all_turns',
                                  'native_state_restored', 'obj_dude_identity', 'executor_fixture'):
                    if round_state.get(invariant) != '1':
                        raise RuntimeError(f'combat lacks {invariant} proof')
            if encounter:
                encounters = re.findall(rf'NATIVE_ROSTER_ENCOUNTER_PASS player={player_id}\b[^\n]*', text)
                if len(encounters) != 1:
                    raise RuntimeError(f'player {player_id} omitted native encounter proof')
                encounter_state = dict(re.findall(r'(\w+)=(\d+)', encounters[0]))
                expected = {'players': 4, 'canonical_initiative': 1, 'bounded_exit': 1,
                            'targeted_results': 0 if player_id == 1 else 2}
                expected.update({'native_loop': 1, 'attacks': 4, 'turn_completions': 4, 'ai_turn_seen': 1}
                                if player_id == 1 else {'replicated_attacks': 4, 'replica_only': 1})
                for name, value in expected.items():
                    if encounter_state.get(name) != str(value):
                        raise RuntimeError(f'player {player_id} encounter diverged at {name}: {encounter_state}')
                if not re.search(rf'NATIVE_ROSTER_ENCOUNTER_INITIATIVE player={player_id}\b[^\n]*native_npc=1 canonical_actors=1', text):
                    raise RuntimeError(f'player {player_id} omitted actual native NPC initiative')
                turns = re.findall(rf'NATIVE_ROSTER_ENCOUNTER_TURN player={player_id}\b[^\n]*', text)
                expected_ap = 5 + (4 + player_id) // 2
                if len(turns) != 1 or dict(re.findall(r'(\w+)=(\d+)', turns[0])).get('initial_ap') != str(expected_ap):
                    raise RuntimeError(f'player {player_id} native encounter used another character\'s AP: {turns}')
                if player_id == 1:
                    outcomes = re.findall(r'NATIVE_ROSTER_ENCOUNTER_COMMAND[^\n]*', text)
                    for owner in range(1, 5):
                        for action in (0, 1):
                            matches = [outcome for outcome in outcomes
                                       if f'player={owner} ' in outcome and f'attack={action} ' in outcome]
                            expected_remaining_ap = 5 + (4 + owner) // 2 - 3
                            if (len(matches) != 1 or 'accepted=1' not in matches[0]
                                    or dict(re.findall(r'(\w+)=(\d+)', matches[0])).get('ap') != str(expected_remaining_ap)):
                                raise RuntimeError(f'player {owner} native encounter command diverged: {matches}')
                    if int(result.get('attacks', 0)) < 4 or int(result.get('rng', 0)) == 0:
                        raise RuntimeError('native host omitted real attack or RNG execution')
                else:
                    receipts = re.findall(rf'NATIVE_ROSTER_ENCOUNTER_RESULT player={player_id}\b[^\n]*', text)
                    attacks = re.findall(rf'NATIVE_ROSTER_ENCOUNTER_ATTACK observer={player_id}\b[^\n]*', text)
                    owners = {int(dict(re.findall(r'(\w+)=(\d+)', attack))['player']) for attack in attacks}
                    if len(receipts) != 2 or any('accepted=1' not in receipt for receipt in receipts) or owners != {1, 2, 3, 4}:
                        raise RuntimeError(f'player {player_id} omitted authenticated attack receipts or replicated owners')
            if companions:
                members = re.findall(rf'NATIVE_ROSTER_COMPANION_PASS player={player_id}\b[^\n]*', text)
                if len(members) != 1:
                    raise RuntimeError(f'player {player_id} omitted first-companion initialization proof')
                member_state = dict(re.findall(r'(\w+)=(\d+)', members[0]))
                for name, value in {'players': 4, 'first_companion': 1, 'empty_native_party_load': 1,
                                    'native_local_leader': 1, 'human_ids_preserved': 1,
                                    'human_scripts_preserved': 1, 'replica_membership': int(player_id != 1)}.items():
                    if member_state.get(name) != str(value):
                        raise RuntimeError(f'player {player_id} first-companion identity diverged at {name}: {member_state}')
            if dialogue:
                conversations = re.findall(rf'NATIVE_ROSTER_DIALOGUE_PASS player={player_id}\b[^\n]*', text)
                if len(conversations) != 1:
                    raise RuntimeError(f'player {player_id} omitted actual native dialogue proof')
                conversation = dict(re.findall(r'(\w+)=(\d+)', conversations[0]))
                rounds = int(conversation.get('rounds', 0))
                dialogue_rounds.append(rounds)
                submitted_votes = int(conversation.get('votes', 0))
                expected_results = 0 if player_id == 1 else submitted_votes + 2 * int(player_id == dialogue)
                for name, value in {'players': 4, 'proposer': dialogue, 'native_ui': 1,
                                    'intro_name': 1, 'reply_name': 1, 'conversations': 2, 'targeted_results': expected_results,
                                    'native_resolver': int(player_id == 1), 'competitive_all_four': int(player_id == 1)}.items():
                    if conversation.get(name) != str(value):
                        raise RuntimeError(f'player {player_id} native dialogue diverged at {name}: {conversation}')
                votes = re.findall(rf'NATIVE_ROSTER_DIALOGUE_VOTE player={player_id}\b[^\n]*', text)
                if rounds < 2 or len(votes) != submitted_votes or not re.search(rf'NATIVE_ROSTER_DIALOGUE_UI player={player_id}\b[^\n]*native_window=1', text):
                    raise RuntimeError(f'player {player_id} omitted native UI rounds and authenticated votes')
                receipts = re.findall(rf'NATIVE_ROSTER_DIALOGUE_RESULT player={player_id}\b[^\n]*', text)
                if len(receipts) != expected_results or any('accepted=1' not in receipt for receipt in receipts):
                    raise RuntimeError(f'player {player_id} omitted targeted native dialogue command receipts')
                if player_id == 1:
                    if len(re.findall(rf'NATIVE_ROSTER_DIALOGUE_TALK player={dialogue}\b[^\n]*accepted=1[^\n]*authenticated_command=1', text)) != 2:
                        raise RuntimeError('native dialogue did not originate from the configured authenticated guest')
                    decisions = re.findall(r'NATIVE_ROSTER_DIALOGUE_DECISION[^\n]*', text)
                    commands = [dict(re.findall(r'(\w+)=(\d+)', command))
                                for command in re.findall(r'NATIVE_ROSTER_DIALOGUE_COMMAND[^\n]*', text)]
                    if (len(decisions) != rounds or int(result.get('scripts', 0)) == 0
                            or sum('continuation=0' in decision for decision in decisions) < 2
                            or sum('continuation=1' in decision for decision in decisions) != 1):
                        raise RuntimeError('host omitted actual installed NPC resolver and script execution')
                    for decision in decisions:
                        state = dict(re.findall(r'(\w+)=(\d+)', decision))
                        ballots = [command for command in commands if command['revision'] == state['revision']]
                        continuation = state.get('continuation') == '1'
                        expected_voters = {1, 2, 3} if continuation else {1, 2, 3, 4}
                        if (state.get('voters') != '4' or state.get('split_tie') != str(int(not continuation))
                                or state.get('native_stats') != '1' or state.get('valid') != '1'
                                or len(ballots) != len(expected_voters) or {int(command['player']) for command in ballots} != expected_voters
                                or any(command.get('accepted') != '1' for command in ballots)
                                or sum(command['vote'] == state['selected'] for command in ballots) != (3 if continuation else 2)):
                            raise RuntimeError(f'native four-player resolver omitted or misattributed a ballot: {decision}, {ballots}')
            if loot and player_id == 1:
                allocations = re.findall(r'NATIVE_ROSTER_LOOT_PASS[^\n]*', text)
                if len(allocations) != 1:
                    raise RuntimeError('host omitted bounded native loot executor proof')
                allocation = dict(re.findall(r'(\w+)=(\d+)', allocations[0]))
                for name, value in {'players': 4, 'actor': 4, 'caps7': 1, 'caps1': 1,
                                    'deposit_preserves_cursor': 1, 'item_rotations': 2,
                                    'restored': 1, 'authenticated_stream': 0}.items():
                    if allocation.get(name) != str(value):
                        raise RuntimeError(f'native loot fixture diverged at {name}: {allocation}')
            if reconnect and player_id == 1:
                if not re.search(rf'MULTIPLAYER_ROSTER_RECONNECTED player={players}\b', text):
                    raise RuntimeError('host did not authenticate the disconnected roster member')
            if reconnect and player_id == players:
                recoveries = re.findall(rf'NATIVE_ROSTER_RECONNECT_PASS player={players}\b[^\n]*', text)
                if not recoveries:
                    raise RuntimeError('disconnected player omitted native recovery proof')
                recovery = dict(re.findall(r'(\w+)=(\d+)', recoveries[-1]))
                for invariant in ('actor_identity', 'credential', 'pinned_host', 'recovery'):
                    if recovery.get(invariant) != '1':
                        raise RuntimeError(f'reconnected player lacks {invariant} proof')
            if player_id == 1 and travel:
                arrivals = re.findall(r'NATIVE_ROSTER_WORLD_PASS stage=map-travel[^\n]*', text)
                if len(arrivals) != (2 if roundtrip else 1):
                    raise RuntimeError('host omitted native roster travel proof')
                invariants = ('native_load', 'actor_ids_preserved', 'inventory_preserved',
                              'remote_timers_preserved', 'obj_dude_identity', 'native_ids_unique',
                              'nested_script_owner_preserved', 'nested_script_locals_preserved',
                              'nested_timer_exit_applied',
                              'real_item_script_program' if real_item_script else 'synthetic_script_metadata')
                for proof in arrivals:
                    arrival = dict(re.findall(r'(\w+)=(\d+)', proof))
                    for invariant in invariants:
                        if arrival.get(invariant) != '1':
                            raise RuntimeError(f'host travel lacks {invariant} proof')
                if roundtrip:
                    returns = re.findall(r'NATIVE_ROSTER_WORLD_PASS stage=map-roundtrip[^\n]*', text)
                    if len(returns) != 1:
                        raise RuntimeError('host omitted saved-map return proof')
                    returned = dict(re.findall(r'(\w+)=(\d+)', returns[0]))
                    origin = native.get('map')
                    destination = '13' if origin == '12' else '12'
                    if origin is None:
                        raise RuntimeError('host omitted its initial native map')
                    expected = dict.fromkeys(invariants + ('native_actor_scripts_bound',), '1')
                    expected.update(players=str(players), local='1', origin=origin, destination=destination, map=origin, legs='2')
                    if any(returned.get(key) != value for key, value in expected.items()):
                        raise RuntimeError(f'host saved-map return changed carried state: {returned}')
                    if [dict(re.findall(r'(\w+)=(\d+)', proof)).get('map') for proof in arrivals] != [destination, origin]:
                        raise RuntimeError('host did not visit both native roundtrip maps in order')
        if len(set(digests)) != 1 or seen_players != set(range(1, players + 1)):
            raise RuntimeError(f'native roster identities or digests did not converge: {seen_players}, {digests}')
        if dialogue and len(set(dialogue_rounds)) != 1:
            raise RuntimeError(f'native dialogue round counts did not converge: {dialogue_rounds}')
        print(f'NATIVE_MULTIPLAYER_ROSTER_PASS players={players} tls_processes={len(processes)} '
              f'travel={int(travel)} roundtrip={int(roundtrip)} reconnect={int(reconnect)} combat={int(combat)} rest={int(rest)} story={int(story)} trade={int(trade)} rewards={int(rewards)} encounter={int(encounter)} companions={int(companions)} dialogue={dialogue} loot={int(loot)} digest={digests[0]} guest_rules=0 root={root}', flush=True)
    finally:
        for _, _, process in processes:
            if process.poll() is None:
                try:
                    os.killpg(process.pid, signal.SIGTERM)
                except ProcessLookupError:
                    continue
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
    parser.add_argument('--port', type=int, default=64600)
    parser.add_argument('--travel', action='store_true')
    parser.add_argument('--roundtrip', action='store_true', help='Revisit the initial native map after one outbound journey, checking carried state on both legs; implies --travel.')
    parser.add_argument('--reconnect', action='store_true')
    parser.add_argument('--combat', action='store_true')
    parser.add_argument('--rest', action='store_true')
    parser.add_argument('--trade', action='store_true', help='Trade partial stacks and caps between players 3 and 4, rejecting foreign observer commands.')
    parser.add_argument('--rewards', action='store_true', help='Publish native party XP awards, level all four characters, and reject guest awards.')
    parser.add_argument('--encounter', action='store_true', help='Run a bounded real native encounter with one authenticated attack and end turn from each of four players.')
    parser.add_argument('--companions', action='store_true', help='Apply first native companion membership on all four processes after restoring an empty native party.')
    parser.add_argument('--loot', action='store_true', help='Run a bounded host native loot executor fixture for player 4, restoring its temporary resources before publication.')
    parser.add_argument('--dialogue', type=int, choices=(3, 4), default=0, help='Run installed Ian dialogue initiated by guest 3 or 4, with four native windows, four tied ballots for each competitive choice and native majority for singleton continuations.')
    parser.add_argument('--story', action='store_true', help='Run one real movie inside a held resolver scope and reconnect the last player before its completion ACK.')
    parser.add_argument('--keep-profiles', action='store_true', help='Keep generated game copies after a successful run; failures are always retained.')
    args = parser.parse_args()
    if (args.trade or args.rewards or args.encounter or args.companions or args.dialogue or args.loot) and args.players != 4:
        parser.error('--trade, --rewards, --encounter, --companions, --dialogue and --loot require --players 4')
    if not 1024 <= args.port <= 65535:
        parser.error('port must be between 1024 and 65535')
    for name in ('master.dat', 'critter.dat', 'fallout.cfg', 'data'):
        if not data_path(args.data_root, name).exists():
            parser.error(f'missing installed game data: {args.data_root / name}')
    root = pathlib.Path(tempfile.mkdtemp(prefix='fallout-native-roster-', dir='/var/tmp'))
    print(root, flush=True)
    pinned = root / 'fallout-ce-fixture'
    shutil.copy2(args.binary.resolve(), pinned)
    run_fixture(pinned, args.data_root.resolve(), args.players, args.port, args.travel, root, args.reconnect, args.combat, args.rest, args.story, args.trade, args.rewards, args.encounter, args.companions, args.dialogue, args.loot, args.roundtrip)
    if not args.keep_profiles:
        shutil.rmtree(root)
        print(f'NATIVE_ROSTER_PROFILES_REMOVED root={root}', flush=True)


if __name__ == '__main__':
    main()

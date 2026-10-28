# Four-player development

Work started October 12, 2026 on `multiplayer-four-player`, based on
`multiplayer-plan` at `fdea936`. The remote was fetched before branching and
the multiplayer branch was already current. Development is isolated in
`/home/jwagner/Development/side_projects/fallout/sources/fallout1-ce-four-player`; the installed
game and saved two-player campaign have not been replaced.

The two-player checkpoint records passing native fixtures and compatibility
campaigns. Full ordinary story acceptance and its remaining release gates are
still open in the [completion review](completion-review-and-plan-2026-10-01.md).

## Native sessions

The branch supports two, three, or four total players, including the host.
Two remains the default. Every process must select the same count with
`--multiplayer-players=3` or `--multiplayer-players=4`; count mismatches fail
compatibility checking. Native host/join dialogs also select the total count.
The lobby displays each character slot and waits for every expected player to
be ready before the host starts. See [hosting instructions](hosting-and-limitations.md).

Gameplay wire version is **48**, previously 47. Peers from the two-player
checkpoint have a different compatibility manifest and are rejected before
play. Snapshot version is **28** and carries native door identity for visited-map
reconciliation, along with authoritative actor names and builds. Sidecar version
**8** is unchanged and already supports repeated player records and native
object blobs. Older snapshot peers fail compatibility checking before play. The
roster pre-game protocol has version **1**, with its own compatibility tag and
configured count.

## Implemented boundaries

- `HostRosterBootstrap` admits IDs 2–4 through one TLS listener. Each slot has a
  separate credential and bounded handshake; failed admissions do not consume
  slots. Guests authenticate the same host certificate fingerprint. Reconnect
  requires the original session, reserved slot, token and pinned host identity.
  A live slot cannot be replaced. TLS verifies the server, not guest certificates.
- `RosterNetworkLobby` distributes canonical character sheets and attributed
  chat, with bounded work and storage. Starting hands each authenticated stream
  and its sequence counters to the gameplay lobby. Queued pre-game chat is
  handled during this handoff. A pre-game member failure still fails that lobby.
- Gameplay uses one host command executor and ordered event journal, with
  per-player command results, streams, pending intents, acknowledgements,
  recovery requests and failure state. Other clients continue when one drops.
  Published boundaries and story/ending revisions constrain acknowledgements.
  Reconnected peers receive a state checkpoint even when their event cursor is
  current; story/ending recovery cannot skip its state.
  Replacement streams must receive their own story/ending checkpoint before
  acknowledging it. Retained guest story completion waits for recovery, and
  duplicate acknowledgements from the preceding presentation remain harmless
  when the host advances to the next revision.
- The native world binds every human actor to its canonical player/entity ID.
  The host remains the canonical story actor; each process presents its assigned
  local actor through `obj_dude`. Human actors are excluded from AI party turns.
  Shared map loading preserves every remote build, inventory, critter state and
  native timer. Elevator events contain a complete ordered placement roster;
  malformed or mismatched rosters are rejected before map changes.
- Native save capture stores every remote actor, character build, ownership
  record and credential. Capture registers newly added inventory before writing
  ownership. Load validates the complete configured roster and native blob
  forest before changing the game. A bounded detached parser cleans all partial
  failures without binding scripts, queue entries or world objects. Validated
  trees are adopted under stable player/entity IDs.
- The native ID allocator now returns the candidate it actually checked and
  scans nested inventories. Loaded timers ignore anonymous cursor/light objects
  until their saved remote actor is adopted. Restore can relocate a proven
  unsaved UI helper; real map, inventory, script and queue conflicts still fail
  preflight. Saves with duplicate real native identities remain rejected.
  A proven unsaved map-script helper can also move to a new ID after its exact
  script owner, type, art and ID binding are checked; its `scr_oid` moves with it.
  Cursor teardown now clears removal protection instead of its save exclusion,
  so old cursors are erased. Anonymous UI helpers are excluded from world
  registration even when their displayed art resembles a game object.
- Shared map loading reconciles native IDs across the complete carried and
  destination object forests, including nested inventories and NPC items.
  Reassigned IDs retain network identity, ownership, timer pointers and script
  owner bindings. Validation bounds inventory depth and rejects ambiguous
  script bindings before applying a relocation plan.
  A read-only inventory preflight runs before detaching native queue entries or
  running their map-exit callbacks, so a later invalid actor cannot leave an
  earlier knocked-out actor partially woken after a rejected transition.
- Save entry points reject ambiguous identities before changing the slot,
  cursor, thumbnail, backup state, native objects or queue. Native object
  serialization restores a live attacker's pointer even when an individual
  record write fails. Detached validation preserves valid dormant lighting
  above the active renderer's light-level limit.
- Restored human actors update their retained native player script's object ID.
  Saved inventory scripts must already agree with their object's native ID;
  inconsistent records are rejected before adopting any remote trees.
- Midnight radiation processing covers the full canonical human roster. Native
  companion membership retains each process's own player in party slot zero,
  including replicas three and four, without converting humans to NPC IDs.
- Timer dispatch stops between native callbacks when the shared party is
  defeated. A lethal guest drug effect cannot consume the next player's queued
  poison effect, and another dispatcher call preserves the pending event.
- Runtime liveness, local feedback, combat ownership, giving/trading and journal
  output use the assigned local player and full roster. Journal `players` and
  `local_player_id` remove the guest-2 assumption while retaining legacy fields.
- If a guest controlling approved world-map travel disconnects, the host takes
  over the route even while other guests remain connected. Losing an observer
  leaves the current controller in charge.

## Verification

The enabled Linux build has **21 CTest gates**; the disabled configuration passes
**8**. These include actual TLS admission, character roster exchange and gameplay
streams, command attribution and replay, per-peer failure/recovery, spoofed and
unpublished acknowledgements, bounded story completion, exact save roster
validation and detached-object failure cleanup. The detached parser and TLS
bootstrap/gameplay suites also pass AddressSanitizer and UndefinedBehaviorSanitizer
checks. The October 22 continuation passes the 16 existing gates with ASan/UBSan,
including the native map-exit, world-map disconnect and shared-rest probes.
The additional Python relay gate checks real socket behavior. All 23 Python tool tests pass. Invalid or duplicate player counts and
multiplayer flags in the disabled build fail explicitly.

The TLS roster suite also overlaps recovery for players two and three, then
players three and four, while the other guest submits gameplay. Different
cursors, reversed checkpoint delivery and delayed acknowledgements remain
independent, and every stream returns to the same authoritative boundary.

The October 23 TLS pressure checks stop polling player two, then player four,
while both other guests keep receiving complete checkpoints and authenticated
command results. After 354 checkpoints of 102,640 bytes, only the stalled
stream reaches its outbound limit and closes. Pinned reconnect restores that
slot from a complete four-actor checkpoint, and all streams acknowledge the
next event independently. Both cases pass five repeated runs. This covers real
socket backpressure and targeted recovery; it does not simulate native map
loading or a guest that keeps polling while its game stops applying events.

Before the startup fix, ordinary four-player input runs let player three or
four watch the full intro while the other three entered and moved. After roughly 111 seconds, the
late guest applies its queued checkpoint, preserves its actor identities,
session, reconnect credential and certificate pin, and resumes native mouse
movement. The player-three run also checks native HP/AP, unchanged starting
inventories and distinct inventory entity IDs. Guest scripts, attacks and RNG
stay zero during live simulation after entry; these counters exclude movie
playback and initial native map loading. The opt-in journal probe records
queue counts and credential-continuity booleans, without exposing credentials.

An ordinary early-combat check found that player three's first sixty-second
turn expired while that connected player's intro was still running, about 47
seconds before native world entry. Initial three- and four-player entry now
holds the host simulation until every current authenticated stream has applied
its first complete checkpoint. Checkpoint publication must succeed before its
ACK establishes readiness. The initial event-zero checkpoint is acknowledged
explicitly. Replacement streams reset their own readiness while retaining
monotonic event cursors, and later gameplay reconnects do not rearm the gate.

The host displays the waiting player IDs and an Escape cancellation option.
Checkpoint, recovery, chat and rejected-command traffic continue during the
bounded wait. Native actor actions, scripts, timers and combat progression stay
held. A strict snapshot blocked by a map-entry animation may drain only that
setup animation for at most ten seconds; capacity, quit and defeat guards keep
their stop behavior. A canceled startup publishes the existing Ending state
when a complete checkpoint is available, disconnects the old lobby and skips
recovery autosave. If setup cannot produce a valid checkpoint, the host closes
the session without publishing a weaker state.

`tools/test_native_multiplayer_delayed_entry.py BINARY CLEAN_DATA_ROOT
--late-player 3 --busy-animation --early-combat --full-turn` passes with a
111-second natural intro. The world stays unchanged during the wait, premature
host and guest commands are rejected, and commands succeed after release.
The late player's first native turn lasts 59,985 ms after its UI is ready.
All four native actors, HP/AP, positions and starting inventories converge;
credentials and certificate pins stay intact and live guest rule counters
remain zero. `--cancel-retry` also passes: an intro guest and already-entered
guests disconnect, no save bytes change, the old listener closes, and the same
four processes use the ordinary menus to create a fresh session and roster.
`--early-busy-cancel` covers Escape before the first stable checkpoint: the
host remembers cancellation, finishes only the existing bounded setup drain,
then publishes strict Ending without releasing gameplay. All intro guests
exit, saves remain unchanged, and the same processes can start a fresh game.
The earlier immediate-return path could not capture Ending while an actor was
still busy; the native negative control reproduces that failure.
`--expect-readiness-gap` retains the historical counterfactual mode. Assetless
TLS controls cover independent initial ACKs and stream replacement; clock
controls preserve restored combat and dialogue controller deadlines. These
controller checks do not claim persistence of native saves during combat.

The registered map-exit conservation probe compiles the actual native world
bridge against the current game objects. Rejected three- and four-player
transitions preserve actor bytes, queue records and native registry/context
without reaching map I/O. A valid-inventory control still executes the native
wake callback and reaches one stubbed map read; real map travel is covered by
the separate multi-process fixture. The probe cleans its temporary compiler
outputs and supports Makefile and Ninja builds.
Compiler budgets accommodate instrumented builds, and timed-out commands
terminate their complete process group before temporary files are removed.

A manual 640×480 review confirms that the ordinary lobby's four player rows,
readiness labels and controls fit without overlap. This checks layout, not a
complete manual character-selection and start sequence.

The world-map disconnect probe runs actual runtime ingress and the native world
executor with four loopback peers. It checks controller-three and controller-four
loss, observer loss, preserved route/proposer/actor state and exactly one host
takeover event. The host can then change or close the route; the former controller
cannot. It stops before the next simulation tick and does not exercise the map UI.

The timer regression runs actual shared rest, queue dispatch, drug damage,
poison and radiation callbacks. Lethal effects on each human stop at the same
boundary and preserve later effects. Controls cover reentry, an already defeated
party, a zero-returning death callback, a living guest, NPC death and inactive
single-player dispatch. Separate player-three and player-four radiation penalties
retain independent owners and seven-day recovery events. Death art and drawing
are replaced so this probe can run without installed game assets.

Native tests use isolated profiles, installed data and separate Xvfb processes.
Drivers pin the host fingerprint, compare every final peer digest, and require
zero live guest script, attack and RNG execution. Three- and four-player startup
and four-player travel/reconnect pass. The travel fixture carries all remote
inventories and exact timer deadlines from map 35 to map 12. Reconnect drops
player 4 with a pending command and checks the original token, host pin and actor
identity on recovery.

The opt-in `--roundtrip` fixture revisits the saved origin map on the authority,
checking the same human forest, carried script/local variables and timer
deadlines on both legs. Three- and four-player map 35→12→35 controls pass.
Four-player real-STIMPACK, reconnect, rest and combat also pass together, using
map 26→12→26 because that rest fixture starts on map 26. Replicas consume the
final checkpoint; this does not prove each replica loads the intermediate map.

The separate `test_native_multiplayer_roster_worldmap.py` driver checks actual
native visits on every replica. Each leg collects authenticated world-map
consent from every player, holds Exploration at every partial approval, and
uses the chosen controller's route plus native travel steps. The fixture
selects the arrival maps directly. Every process loads the destination and
saved origin, preserves canonical actor identity and inventory, validates native
IDs/script bindings, and matches the authority digest on both maps. Background
critter/time ticking is held at the measurement barriers; native map entry and
exit still run. Host-led four-player and guest-led three/four-player cases pass,
including authenticated reconnect before departure. Optional `--takeover` drops
the guest controller after route acceptance: the host remains Ready with the
healthy peers, takes native control, and the guest reconnects across the map
change. Native player-three and player-four drop cases pass. This does not
exercise the world-map GUI or replace long ordinary travel acceptance.

```sh
python3 tools/test_native_multiplayer_roster_worldmap.py \
  build-four-player/fallout-ce /path/to/isolated-fallout-data \
  --players 4 --proposer 4 --takeover
```

Three- and four-player rest fixtures send actual approvals through every
authenticated player stream. Every partial approval leaves the clock unchanged;
unanimous approval runs the host's native ten-minute queue/rest advancement.
The fixture isolates background critter ticks during consent, which its marker
reports explicitly. All replicas converge and execute zero live rules.

Four-player disk save/load passes across fresh TLS sessions. Players 2, 3 and 4
retain their complete inventory fingerprints, builds, HP, poison, radiation and
exact timer deadlines. Native SAVE.DAT and sidecar hashes are checked, and loading
leaves published sidecar bytes unchanged. Fresh two-player disk/reconnect
recovery also passes after the allocator correction.

Multiplayer recovery availability and direct slot loading now restore a pending
publication before checking its native header or sidecar. Previously a missing
or truncated `SAVE.DAT` prevented those entrypoints from reaching rollback.
The native entrypoint regression covers eight healthy, interrupted, blocked and
malformed-record controls, including retry with retained backups. Its deliberate
four-byte header checks ordering and rejection without loading a game. Separate
four-player runs revisit the origin map, save actual STIMPACK scripts and load
through missing and truncated native headers in fresh processes. The driver
simulates the interrupted publication from a complete backup set; it does not
kill a writer or test power-loss durability. It verifies every prior native map,
header and sidecar byte after recovery, then rejects corrupted script ownership.

A separate four-player acceptance interrupted the actual second native save.
A private stdio interceptor stopped only the isolated host executable after its
real `fopen` truncated `SAVE.DAT` to zero bytes. The external watcher checked
`SIGSTOP`, the published rollback record and exact writer-created backups before
sending `SIGKILL` to that PID. A fresh uninstrumented four-player load restored
every prior native file and sidecar byte, player state, actor/token identities
and real STIMPACK script bindings. All guest rule counters stayed zero. This
checks abrupt process termination, not power-loss durability. The permanent
driver's `--interrupt-load` controls still simulate the interrupted files.

Fresh three- and four-player travel/save/load waves now retain an actual installed
STIMPACK program on a nested guest item. They check the loaded program, exact
local variables, script owner and native object ID, plus every restored human's
native script binding. A controlled copy of the slot with a corrupted item script
object ID is rejected at preflight; the driver restores the original bytes in a
`finally` block. This validates script storage and binding, not a complete quest
item interaction or every stock item script.

The four-player combat fixture uses the actual native actors and AP executor,
with distinct Agility/Quick Pockets contexts, idempotent inventory opening,
native facing, foreign-turn rejection and end-turn progression through all four
players. It restores the full native state afterwards. This is a bounded executor
fixture, not acceptance of a complete interactive encounter.

Before taking its restoration baseline, the combat fixture now waits up to five
seconds for a checkpoint blocked by `BusyObject`, allowing native animations to
finish. Other capture errors still fail immediately. The focused combined
roundtrip run passes; it needed no retry, so this run did not force the busy path.

The opt-in native encounter fixture enters the real combat loop with an installed
NPC and all four humans. Distinct Agility values produce AP 7/8/8/9 and remaining
AP 4/5/5/6 after one authenticated attack per player. It observes a real NPC turn,
targeted guest results and replicated attack owners. The NPC has padded health
and the fixture explicitly exits combat, so this remains bounded native encounter
coverage. The combined fixture also covers trade between players three and four,
unanimous rest, party XP and level-up context, authenticated reconnect and movies.

Native companion membership is checked with installed Ian: host and replicas
execute the real membership path, every process retains its own party leader,
human object/script IDs survive, and guests execute no scripts, attacks or RNG.
This does not replace dialogue-based companion recruitment acceptance.

Native dialogue runs with either player three or player four initiating two
actual Ian conversations. Every process opens the native dialogue window and
observes that guest's name in the introduction and subsequent greeting. Five
competitive rounds collect all four authenticated ballots in 2–2 splits and
resolve using native character stats. A single-option continuation uses the
normal three-vote majority. Targeted results, round counts and final digests
agree; guests execute no rules.

The bounded native loot fixture uses player four's acting context and the real
host command processor. Seven corpse caps split 2/2/2/1, the next cap goes to
player four, and eight native items complete two ownership rotations across all
four players. A deposit preserves nonzero distribution cursors. Cleanup restores
the initial snapshot digest. These commands bypass authenticated guest streams;
the surrounding four-process run checks final convergence, rather than loot UI
or per-transfer replica delivery.

Four independent native processes also pass one real movie, player-4
authenticated reconnect before its completion acknowledgement, the four-player
story barrier and the final Ending handshake. The fixture holds the native
resolver through a scoped test guard; it does not execute an attack script.
The two-player story regression passes its two movies, settlement slides,
departure/credits, reconnect and terminal acknowledgement.

Reproduce native fixtures with:

```sh
python3 tools/test_native_multiplayer_roster.py \
  build-four-player/fallout-ce /path/to/isolated-fallout-data \
  --players 4 --travel --reconnect --combat --encounter --companions \
  --rest --trade --rewards --dialogue 4 --loot --story
python3 tools/test_native_multiplayer_roster_save.py \
  build-four-player/fallout-ce /path/to/isolated-fallout-data \
  --players 4 --travel --real-item-script
python3 tools/test_native_multiplayer_roster_save.py \
  build-four-player/fallout-ce /path/to/isolated-fallout-data \
  --players 4 --roundtrip --real-item-script --interrupt-load missing
# Repeat with --interrupt-load truncated for the other native-header control.
FALLOUT_NATIVE_ROSTER_REAL_ITEM_SCRIPT=1 \
  python3 tools/test_native_multiplayer_roster.py \
  build-four-player/fallout-ce /path/to/isolated-fallout-data \
  --players 4 --roundtrip --reconnect --rest --combat
PYTHONPATH=tools python3 -m unittest discover -s tools/tests
ctest --test-dir build-four-player --output-on-failure
```

The isolated data directory supplies `master.dat`, `critter.dat`, `fallout.cfg`
and a lower-case `data/` tree. Disable TTS in its configuration, use empty test
save directories and copy game data before running; do not point a fixture at
an installed campaign profile. Each driver creates further isolated profiles
and prints their paths. Successful runs remove those generated copies by default;
use `--keep-profiles` to retain them. Failures and directories supplied with
`--load-profile-root` remain available. Remove resolved debugging artifacts after
recording concise commands, candidate hashes and results.

The October 22 expanded two-player matrix passed all 50 native process pairs
and its headless core gate, then passed again after the world-map and native
timer fixes. Further fixture-only changes receive targeted reruns. Reproduce the full matrix with
`FALLOUT_CAMPAIGN_FULL=1 bash tools/run_multiplayer_compatibility_campaign.sh`
and its binary, isolated data and output-directory arguments. This is fixture
coverage, not a full ordinary campaign run.

An isolated Linux/GCC 13.3.0 campaign passed 40 pairs before exposing a
world-map town smoke shutdown race, reproduced twice with fresh profiles.
The guest reached the correct native town, but the host closed before its
completion checks finished. World-map smoke now validates native arrival on
both peers and exchanges three role-authenticated completion messages while
polling, replacing the host's timed shutdown. Regular gameplay is unchanged.
The corrected remote candidate passed a fresh town case with matching digests
and zero guest scripts, attacks or RNG, then passed 27 of 50 pairs plus the core
gate before the user's wrap-up request stopped the run. The remaining 23 cases
were not run on that corrected remote candidate.

On October 23, the corrected source checkpoint `2a6c50d` completed all 50
native pairs and the core gate on the isolated GCC 13.3.0 Linux host. Both
town directions, queued world-map travel, reconnect combat and all rest
variants passed in 1,074 seconds. The game binary SHA-256 was
`a3c05e24b0053077d3e5e2516936aadfe3a99f3e5e249670c21bfb0f3980c3eb`.

The initial-readiness candidate also passes all 50 two-player native scenarios
and the core gate locally, including both town directions, combat reconnect
and every rest variant. Its SHA-256 is
`b3f76547a8f7d19ff582690d36af90b96f8cd5f41210ee0c2f74c3aff0c6f815`.
This candidate precedes the later host-command sequence and early-cancellation
follow-ups, which receive their own native controls.

The snapshot-27 identity fix at `c20c7bc` and the host-input sequence fix at
`8e9c1cf` each pass the complete 50-scenario two-player native matrix and its core
gate. The latter also passes all 20 enabled CTest checks. All 23 Python tool tests
pass. The identity revision's separate multiplayer-disabled build passes all
eight checks; subsequent changes here affect the enabled multiplayer runtime.

The final combat-entry revision `ffd7644` also passes all 50 two-player native
compatibility scenarios and the core gate. Both processes exit successfully in
every scenario, including combat reconnect, both town directions, queued travel
and every rest variant. The tested local binary SHA-256 is
`ee487cd56fc18e98419428014e9be93ff6c880e359ed34c356aa423909baf478`.
This compatibility matrix complements the four-player native and cross-host
checks below; ordinary four-player campaign completion remains open. Temporary
profiles and logs are removed after recording the result here.

The October 23 startup follow-up passes all 20 enabled CTest checks and all
eight multiplayer-disabled build checks. The animation guard test compiles the
actual runtime, world and animation functions; ordinary hold, explicit setup
drain, quit, defeat and capacity controls all pass.

The final October 22 build passes all 17 CTest checks and all 23 Python tool
checks. Targeted host-led town, guest-led town and queued world-map travel
checks also pass with matching native digests.

The cross-host wrapper runs three local processes and player four on a second
Linux machine, using native TLS through a private SSH reverse tunnel. Both
machines build the same source checkpoint, using GCC 15 locally and GCC 13
remotely. Startup, travel and authenticated reconnect pass, as does a combined
wave with rest, trade, rewards, combat, companions, native dialogue and loot.
All four digests agree and guest rule counters remain zero. Movies are omitted
from this distributed fixture. This checks a second native build and machine;
it is not a prolonged session over an unreliable network.

`tools/test_native_multiplayer_crosshost.py --help` lists the isolated remote
binary, data and scratch paths it requires. Build and copy clean patch data
there first, using matching read-only game archives. The wrapper closes its
tunnel and removes successful local and remote game copies by default.

A readiness-enabled delayed run exposed a smoke-coordinator race: early guests
queued their one-shot facing commands before the last guest applied its first
checkpoint, so the new host gate correctly rejected them. Roster smoke guests
now wait for the authenticated host's existing all-ready message before their
setup and facing commands. Ordinary command rejection stays active. A slower
last guest passes the complete four-player combined wave through a local
150-ms-per-direction relay, including both map legs, reconnect, combat, rest,
trade, rewards, encounter, companions, native dialogue and loot. All native
digests agree and guest rule counters remain zero.

Its optional `--relay` mode adds at least 50 ms delay in each direction,
fragments writes to at most 4096 bytes and spaces them by at least 1 ms.
The basic and combined cross-host waves pass under those conditions, including
authenticated reconnect and remote-player dialogue. Byte accounting identifies
queued encrypted bytes discarded on the deliberately abandoned first stream;
the replacement stream completes the fixture.

The final startup follow-up `6e42b717` also passes both real cross-host waves
through that relay: travel/reconnect and the combined non-story wave. The latter
includes rest, trade, rewards, a real encounter, companions, guest-4 dialogue,
combat and loot. Both explicitly release the initial readiness gate, reach one
four-peer digest and keep guest rule counters at zero. Local SHA-256 is
`384364d148fba30489227c1223c50cf57075f003db16b6d4411c5f3c48ef0328`;
the exact source built with remote GCC 13 produces
`c9b39558462468c855479c309ebd4fd3ad7c850e48968b5b27b0d73a4070921a`.
Successful and classified failed profiles, tunnels and today's isolated remote
build setup were removed after the waves completed.

Revision `8e9c1cf` also passes the combined four-player cross-host wave with
matching local and GCC 13 remote builds. The remote process is authenticated as
player 4 before its reconnect. Travel, rest, trade, rewards, encounter, companions,
guest-4 dialogue, combat and loot converge at digest `590183459313836962`, with
zero guest rules. The relay retains its 50 ms delay and 4096-byte fragment bounds.
The intentional reconnect produces one EPIPE and discards 29,087 queued encrypted
bytes; all active sockets, buffered bytes and worker threads reach zero afterward.
The owned remote build tree, isolated profiles and tunnels are removed.

Three real socket controls cover
byte conservation, bounded queues/backpressure, half-close, forced reset,
subsequent reconnect and complete worker/socket cleanup.

A subsequent movie/reconnect run exposed duplicate results on a replacement
stream. Retiring a peer now removes only that peer's unexecuted queued commands.
Native commands already executing retain their origin stream generation: their
effects still enter the shared journal once, while the new stream receives its
results through ordered replay of its retained intents. Held rest requests use
the same retirement rule. The guest continues to reject unsolicited or
out-of-order command results.

Real TLS regressions cover a queued command beside a healthy peer's queued
command, an in-flight completion, and an in-flight second command whose first
result was lost. The old behavior reproduces the fatal duplicate or ordering
failure; the fix preserves both healthy streams and exactly one effect per
command. Revision `db9f0fc` passes all 20 CTest gates, mixed-preset native
save/load/chat and second-slot inspection, and five movie/reconnect runs:
one three-player session and four four-player sessions. Every native run reaches
Ending with matching peer digests and zero guest rules.

The final combat-entry revision `ffd7644` passes all 21 enabled CTest gates and
a separate full multiplayer-disabled build with eight passing checks. Its exact
source also builds with remote GCC 13 and passes the promoted TLS reconnect
regressions and all 13 native combat-entry guards there. The combined four-player
cross-host relay wave converges at digest `17189346879046363628`, with zero guest
rules, including actual remote-player-4 reconnect. The intentional reconnect
produces one EPIPE and discards 33,491 queued encrypted bytes; transport buffers,
sockets and workers drain completely. The remote fixture covers the non-story
features; local native story/reconnect coverage is recorded above. All owned
remote build/profile trees and tunnels are removed.

## Ordinary native UI acceptance, October 23

`tools/test_native_multiplayer_interactive_roster.py BINARY CLEAN_DATA_ROOT
--trade --chat --movement` launches four ordinary sessions without a smoke flag
or host gameplay setup helper. It enters New Game and Take Character through
native key input, completes the real character lobby, and starts the normal
V13 entrance map. The driver maps process directories to their authenticated
player IDs rather than assuming concurrent admissions preserve launch order.

At 640×480, player 3 starts a trade with player 4 through the public command;
both enter real `O` offer prompts using typed text and confirm with `C`.
Partial starting stimpak stacks transfer only after both confirmations,
conserve the participants' eight items and the full roster's sixteen, and leave
players 1 and 2 unchanged. A full 64-character
message entered through player 4's native chat prompt reaches all four journals.
Mouse clicks also move each of the four actors, with matching replicated tiles.

Repeat `--trade-pair FIRST SECOND` with `--trade` to exercise several pairs in
one ordinary session. All six pairs pass in both initiating directions, twelve
trades without restarting. Each uses the real offer prompts and both native
confirmations; every trade conserves all sixteen starting stimpaks and leaves
the two observers' complete inventory records unchanged. The driver walks the
initiator into native adjacency when needed, then confirms that placement on
every peer. Native chat and mouse movement still pass after the full sequence.
For example, `--trade --trade-pair 1 4 --trade-pair 4 1 --chat --movement`
checks a host/guest pair with each side initiating.

This exposed a production prompt-size defect: the 94-character offer field
requested a window wider than 640 pixels, so `O` silently failed to open it.
GNW string prompts now fit the screen and scroll the visible input tail while
preserving their full input limits. The actual-function regression covers
64/94-character input, backspace, cancellation, clipped drawing, narrow screens,
and clean failure below the button layout's minimum width.
The same ten native controls pass with AddressSanitizer and UBSan enabled.

Optional `--combat` equips the four real starting pistols through public
commands and uses player 4's native `A` key to start combat. Each player fires
at an installed cave rat, spends one real round and five AP, then advances the
native turn with Space. All four journals agree on the resulting turn owner,
revision, and human HP/AP. This is a bounded native round without helper setup;
it does not claim encounter victory or completed campaign combat acceptance.
`--combat-start targeted` instead clicks player 4's real weapon HUD and an
installed rat, verifies that deferred initial shot consumes player 4's ammo,
then completes the other three attacks and all four native end-turn inputs.

`tools/test_native_multiplayer_interactive_save.py BINARY CLEAN_DATA_ROOT`
adds ordinary save/resume acceptance. After the real trade and mouse movement,
the host opens Escape, Save, selects slot one and types its description. The
driver independently checks the published native remote actors against the
journals, then restarts all four isolated processes. The host's main-menu Load
Game and the guests' New Game, Take Character and lobby paths resume the saved
canonical actors, HP/AP, placements and all four local inventories. Item network
IDs rebuild during native loading, so the comparison retains prototype, quantity,
equipment, ammo and canonical holder state. Published actor/build/token metadata
stays byte-identical; new-session credentials use the normal replacement-slot
policy. This checks journal-visible player state and saved native records.

`tools/test_native_multiplayer_ordinary_encounter.py BINARY CLEAN_DATA_ROOT`
selects the real Albert preset through the character arrows and approaches an
installed cave rat through public movement commands. Its native unarmed HUD
attack starts combat; all four players advance real turns, the living rat makes
a native attack, and starting-pistol shots kill it. The ordinary victory awards
the native 25-XP message and returns every peer to Exploration with matching
human HP/AP/tiles and the same dead NPC. Player 4 then opens that corpse through
the authenticated loot command, uses native Take All and Escape, and closes the
real loot window. The empty rat corpse leaves all four inventories unchanged.
The additive `loot_window_open` journal field observes the existing native UI;
it does not change gameplay. This proves one natural cave encounter and empty
corpse UI use, without forcing stats, RNG, AI execution or combat termination.
It does not claim the whole cave is cleared or that populated corpse transfers
were exercised in this ordinary encounter.
Optional `--require-npc-hit` passes ordinary player turns until the rat damages
a human before finishing the encounter. This passed with Albert's HP falling
from 28 to 25, followed by matching HP on every peer, natural victory and the
same guest-4 corpse UI check. Native damage rolls and AI remain unchanged.
`--require-npc-hit --frontline-player 4` selects Albert through each ordinary
character screen, approaches with canonical player 4, and uses that player's
native A key and authenticated opening punch. It passed after a real NPC hit
reduced player 4's HP, followed by matching human state and dead NPC on all four
peers, natural victory and the same native corpse UI check. The runner maps
physical processes to authenticated IDs before choosing the actor.
Adding `--use-starting-stimpak` to that guest-4 control consumes one real owned
starting stimpak after the fight through its authenticated self-use command.
It passed with player 4 healing from 26 to its original full 28 HP, exactly one
stimpak removed, players 1 through 3 retaining HP and complete local inventory
records, and matching human HP/AP/tiles on all four peers. The runner rejects
healing above the full-HP starting baseline. Damage, items and healing use the
ordinary native game rules.

The encounter runner's `--require-reload` option first unloads player 4's real
starting pistol through the native Inventory context menu. It requires
`xdotool` for a held mouse button inside the isolated Xvfb display. The unload
conserves all 84 starting rounds. During combat, player 4's authenticated reload
restores the pistol from 0 to 12 rounds, spends exactly 2 AP, preserves total
ammunition, and leaves the other three players' HP, AP, positions and inventory
unchanged. All four peers report the resulting AP. The option requires that
reload to occur before natural victory and corpse UI checks, and checks native
XP against the number of newly witnessed dead rats. The default control still
requires its original 25 XP encounter.

`tools/test_native_multiplayer_ordinary_loot.py BINARY CLEAN_DATA_ROOT` starts
another ordinary session and has player 4 approach the installed Bones item
container at tile 17488. The real loot window and native Take All transfer its
one Knife and one 10mm AP clip into player 4's own inventory with the correct
canonical holder. Players 1 through 3 retain their complete local inventory
records, and all four journals agree on human HP/AP/positions after approach.
The window closes normally; reopening and taking again leaves every inventory
unchanged. This is populated container coverage. All 20 installed entrance rats
have empty inventories, so it is not a claim about populated creature drops.
Both ordinary encounter controls and this container check pass with the initial
readiness barrier enabled. The shared ordinary driver waits for the public
ALL PLAYERS READY status before submitting gameplay actions.

The ordinary save driver also accepts `--stock-container`. Player 4 takes the
installed Bones knife and ammo through the native UI before saving. Both items
survive a fresh four-process Load Game and lobby resume with matching quantities,
canonical ownership and native ammo data. Independent inspection decodes the
known stock ammo prototype explicitly; unknown prototypes still fail closed.
Reopening Bones after loading and taking again changes no inventory or actor
state, so the emptied container persists without duplicating its contents.

The save driver also accepts `--mixed-presets`. Its real character screens
select Max Stone, Natalia, Albert and a second Natalia. This exposed a resume
bug: saved native actors and builds were correct, but replicas and runtime chat
labels kept the fresh lobby names. Snapshot version 27 added each saved name to
its canonical actor; native replica state, dialogue, chat and roster
labels use that authoritative identity. Names have a bounded, validated encoding
and contribute to the actor digest. Old snapshot versions fail compatibility
checking.

The mixed-preset run with `--stock-container` passes on all four peers. It checks
saved names and chat attribution, independent preset SPECIAL/age/gender values,
and the native male/female avatar FIDs. A second ordinary native save after
loading confirms all 35 base stats, actor IDs and complete remote native records,
including inventories, against the first slot. New session credentials rotate,
the first slot stays unchanged, Bones stays empty, and every character moves
afterward. The matching build passes all 20 enabled CTest gates and all 8 disabled
ones. Named snapshot round trips, malformed names, digest drift and actual TLS
recovery have separate regression controls.

`tools/test_native_multiplayer_host_reentry.py BINARY CLEAN_DATA_ROOT` covers
ordinary host input arriving while a native combat walk is still executing.
That walk pumps input before the command processor records its result. Previously,
a nested input consumed the next host command number and was rejected as stale;
every later host command then remained out of sequence, while guests could still
act. Host submission now rejects nested input before allocating a sequence and
holds that guard through result publication and checkpoint capture.

The old executable reproduces the failure with `--expect-sequence-gap`: a real
walk spends AP, the nested facing finishes before the walk returns, and three
subsequent legal host facing commands fail in the same turn. The fixed executable
passes the same control with all three later commands accepted and their rotations
replicated on all four peers. Both controls verify native movement/AP replication,
unchanged inventories, ordinary Space advancing the host turn and an independent
guest facing command. No stats, damage, animation state or command history are
modified by the fixture.

These checks compare ordinary actor positions, local inventory totals and
combat turns. They do not claim full-state digest convergence, guest rule-probe
coverage or completed campaign dialogue acceptance. Successful isolated profiles
are removed by default; failures and `--keep-profiles` runs remain available.

Targeted combat entry now ignores the AP remainder left in Exploration by the
previous battle. Native turn entry allocates the initiating actor's AP before
its deferred first shot. Range, ammunition, obstruction, dead-target and injury
checks still run before entry; actual combat attacks retain their normal AP
checks and costs. The new asset-free native guard gate executes the actual
combat validation and obstruction functions across 13 cases, including zero AP,
aimed costs and every retained guard. Restoring only the old AP condition makes
the control fail. The enabled build passes all 21 CTest gates.

`tools/test_native_multiplayer_targeted_reentry.py BINARY CLEAN_DATA_ROOT`
finishes an ordinary rat encounter and opens/closes its native corpse UI, then
moves canonical player 2 next to another live rat with 0 AP left from the fight.
The old binary's `--expect-rejection` control receives an authenticated
InvalidAction result without spending ammunition. The fixed binary accepts the
ordinary HUD attack, assigns the normal 6 AP turn, and spends 5 AP and exactly
one round on the deferred shot. All four peers report the remaining 1 AP. A
small pixel retry stops on the first real result, combat entry or ammo change;
the runner never changes AP, NPC state or RNG.

A subsequent ordinary playthrough selects four real Max Stone presets and
clears all 20 installed entrance rats through starting pistols, normal reloads,
native AI and public movement. All four players survive. Unlike the earlier
bounded cave run, this continuation advances the remaining human turns and
observes natural combat exit after the final rat. A native save after nine kills
passes independent disk inspection and a fresh four-process load with identical
names, human HP/AP/placements and complete local inventories. Further native
saves after eighteen kills and full clearance also pass inspection.

After clearance, all four native `Z` Pip-Boys open the alarm page. A ten-minute
proposal stays pending before the fourth approval; completing the native choices
advances every visible clock from 07:38 to 07:48 with unchanged human state and
inventories. Selecting Rest until healed through each native alarm page then
heals HP from `20,35,43,43` to `43,43,43,43`, advances the calendar by a day, and
preserves inventories, placements and AP. Rest requests wait until the host
leaves Pip-Boy before execution. An idle screensaver consumes its wake-up input;
wake it before selecting an alarm option.

The save driver helpers now respect the session's requested process timeout on
restart and accept a native slot number in `resume(session, slot_number)`, so a
long playthrough can resume a later checkpoint without changing game state.

The cleared, healed native slot five passes another fresh four-process load with
matching HP/AP/placements and inventories. Its loaded cave still opens the
normal rest alarm, confirming the clearance survives loading. The party then
walks to the real cave exit, gathers within the normal four-hex limit, and all
four approve the guest's native world-map proposal. Travel uses the normal map
UI and native encounter rolls. A dead-traveler encounter loads `DESERT1.MAP` on
every peer; all six installed mantises die in ordinary combat, native victory
awards 420 XP, and all players survive at HP `43,36,43,41`.

Player 4 opens the populated traveler's real corpse window and uses Take All.
The ordinary corpse-loot policy awards the Spear to player 1, a loaded pistol
to player 2, the 24-round JHP clip to player 3, and food to player 4. The 30 caps
split `8,8,7,7`. Reopening and taking again changes no inventory. Independent
inspection of native slot six checks the saved remote item records and loot
cursors `caps=2, items=0`. A fresh four-process load preserves every human's
HP/AP/placements and inventories; all six mantises remain dead, and another
Take All from the traveler duplicates nothing. The inspector explicitly decodes
the newly encountered Spear and Iguana-on-a-stick records; unknown prototypes
remain errors. Its six existing inspection regressions pass.

The subsequent [balance playthrough](four-player-balance-playthrough.md) recovered
the water chip and repaired the Necropolis pump. Player 2 delivered the only
chip to the Overseer, completed the report and accepted the mutant-lab mission.
The fixed handoff fallback is workspace-relative
`runtimes/Fallout-CE-Four-Player-Continuation/DATA/SAVEGAME/SLOT10`.

The latest verified checkpoint is
`runtimes/Fallout-CE-Four-Player-Continuation/checkpoints/2026-10-28-hub-supplies/DATA/SAVEGAME/SLOT04`.
All four are level 5 with 67 HP in safe Hub downtown, with 182 rounds, two
stimpaks, one rope and 88 caps. Harold's investigation and Cabbot's joining
quest are recorded; the Glow still needs radiation preparation. Independent
native inspection and a fresh four-client load reproduced the complete actors
and inventories before publication. The recovered-chip SLOT05 and all fixed
fallbacks remain unchanged. [Post-chip notes](four-player-post-chip-playthrough.md)
record the checkpoints, rewards, retained combat and balance measurements.

## Native world corrections and feedback

Commit `6148a34` reconciles replica doors by validated native identity when a
visited save differs from the installed map. Native open-door collision, light
and shot flags follow the authoritative state. Scripted scenery timers use
transient queue handles and causal dispatch ownership, preserving unrelated
callbacks and their future work during rejection. Native save sidecar version 8
remains compatible with snapshot wire version 28.

Canonical player numbers now appear in identity and chat feedback. Gathering
hints identify missing players, host travel proposals report outstanding votes,
and guests receive accurate generic waiting text. Idle fidgets preserve the
hint while automatic exit approval still waits for animation completion. A
native targeting tooltip identifies an intervening player without changing hit
chance, AP or RNG. It does not predict stray shots beyond the target or burst
spread.

All 28 configured test gates and the queue AddressSanitizer probe passed on the
integrated build. Native four-client UI checks covered the feedback, including
35 seconds of stationary fidgets and automatic exit deferral. The ordinary
campaign also completed the previously blocked visited-map return to Vault 13.
Generic scenery use still requires the working host path; it has no
authenticated guest command. Explicit guest Use displays "Ask P1 to use this
object." Native four-client checks confirmed that Look remains distinct and
host Use still opens the entry portal on every peer.

The independent save inspector explicitly recognizes stock Rope PID127's flags
and charges words. Its actual saved payload was `[0,0]`, followed by a 10mm
pistol record with no alignment or trailing-byte error. All seven inspector tests
pass. Unknown prototypes and malformed trees remain rejected.

## Remaining acceptance

The initial checkpoint's travel/save collision with scenery ID 1521 is fixed by
native ID reconciliation. Three- and four-player travel followed by disk save/load
now passes without widening transient-helper exceptions or disabling strict
script/identity checks.

Four-player ordinary campaign completion is still open. Continue from the Hub
with preparation for the Brotherhood ruins quest and the mutant-lab storyline.
Companion recruitment, later reward flows and unclassified content scripts
still need ordinary acceptance with all four players. Exercise further
rest and interrupted save/reconnect cases. Check every peer's digest and rule
counters across those boundaries. Balance conclusions still need mixed builds
and responsive human play, beyond the four Max Stone characters under serial
control used for this campaign.
Run extended sessions and save/reconnect interruption cases on supported
platforms before treating this branch as release-ready.

The [player-count audit](player-count-debt.md) records the original checkpoint's
debt; this document records the expansion's implementation and tested scope.

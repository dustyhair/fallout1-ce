# Four-player development

Work started October 12, 2026 on `multiplayer-four-player`, based on
`multiplayer-plan` at `fdea936`. The remote was fetched before branching and
the multiplayer branch was already current. Development is isolated in
`/home/jwagner/Development/side_projects/fallout1-ce-four-player`; the installed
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
play. Snapshot version **26** and sidecar version **8** are unchanged; v8 already
supports repeated player records and native object blobs. The roster pre-game
protocol has version **1**, with its own compatibility tag and configured count.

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
- Runtime liveness, local feedback, combat ownership, giving/trading and journal
  output use the assigned local player and full roster. Journal `players` and
  `local_player_id` remove the guest-2 assumption while retaining legacy fields.

## Verification

The enabled Debug build passes **10 CTest gates**; the disabled build passes
**4**. These include actual TLS admission, character roster exchange and gameplay
streams, command attribution and replay, per-peer failure/recovery, spoofed and
unpublished acknowledgements, bounded story completion, exact save roster
validation and detached-object failure cleanup. The detached parser and TLS
bootstrap/gameplay suites also pass AddressSanitizer and UndefinedBehaviorSanitizer
checks. All 17 Python tool tests pass. Invalid or duplicate player counts and
multiplayer flags in the disabled build fail explicitly.

Native tests use isolated profiles, installed data and separate Xvfb processes.
Drivers pin the host fingerprint, compare every final peer digest, and require
zero live guest script, attack and RNG execution. Three- and four-player startup
and four-player travel/reconnect pass. The travel fixture carries all remote
inventories and exact timer deadlines from map 35 to map 12. Reconnect drops
player 4 with a pending command and checks the original token, host pin and actor
identity on recovery.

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

The four-player combat fixture uses the actual native actors and AP executor,
with distinct Agility/Quick Pockets contexts, idempotent inventory opening,
native facing, foreign-turn rejection and end-turn progression through all four
players. It restores the full native state afterwards. This is a bounded executor
fixture, not acceptance of a complete interactive encounter.

Four independent native processes also pass one real movie, player-4
authenticated reconnect before its completion acknowledgement, the four-player
story barrier and the final Ending handshake. The fixture holds the native
resolver through a scoped test guard; it does not execute an attack script.
The two-player story regression passes its two movies, settlement slides,
departure/credits, reconnect and terminal acknowledgement.

Reproduce native fixtures with:

```sh
python3 tools/test_native_multiplayer_roster.py \
  /var/tmp/fallout-four-player-build/fallout-ce \
  /var/tmp/fallout-capacity-data-20261002 --players 4 --travel --reconnect --combat
python3 tools/test_native_multiplayer_roster_save.py \
  /var/tmp/fallout-four-player-build/fallout-ce \
  /var/tmp/fallout-capacity-data-20261002 --players 4
```

Build logs are `/var/tmp/fallout-four-player-hour-map-helper-build.log`,
`/var/tmp/fallout-four-player-hour-map-helper-ctest.log`, and their `-off-` equivalents.
Native artifact directories are printed by each driver and contain per-process
logs and isolated saves. The original standard two-player campaign passed all
18 native scenarios plus its core gate in
`/var/tmp/fallout-four-player-native-campaign/summary.tsv`.

The expanded two-player matrix passed in three batches: 17 standard scenarios,
the corrected fresh disk/reconnect recovery scenario, and 32 extended scenarios.
These used successive pinned candidate binaries. All 50 process pairs exited
zero; `/var/tmp/fallout-four-player-hour-campaign-summary.tsv` records each
binary SHA-256 and artifact directory. Fresh recovery was rerun on the final
candidate. This is fixture coverage, not a full ordinary campaign run.

Final native artifacts include four-player save/load at
`/var/tmp/fallout-native-roster-save-t87spg_z`, four-player movie/reconnect at
`/var/tmp/fallout-native-roster-4g2kvbz8`, and two-player story/reconnect at
`/tmp/fallout-native-story-s4mgh77m`.

## Remaining acceptance

**Known failure:** a three-player save made after map travel passes publication
checks but is rejected during restore because a saved native identity collides
with real scenery: ID 1521, PID `0x02000043`. Evidence is
`/var/tmp/fallout-native-roster-save-aq3tmytj`. The strict restore check remains
enabled. Travel followed by disk save/load is not accepted for release. Audit
preserved actor/inventory IDs against destination map IDs before publication,
including script and timer bindings; do not widen transient-helper exceptions
to accept genuine map-object collisions.

Four-player ordinary campaign completion is still open. In particular, exercise
real interactive combat, dialogue policies and simultaneous voting, trade UI
between different player pairs, party rewards, loot rotation, world-map/rest
consent, companion recruitment and unclassified content scripts with all four
players. Check every peer's digest and rule counters across those boundaries.
Run extended sessions and save/reconnect interruption cases on supported
platforms before treating this branch as release-ready.

The [player-count audit](player-count-debt.md) records the original checkpoint's
debt; this document records the expansion's implementation and tested scope.

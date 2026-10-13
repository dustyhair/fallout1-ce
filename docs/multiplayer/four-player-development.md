# Four-player development

Work started October 12, 2026 on `multiplayer-four-player`, based on
`multiplayer-plan` at `fdea936`. The remote was fetched before branching and
the multiplayer branch was already current. The development worktree is
`/home/jwagner/Development/side_projects/fallout1-ce-four-player`.

The two-player checkpoint records passing native fixtures and compatibility
campaigns. Full ordinary story acceptance and its remaining release gates are
still open in the [completion review](completion-review-and-plan-2026-10-01.md).
The installed game and saved campaign are separate from this development tree.

## First implementation

This branch establishes the connection, character and transition foundations
for a party of four, including the host. It does not yet enable four-player
gameplay through the native launch options or menu.

- `HostRosterBootstrap` owns one TLS listener and admits three independent guest
  streams. Successful admissions receive stable IDs 2–4 and distinct random
  credentials. The pending connection count and handshake duration are bounded;
  malformed, incompatible and timed-out admissions do not consume player slots.
  All guests authenticate the same host certificate fingerprint. TLS currently
  authenticates the server certificate; it does not verify guest certificates.
  Slots remain reserved after transport handoff or disconnection. Reconnect
  requests are explicitly rejected until per-player recovery is implemented.
- `RosterNetworkLobby` exchanges character sheets through each assigned stream,
  distributes a canonical roster, attributes chat to its sender, waits for every
  expected player, and broadcasts a host-only start. It supports 2–4 configured
  players with independent send and receive counters. Chat storage and work per
  poll are bounded. Invalid traffic or a disconnected member currently fails
  the whole pre-game lobby. Independent in-game failure/recovery comes next.
- `LocalSession` accepts 2–4 distinct actors under canonical contiguous player
  IDs. Actor ownership, character readiness, local presentation and loopback
  streams cover the whole roster. Character-state recovery requires an exact
  roster match before changing any registered build. The original two-actor
  start overload and two-player stream access remain available.
- Gameplay commands accept bounded player IDs and the host rejects senders
  outside its active roster. Elevator events now contain ordered player/actor
  placements. Codec and native application checks reject duplicate identities,
  missing actors, invalid positions and same-floor collisions. The native
  application requires the complete active roster before loading a map.

Gameplay wire version is now **48**, previously 47. Peers on the two-player
branch have a different compatibility manifest and must be rejected before
play. Snapshot version 26 and sidecar version 8 are unchanged. The new pre-game
roster lobby has its own version 1 and is not wired into the native runtime.
The existing native launch path still opts into a maximum of two players;
test clients explicitly opt into four-player admission.

## Remaining implementation

1. Connect the new bootstrap and lobby to the native runtime and display four
   character slots. Use the assigned local player ID instead of deriving it
   from host/join mode. Carry each stream's sequence counters into gameplay.
2. Create and bind all remote actors. Generalize native map loading, inventory
   registration, visibility, local feedback and presentation. Keep `obj_dude`
   bound to the canonical story actor and keep human actors out of AI parties.
3. Route each client's commands to the same host rule executor and broadcast
   authoritative events/checkpoints to every replica. Track acknowledgements,
   pending commands, reconnect credentials, journal retention and recovery
   independently for every recipient. Bound slow-client work and storage.
4. Store repeated remote native objects alongside the sidecar. Native save/load
   currently captures and restores only one guest object even though the modern
   sidecar already repeats player character records. Add a versioned migration
   and reject partial roster restoration before changing the current world.
5. Run installed-data scenarios with three and four total players, covering
   movement, dialogue, combat, trading, travel, native menus, save/load and one
   disconnected guest while the others remain connected. Compare section
   digests and verify that only the host executes rules on every replica.

The main remaining boundaries are `network_runtime.cc`'s single bootstrap/lobby
and reconnect path, `lobby_screen.cc`'s two rows, `networkWorldStart` and
`loadSharedMap`'s actor pair, and the remote-object capture/restore in
`src/game/loadsave.cc`. The [player-count audit](player-count-debt.md) tracks the
original debt; this document records what this branch has addressed.

## Verification

The new CTest gates are `local-session-roster`, `four-player-tls-lobby`,
`host-roster-bootstrap` and `roster-network-lobby`, alongside the existing core
and agent tests. The core suite includes player four issuing an elevator
command, command replay and ownership rejection, four-player event round trips,
old-wire rejection and complete native placement validation.

`four-player-tls-lobby` uses actual localhost TLS sockets. It checks compatibility
rejection before slot allocation, three unique guest assignments and credentials,
the pinned host identity, refusal of a fifth total player, stream handoff,
complete character-roster convergence, attributed chat and host start broadcast.
This is pre-game network acceptance. Native four-player campaign acceptance
remains open.

The enabled Debug build passed all 7 CTest gates; the disabled Debug build
passed its 2 gates. The Python tool suite passed all 17 tests with
`PYTHONPATH=tools python3 -m unittest discover -s tools/tests -v`.
Builds use the existing extracted SDL2 development package on this workstation.
Logs are `/var/tmp/fallout-four-player-build.log`,
`/var/tmp/fallout-four-player-ctest.log`,
`/var/tmp/fallout-four-player-off-build.log` and
`/var/tmp/fallout-four-player-python-tests.log`.

The standard installed-data two-player compatibility campaign passed all 18
native scenarios plus its headless core gate, with every host and guest exiting
zero. Coverage includes elevator and cross-map travel, combat, dialogue, timed
rest, trading and native disk/authenticated reconnect recovery. The runner
compares emitted peer digests and requires matching recovery digests. Its
results and process logs are in
`/var/tmp/fallout-four-player-native-campaign/summary.tsv` and sibling
`host/` and `guest/` directories. This was the standard matrix, not the expanded
50-scenario matrix or a complete ordinary story run.

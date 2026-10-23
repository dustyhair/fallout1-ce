# Multiplayer loot distribution

Ordinary exploration pickups still belong to the picker. Loot transferred out
of a dead critter uses a deterministic roster cursor for contested items: each
successful transfer advances priority to the next eligible player. The host
selects the recipient and publishes the effective destination, so clients do
not independently decide a winner.

Caps removed from a live loot target are never awarded as an ordinary item
transfer. The host splits the requested amount evenly over the canonical
player roster. Remainder caps start at `nextCapExtraIndex`, and that cursor
advances by the number of remainders, alternating the benefit over time. One
bounded `CapsDistributedEvent` records the conserved total and the
player/actor-keyed shares; an immediate authoritative checkpoint applies all
inventory mutations together on replicas.

Both cursors are stored in the version 8 multiplayer sidecar. Roster order is
strictly increasing `PlayerId`, independent of connection or registration
order. Headless tests cover two- and three-player splits, eligible-player
filtering, cursor restoration, malformed rosters, and currency-conservation
checks on the wire.

An ordinary four-player dead-traveler encounter also verifies native corpse
rotation and a 30-cap split of 8/8/7/7. All four inventories, both saved cursors,
and the emptied corpse survive a fresh native load. See the
[October 23 native playthrough](four-player-development.md#ordinary-native-ui-acceptance-october-23).

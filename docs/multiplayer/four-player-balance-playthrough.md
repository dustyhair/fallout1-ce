# Four-player water-chip playthrough balance notes

The ongoing ordinary campaign uses four native processes and four Max Stone
presets on `multiplayer-four-player`. One agent controls the players. Gameplay
uses native menus, combat, travel, scripts and authenticated player commands.
Stats, RNG, NPCs and rewards are not changed for the run. These observations do
not establish balance for a mixed party or four experienced human players.

## Starting checkpoint

The resumed checkpoint is native SLOT06, after clearing the Vault 13 entrance
and surviving the dead-traveler desert encounter. All 20 rats and six mantises
are dead. Player HP is 43/36/43/41. A native load preserves inventories,
placements, corpses and the emptied traveler's loot.

Independent sidecar inspection finds level 1 and 920 XP on every player: the
full 500 rat XP and 420 mantis XP. The party started with four pistols, 336
rounds in total and sixteen stimpaks. Thirteen stimpaks remain after these
encounters. The cave was cleared without a player death; a unanimous native
rest then healed 20/35/43/43 HP to 43/43/43/43 in one game day.

## Observations and candidates to test

| Area | Observed behavior | Balance candidate, not an applied change |
| --- | --- | --- |
| Action economy | The original encounters face four separately controlled humans, each with a full turn. Enemy counts stay at their installed values. | Measure threat against party size and level. Test modest reinforcements or stronger groups before multiplying enemy HP, which could lengthen fights. |
| Starting supplies | Four presets produce four full inventories, including sixteen stimpaks and 336 rounds. Only three stimpaks were spent across the first 26 enemies. | Offer a cooperative starting-supply budget or reduced duplicate consumables. Preserve a usable starting weapon for each player. |
| XP | All four characters receive the full 920 XP, giving four independent builds the same progression. | Keep shared participation rewards as the default candidate. Compare encounter scaling with a modest optional per-player XP reduction; avoid making extra players level too slowly. |
| Healing | Clearing the cave enables free unanimous rest. A day heals the whole roster without consuming the remaining stimpaks, at the cost of water-deadline time. | Track how often the water deadline makes resting a real tradeoff. Consider safe lodging costs or travel pressure before adding arbitrary rest penalties. |
| Loot | Four corpse items rotate across the roster, and 30 caps split 8/8/7/7. A spear went to player 1, a spare pistol to player 2, ammo to player 3 and food to player 4. | Preserve conservation and rotating cap remainders. Test optional need/greed or pass decisions for valuable items, and convenient ammunition pooling so rotation does not strand supplies. |
| Coordination | Leaving the cave requires all four actors within four hexes and unanimous travel approval. Rest also needs four matching choices. | Test a gather indicator and clear identification of the missing player. Keep consent for major travel, but measure repeated confirmations before relaxing them. |
| Party composition | Four identical low-skill pistol users create repeated misses and serial end-turn input. This run has no dedicated dialogue, repair or science specialist. | Repeat key encounters with a mixed party before changing accuracy or HP globally. Check whether noncombat specialists have useful roles and enough access to shared supplies. |

## Route log

- Resumed the cleared first desert encounter. Next destinations and water-chip
  progression are being played, rather than injected through test fixtures.
- Travel healing restored the injured players to full HP without consuming
  supplies. Separate unavoidable encounters from voluntary fights when judging
  ammunition and healing pressure.

## Correctness issue excluded from balance conclusions

The first route toward Shady Sands exposed an arrival bug. Native Bresenham
walking ended at `(1074,78)` for the clicked target `(1074,79)`, but the
multiplayer adapter ignored the native arrival result and kept advancing time.
The line index exceeded its length, strict checkpoints failed, and a later story
checkpoint terminated the session. That wasted calendar time is not normal
travel cost and must not justify increasing the water deadline.

The adapter now honors native arrival before advancing the clock or dispatching
queued events. A test using the actual native initializer and walking code fails
on the old behavior and passes nine route cases with the fix. All 22 enabled
CTest gates pass. The ordinary four-client replay reaches `SHADYW.MAP` with all players at
full HP and unchanged inventories. Native SLOT07 preserves this town arrival.

## Completion and follow-up

The water chip has not been acquired yet. Add observations from towns,
dialogue, equipment purchases and the chip route before selecting balance
changes. Keep confirmed behavior separate from proposed tuning.

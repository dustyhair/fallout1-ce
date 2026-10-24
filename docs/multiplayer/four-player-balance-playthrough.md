# Four-player water-chip playthrough balance notes

Completed 2026-10-24 on `multiplayer-four-player`, with one agent controlling
four ordinary native processes. Player 2 recovered the water chip after the
party repaired Necropolis's pump. The checkpoint is at the purifier, ready to
return the chip to Vault 13.

## Final checkpoint

Native save: `runtimes/Fallout-CE-Four-Player-Playthrough/DATA/SAVEGAME/SLOT05`
from the Fallout workspace. SLOT04 is the earlier cleared vault entrance.

| Verified state | Result |
| --- | --- |
| Party | Four living players, level 4, 55 HP each |
| Chip | Exactly one PID 55 item, owned by player 2; native global 30 = 1 |
| Pump | Repaired; native global 31 = 2 |
| Location | `VAULTNEC.SAV`, elevation 2 |
| Water deadline | 121 days remain |
| Supplies | 201 rounds across pistols and ammunition; no stimpaks |
| Conditions | No poison; player 3 has 1 radiation, others have 0 |
| Progression choices | 26 unspent skill points per player |
| Reload | Fresh host Load Game and three guest character-lobby joins preserve every actor's HP, AP, placement, rotation, conditions and complete owned inventory |

The chip's native remote-player inventory record independently decodes as one
miscellaneous item owned by player 2. A fresh four-process load reproduces the
whole saved snapshot, including that single chip. No stats, RNG, NPCs or reward
amounts were injected. Gameplay used native menus, scripts, combat, travel and
authenticated player commands. The correctness fixes below were needed to
continue; no balance values were changed.

This is one local-machine campaign with four Max Stone presets, without an NPC
companion. Their Strength 10, Endurance 9 and six AP bias the results toward
durable characters with limited actions. It is not a mixed-party, remote-network
or four-human balance benchmark. Serial controller walking time is excluded
from pacing conclusions.

## Priorities for improving co-op balance

| Area | Observed behavior | Candidate to test |
| --- | --- | --- |
| Friendly fire and formation | Two missed teammate shots hit the host for 11 and 7 HP during a cave-rat fight: 18 of the host's 22 lost HP came from friendly fire. Later fights spread damage between front and rear when the group stayed together. | Show allies obstructing a shot, support deliberate arrival formations, and make player identity clear. Measure these costs before increasing enemy counts or cutting medicine. |
| Encounter strength | Four full player turns make small solo encounters cheap. Harry already has 120 HP and several armed 40-HP allies; the party gets past him through dialogue. | Test selected encounters with a mixed party. Prefer modest reinforcements, positioning or AI changes where encounters are too weak. A blanket four-times HP or enemy-count multiplier would obscure large differences between encounters and lengthen combat. |
| Starting resources | Four presets produce four inventories: 336 rounds and sixteen stimpaks. Only three stimpaks are spent on the first 26 enemies, but all thirteen remaining stimpaks are spent in the later ganger encounter, with controller mistakes inflating consumption. | Compare the current start with an optional shared consumable budget. Keep a usable weapon for each player. Do not tune the global medicine supply from either extreme of this run. |
| Recovery and the clock | Clearing the cave or vault entrance allows the whole party to rest to full health. Hotel sewers block rest while any living off-team creature remains on the elevation. The Hall of the Dead surface permits rest beside neutral ghouls. | Measure safe-rest access and calendar cost with mixed builds before adding rest penalties. A medic and shared supplies may address attrition better than extra drops everywhere. |
| XP | Every player receives full combat and major quest XP. All four reach level 4 together. Individual Doctor practice accounts for the small XP differences. | Keep participation rewards as the starting point. Compare encounter scaling before reducing XP per player; noncombat specialists should remain able to keep up. |
| Loot and ammunition | Ordinary loot rotates: spear to player 1, spare pistol to player 2, ammunition to player 3, food to player 4. Thirty caps split 8/8/7/7. Quest parts, books and the chip remain single shared resources. | Preserve conservation and rotating remainders. Add convenient ammunition pooling and optional pass/need decisions for valuable items. Show which player carries a quest item. |
| Specialist roles | Player 4 gets the purifier lead and negotiates with Harry. Player 2 receives the parts and repair books, repairs the pump and removes the chip. Player 3's science check makes chip removal easier. | Preserve these distinct contributions when scaling combat. Test a mixed party with a dedicated medic. Consider party-aware quest-inventory checks so another speaker can acknowledge parts carried by a teammate, while preserving ownership. |
| Dialogue | Routine tutorial and information replies use the same majority/stat-tie voting as important decisions. | Expose the existing talker-decides option for low-stakes conversation; retain group decisions for consequential choices. |
| Gathering and identity | Same-map ladders move players individually. Cross-map manholes require everyone within four hexes. The elevator carries nearby riders together. All four characters are named Max Stone, and some prompts identify a proposer only as GUEST. | Add player numbers, a gather indicator naming missing players, visible destinations and an optional follow formation. Explain which transitions carry nearby companions. |

First Aid heals 1–5 HP on an ordinary success and costs thirty game minutes per
attempt. Doctor heals 4–10 HP and costs at least one hour, with additional time
for limb treatment. Each player has separate successful-use allowances. These
builds have weak medical skills, so failures consume substantial calendar time.
Reading the three repair books costs twenty-one game hours without healing the
injured players; elapsed reading time does not reproduce the earlier travel or
rest recovery.

## Retained campaign and reward ledger

The continuation resumes native SLOT06 after the cleared Vault 13 entrance and
dead-traveler encounter: HP 43/36/43/41, level 1, 920 XP each. All twenty rats and
six mantises are dead, and a prior fresh load preserves corpses, the empty
traveler, inventories and loot cursors. The cave was cleared without a player
death; unanimous rest healed the earlier 20/35/43/43 party to 43 HP each in one
game day.

The traveler adds 36 rounds, bringing available ammunition to 372. SLOT09
retains 299 rounds, so the first 26 enemies consumed 73. The final save retains
201 rounds: 171 rounds spent across the retained campaign. No equipment or
medicine was purchased.

| Retained reward | XP to each player |
| --- | ---: |
| Vault 13 rats and first desert mantises | 920 |
| Katrina tutorial | 250 |
| Four gangers; fifth flees | 320 |
| Two hotel-sewer greater mole rats | 240 |
| Three Hall of the Dead cave rats, across both trips | 75 |
| Watershed rats guarding the parts route | 645 |
| Repairing the pump | 1,000 |
| Vault 12 entrance glowing one and ghoul sentry | 220 |
| Recovering the water chip | 2,500 |
| Shared total | 6,170 |

The final native sidecar records XP **6370/6170/6270/6170**. Players 1 and 3 earn
an additional 200 and 100 XP respectively from Doctor practice. Combat and major
quest sharing remain equal.

Katrina advances everyone to level 2 at 1,170 XP, with thirteen skill points
each. Native character sheets spend those points on Small Guns for player 1
(62% → 88%), Repair for player 2 (24% → 37%), Science for player 3 (33% → 46%)
and Speech for player 4 (33% → 46%). Ian provides Hub/Junktown directions without
joining. The Hub Water Merchant supplies the Necropolis lead through player 4.

Four gangers die for 320 XP and a fifth flees with 7 HP. Normal host end-combat
succeeds. The party reaches Necropolis at 30/23/49/49 HP, with all thirteen
remaining stimpaks consumed. Native teammate healing works, but chasing the
fleeing ganger and inefficient support movement invalidate the total medicine
cost as a clean difficulty baseline.

On the retained sewer route, two hotel mole rats die for 240 XP. The party
accepts the friendly ghoul leader's pump quest. Two cave rats cost substantial
friendly-fire damage; treatment raises the host from 4 to 39 HP, then a
unanimous surface rest heals everyone to 49 HP.

The watershed parts run starts at full health. Its first cave rat costs no HP.
The following 260-XP fight ends at 33/49/49/49. Two further mole rats end at
28/49/35/49; the last mole rat costs another 2 host HP. No teammate hits are
recorded in those fights. A cave rat on the return costs 3 more host HP.

Player 2 collects the single Junk/parts item. Returning with that speaker makes
the ghoul leader recognize the parts and grant one stack of three repair books,
all owned by player 2. Reading them raises Repair **37% → 43% → 48% → 53%**;
the sidecar independently confirms 29 invested Repair points, with the other
players' Repair allocations unchanged. Another surface rest restores the whole
party. At that point, 122 water days remain.

Harry rejects player 4's ghoul bluff but accepts the peaceful departure reply.
All four move past him without combat or damage. Player 2 repairs the pump
with the unique parts after several ordinary failed attempts. Native feedback
confirms the repair, consumes the parts and awards 1,000 XP to everyone. All
four reach level 3 with thirteen unspent skill points.

The seven-tick prison and vault manholes work in the ordinary run. The latter
moves all four across maps after they gather. The hostile 60-HP glowing one and
35-HP ghoul sentry at the vault entrance die for 220 XP, ending at
46/49/26/49 HP. With that elevation clear, unanimous rest restores everyone to
the new 55-HP maximum. Player 2 operates the elevator; all four nearby riders
arrive on the purifier level together.

Player 3's successful science check discovers methods that ease chip removal.
Player 2 then removes it with Repair. The native message confirms that the
repaired pump is supplying Necropolis, awards 2,500 XP, and places exactly one
chip in player 2's inventory. The lower ghouls remain neutral. All four reach
level 4; their twenty-six unspent skill points are left for the next session.

## Trials excluded from difficulty conclusions

Normal reloads discard a four-scorpion encounter in which player 4 dies, a
surface-ghoul fight in which the host dies, and an earlier watershed-parts
attempt ending in another host death. The controller loses turns, pursues
distant or blocked low-HP targets, and separates injured actors from healthy
teammates. Those deaths and their resource costs are not retained in the ledger.
The peaceful caravan on the successful Hub retry is a different random
encounter, not a controlled comparison with the scorpions.

Controller corrections include following the active actor's camera, using
reachable paths and large-critter footprints, prioritizing nearby threats,
checking teammate firing lanes, moving the group together, and saving more
often. These improve the validity of later observations but do not establish
four-human balance. The retained ganger consumption remains qualified above.

## Correctness fixes and validation

- **`0a02d55` — native world-map arrival.** Native Bresenham walking ends at
  `(1074,78)` for a clicked target `(1074,79)`. The adapter previously ignored
  arrival and continued advancing time, eventually failing strict checkpoints.
  It now stops on native arrival. Nine real native route cases and all 22
  then-enabled CTest gates pass. The ordinary four-client replay reaches Shady
  Sands. The wasted time from the broken attempt must not justify a longer
  water deadline.
- **`2b76d15` — delayed scenery ownership.** The stock hotel manhole schedules
  `move_to(dude_obj)` two ticks later. Previously the guest action was rejected
  and the timer later moved the host. Short scenery timers now resolve inside
  the authenticated interaction; rejected actions discard their new timers,
  and unrelated events retain the host world context. Native queue controls
  cover all four actors, event ordering, existing and duplicate timers, long
  delays and interruption. All 23 CTest gates pass. Ordinary hotel, watershed,
  prison and cross-map vault manholes subsequently work for the party.
- **Independent save inspection.** Stock chip, repair-book, tail and parts
  prototypes are explicitly covered as native MISC records containing flags
  and charges. Seven inspector tests pass, including following-item alignment
  and rejection of truncated records. Unknown prototypes still fail closed.
  The actual final save independently verifies the chip in player 2's native
  object tree and passes a fresh four-client load with identical actor and
  inventory state.

Next, compare the cave, ganger, watershed and vault-entrance encounters with a
mixed party and responsive controls. Record rounds, damage distribution,
ammunition, medicine and calendar cost at the same level and equipment. Start
with firing-lane, gathering, identity and supply-sharing improvements, then test
small encounter or starting-resource changes where those measurements support
it.

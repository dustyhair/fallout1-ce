# Four-player campaign after chip recovery

The recovered chip reached the Vault 13 Overseer through player 2's native
dialogue on 2026-10-28. All four survived. Durable SLOT10 passed independent
native inspection and an identical fresh four-client load at 05:11 UTC.
At that milestone the party was level 5, gathered in the command center,
with the mutant-lab mission accepted. The later verified SLOT02 retains the
prepared party at full 67 HP, with full equipped pistols and earned points spent.
Latest durable SLOT03 is after P4's Harold investigation in the Hub's Old Town,
with all four alive and 25 caps remaining. Original SLOT05 remains byte-for-byte unchanged.

Continuation started 2026-10-28 at 03:31 UTC on `multiplayer-four-player`,
source HEAD `dc35e0b`. The controller uses four ordinary native processes and
copied binaries from `build-four-player/fallout-ce`. It does not rebuild the
shared checkout. Scratch profiles, logs and controls are under
`/var/tmp/fallout-post-chip-20261027`.

The initial save is the preserved `SLOT05` in
`runtimes/Fallout-CE-Four-Player-Playthrough/DATA/SAVEGAME`. All four Max Stone
characters are level 4 with 55 HP, 26 unspent skill points and no poison.
Player 3 has 1 radiation. Player 2 owns the single water chip, PID 55.
The pump is repaired, native global 31 is 2, chip global 30 is 1, and
121 water days remain. The party has 201 rounds and no stimpaks.

The goal is to deliver the chip to the Vault 13 Overseer with all four alive,
then continue through ordinary campaign actions if time permits. No stat,
RNG, reward or quest injection, forced map loading, or balance tuning is
allowed. Native authenticated player commands and menus control gameplay.
Every logical player command resolves its physical process with
`session.process_for_id`. Isolated configuration disables TTS. The installed
game files are only read; original voices, models, saves and the older dirty
checkpoint are untouched.

New milestones require native save inspection and a fresh four-client load.
They will be published atomically in a separate durable continuation directory,
leaving original SLOT05 unchanged. The authorized stop is 07:00 UTC, with
wrapping beginning by 06:45 UTC.

## Vault exit and verified surface save

Player 2 operated the ordinary type-9 elevator to level 1. All four arrived
on `VAULTNEC` elevation 0 near tile 13704. The packed elevator arrival blocked
some paths until the front players cleared the doorway. The route continued
through the cleared vault entrance. All four gathered within four hexes of
ladder 26704; player 3 used it and the normal timed script moved the whole
party to `WATRSHD` elevation 0 near 19652.

The ladder at 19052 moves each player to elevation 1 at 19057. The controller
initially chose blocked floor targets while clearing the landing, leaving
three players temporarily on the same landing tile. Ordinary movement then
separated everyone. There was no combat, damage or inventory change.

At 03:41 UTC the native menu saved SLOT06. Independent native sidecar and
object-tree inspection passed. A fresh host Load Game and three guest
character-lobby joins reproduced the entire actor and inventory snapshot.
The verified slot was copied to a staging directory and renamed atomically to
`runtimes/Fallout-CE-Four-Player-Continuation/DATA/SAVEGAME/SLOT06`.
All four retain 55 HP, no poison, and the same radiation and supplies as SLOT05.
Player 2 still owns exactly one chip. Source checkpoint SLOT05 is untouched.

The host log emitted `MULTIPLAYER_SNAPSHOT_CAPTURE_FAILED reason=3
section=actors error=0 entity=1 map=5 phase=3` once after the successful fresh
load. The four connected clients still converged to identical actors and
inventories. This is recorded for investigation if it recurs during gameplay.

## Discarded desert attempt

The first overland return triggered the ordinary encounter message
"You've run into some Radscorpions hunting Mole rats." Travel restored the
level-4 party from 55 to 61 HP before combat. This was ordinary travel healing,
not a stat change. Two scorpions and two mole rats fought on `DESERT3`.

The controller initially read targets from each actor's camera alone. That
omitted the scorpion attacking player 4 from several support turns. A very
conservative ally-lane check also caused repeated sidesteps without using the
remaining AP to shoot. While replacing those controls, an interrupt reached
the controller's idle socket accept and killed the controller. The live native
combat continued, and player 4 died. The attempt is discarded through a normal
reload of verified SLOT06. Its ammunition and damage are excluded from the
retained campaign and balance conclusions.

The corrected scratch controller combines observed targets from all four
journals, stops on native command rejection, and can sidestep then shoot in
the same turn. The source engine and balance values remain unchanged.

## Earned progression before the retry

The native level-4 character sheet reports maximum HP 61. SLOT05 and the
verified surface SLOT06 retain 55 HP because the chip reward raised the level
after the last rest. The first travel day's recovery correctly reached 61 HP.

The party spent its 26 earned skill points per character through the native
character sheets. Player 1 raised Small Guns from 88% to 100% with six points,
then First Aid from 34% to 54% with twenty. Players 2, 3 and 4 each spent thirteen
points on tagged Small Guns, reaching 88%, then thirteen on their existing
roles. Player 2's Repair reached 66%, player 3's Science 59%, and player 4's
Speech 59%. The existing pending level-3 perk choices became Bonus HtH Damage
for player 1, Faster Healing for player 2, Swift Learner for player 3, and
Smooth Talker for player 4. No earned points remain unspent. Future XP can
differ because player 3 chose Swift Learner.

Native SLOT07 independently records those skill allocations, perk ranks,
level 4 and unchanged pre-retry XP 6370/6170/6270/6170. The stable controller now
handles bounded combat turns between socket requests. It uses a thin hex line
to identify intervening allies, combines observed targets across all clients,
and uses normal brass-knuckle attacks for adjacent threats.

SLOT07 passed the fresh four-client comparison at 03:53 UTC and was published
atomically beside SLOT06 in the continuation directory. SLOT06 remains the
pre-training fallback. A SHA-256 manifest confirms the original SLOT05 still
matches its initial private copy byte for byte. The pinned gameplay binary has
SHA-256 `1b36cccb3cc1493f4293add6a9877a4d7f6cc369f9faa97052489f19f5816905`.

The next travel trial met three hostile Zombie Guards on `DESERT2`. The old
scratch target-name list omitted that creature, so automatic support turns
were wasted while the host took their attacks. The trial was stopped through
another ordinary SLOT07 reload and retains no campaign state. The correction
was installed outside combat. The stable turn driver now uses the native
hostile disposition rather than a creature-name list, waits for each peer's
matching turn revision and AP, and waits for native AP changes or explicit
rejection before proceeding. Neither discarded trial changes an engine
balance conclusion.

## Retained return to Vault 13

At 04:01 UTC, SLOT08 at the gathered Necropolis world exit passed native
inspection and an identical fresh four-client load. It was published beside
SLOT06 and SLOT07. The following retained overland trip reached the previously
cleared `V13ENT` cave with all four alive at 61 HP. There was no encounter,
ammunition use or supply use on this retained trip. Player 2 still carries the
single chip. The two earlier failed controller trials remain excluded.

## Vault 13 visited-map layout blocker

The retained arrival did not finish the four-client transition. The host is
in Exploration on `V13ENT.SAV`, with players at 25936/25935/26135/26136 and all
HP 61. The three guests loaded the cave map but remain in Transition at their
default entry placements near 20100. An authenticated player-2 movement is
rejected with reason 3. The host repeatedly reports:

```text
MULTIPLAYER_SNAPSHOT_CAPTURE_FAILED reason=3 section=actors error=0 entity=1 map=35 phase=3 actors=4 critters=0 doors=0 scenery=195 items=31.
```

The initial diagnosis treated this as a persistent BusyObject. Read-only
inspection at 04:12 UTC disproved that. The host had no active animation,
`curr_sad = 0`, enabled map background processing, and a clear last capture
diagnostic. It was publishing valid snapshots. The guests rejected every one
because the visited native save has zero doors while their installed map has
two. Their logs report `map_globals=1/1 doors=0/2 scenery=195/195`. The two
transient busy captures were historical observations, not the continuing
deadlock. Dependent gameplay stopped at 04:04 UTC and the parent was notified.
The blocked processes were retained for inspection until the fixed-build retry. Logs,
commands, configurations, journals and exact per-client states are copied to
`/var/tmp/fallout-post-chip-20261027/blocker-v13-arrival-20261028T0404`.
At that point, SLOT08 was the latest verified fallback at the Necropolis exit.
The chip had not yet reached the Overseer.

## Door-layout fix and validation

The wire snapshot is now version 28. Door records carry native PID, FID, tile,
elevation and rotation as well as open, lock and frame state. Replicas match
native portal identities or stage missing bodies before replacing the complete
authoritative door set. Duplicate native identities, ambiguous local matches,
invalid prototypes, art and frames reject before reconciliation. Map and game
global checks remain strict. Passive door application synchronizes native
openFlags and the collision, light and shot flags, then rebuilds lighting when
needed. It does not run native opening animations or scripts.

The separate native save sidecar remains version 8 and embeds no wire
snapshot. At 04:35 UTC the unchanged SLOT08 loaded through ordinary menus with
four matching new binaries. Complete actors and inventories matched its
previously verified snapshot. No save migration or ad hoc save edit was needed.
The tested integrated binary SHA-256 is
`ac5249d4b9e3d1999f63581d0bcb200399506f186383b0b5750035b7e6d45c82`.

The installed-data regression `test_native_visited_map_doors.py` passed. It
writes and reloads an actual native visited save with two doors removed,
returns a replica to the pristine two-door installed map, and applies the
saved authoritative state. It also covers partial removal, retained and
reconstructed open-door native flags, missing-body allocation failure,
duplicate and ambiguous identity, and atomic malformed-state rejection.
Snapshot encode/decode is byte-identical; malformed and truncated door records
fail closed. Reconciliation executes no scripts, attacks or RNG draws.
Temporary full profiles, copied data and build artifacts are removed by the
runner; failures retain only bounded logs.

On the fixed-build campaign retry, a single mountain radscorpion attacked the
party. It died in two player rounds after five pistol shots. The host lost
4 HP and nobody else took damage. No poison was applied. Native feedback
awarded 110 base XP. Player 3's Swift Learner receives its normal adjustment.
The retained supply total is now 196 rounds, no stimpaks and 30 caps.

The mountain checkpoint, SLOT01 in the continuation directory, passed native
inspection and an identical fresh four-client load at 04:39 UTC. All four are
level 4. Native XP is 6480/6280/6385/6280, so the radscorpion grants
110/110/115/110 XP after player 3's stock perk adjustment. HP is
57/61/61/61, with no poison and only player 3's existing 1 radiation.
There are 114 water days left. No medicine, caps or equipment were spent.
The engine fix and reviewed co-op changes are now committed locally as
`6148a34`; the parent made no push or PR.

Travel healed the host's remaining four lost HP without medicine. The next
encounter entry reused the already cleared mountain map and the same dead
scorpion; it added no combat, damage, XP or loot. All four are now at 61 HP
with no poison. At this pre-delivery point, First Aid had not been used after
training. The later preparation section records the actual healing attempts.


## Verified Vault 13 return and inner approach

The actual four-client return reached V13ENT on the fixed build. SLOT09 passed
independent native save inspection and a fresh four-client load with identical
actors and inventory. It was then published atomically beside the earlier
continuation slots. All four have 61 HP, no poison, 196 rounds and 30 caps.
Player 3 retains 1 radiation. The date is January 15, 2162, with 109 water days
remaining. The chip is still held only by player 2.

Player 2's guest mouse interaction examined the Door Entry Computer without
opening the gate. That observation alone did not establish which action had
been selected. A separate four-client SLOT09 clone later selected native Look
and Use explicitly. Look printed the computer description; Use left the portal
closed with no authenticated command or effect. Normal host Use opened it on
all four peers. The original save remained unchanged.
The ordinary host mouse use walked player 1 to the computer and opened the
outer portal. Source inspection confirms that generic scenery use has no
authenticated guest command, unlike portals and ladders. The retained campaign
used the working host path without a code change.
A scratch controller response variable collision occurred after that successful
use. The controller attached again to the same four native processes during
safe Exploration. No reload, game-state edit or combat interruption was used.

The party gathered in the narrow entrance corridor and crossed the normal exit
grid together. All four reached VAULT13 elevation 0 alive. The security door
opened through the normal portal action, and the host reached the elevator.


## Chip delivery and verified SLOT10

All four gathered beside the Overseer on VAULT13 elevation 2. Player 2 owned
the only chip and initiated the authenticated shared dialogue. All four voted
through the native replies. The Overseer initialized the chip, reported a green
self-test and accepted it. PID 55 disappeared from player 2 and is absent from
all four inventories. No duplicate chip was created.

The normal script moved player 2 to the library and logged the report. Player 2
then returned to the Overseer and accepted the mission to find and destroy the
mutant lab. The other three stayed alive in the command center throughout.

Native SAVE.DAT changes between SLOT09 and SLOT10 are exactly global 101 from
0 to 2, 188 from 0 to 3, 238 from 0 to 3, and 308 and 309 from 0 to 1. Global 30
stays 1, global 31 stays 2, and global 113 stays 0. The stored water reserve is
109 days in both saves. The native date remains January 15, 2162.

| Player | XP before | XP after | Delivery gain | Level | Unspent skill points |
| --- | ---: | ---: | ---: | ---: | ---: |
| P1 | 6,480 | 13,980 | 7,500 | 5 | 13 |
| P2, speaker and chip owner | 6,280 | 13,780 | 7,500 | 5 | 13 |
| P3, Swift Learner | 6,385 | 14,260 | 7,875 | 5 | 13 |
| P4 | 6,280 | 13,780 | 7,500 | 5 | 13 |

Each player receives the full base party reward. P3's personal Swift Learner
adds 375 XP. No perk choice changed during delivery. All four have 61 HP and
zero poison; P3 retains 1 radiation. Supplies remain 196 rounds, no stimpaks
and 30 caps. Equipped pistols contain 5/11/4/2 rounds, and P2's spare pistol
contains 6. The remaining ammunition is carried individually in reserve stacks.

SLOT10 was written through the native save menu and independently decoded.
Four fresh processes then loaded it through the normal host Load Game and
guest character menus. Complete canonical actor and inventory snapshots were
identical. Only after that check was SLOT10 copied to a private staging
directory and renamed atomically into the durable continuation directory.
SLOT09 and the earlier fallbacks remain separate. A fresh SHA-256 manifest
check confirms that original SLOT05 still matches the starting manifest.

## Balance observations at SLOT10, before preparation

The retained scorpion is one inexpensive encounter, not a difficulty curve.
The turn ledger records two shots by P1, two by P3 and one by P4; P2 only moved.
Usable attack AP and actual native rejection should be measured before changing
enemy strength. The two discarded trials above are excluded from retained
combat, resource and difficulty conclusions.

At SLOT10, personal loaded ammunition mattered even with 196 party rounds
remaining. P4 had only two shots loaded, so normal reloading was the next
preparation step. First Aid at 54% had not yet been used at that checkpoint;
the next section records the actual reloading and healing outcomes. Native use
costs 30 minutes and has per-character allowances. No balance multiplier, extra
quest item or other tuning was applied.

The new player labels and gathering cues were useful while arranging the party
for exits and the elevator. The visited-door failure was a correctness problem.
It provides no evidence for changing combat balance. Guest generic scenery
use currently needs the working ordinary P1 host path. Feedback-only followup
`090292f` passed a separate private four-client run. Explicit guest Use prints
'Ask P1 to use this object.', Look remains
distinct, and host Use still opens the gate for all four. The hint changes no
authority counters or game state. Broad generic guest use remains deferred.
Main gameplay and its saves remain pinned to the tested ac5249 binary above.


## Preparing for the mutant-lab mission

The 13 new skill points were spent through ordinary character sheets. P1 keeps
Small Guns at 100% and raises First Aid from 54% to 67%. P2, P3 and P4 raise
Small Guns from 88% to 100%, then spend the remaining seven points on their
roles. Repair is now 73%, Science 66% and Speech 66%, respectively. No unspent
points remain and no new perk was due at level 5.

The level-up raised maximum HP from 61 to 67 without filling that new capacity.
This was the source of the six missing HP, not retained combat damage; travel
had already healed P1 fully to 61 before delivery. P1 first tried First Aid at
54% on P4's six missing HP. The native attempt failed with no healing or XP.
After spending the earned points, one ordinary
67% attempt healed P4 for 2 HP and awarded P1 25 XP. Both uses cost the native
30 game minutes. These two outcomes are too few to estimate a success rate.
They do show the normal medic contribution and individual practice reward.

All four pistols were reloaded by dragging each owner's JHP ammunition onto
the equipped weapon in the native inventory UI. Equipped loads are now
12/12/12/12, P2's spare remains at 6, and total ammunition stays 196. No caps,
medicine or equipment were spent. The safe vault then accepted unanimous
until-healed rest and restored all four to their level-5 maximum of 67 HP.
SLOT02's clock is 7 hours, 4 minutes and about 32 seconds after SLOT10,
including the hour spent on First Aid and ordinary elapsed time. The until-healed
rest completed at its second three-hour healing boundary, six game hours.
Both saves still show January 15, 2162.

SLOT02 passed independent native save inspection and an identical fresh
four-client load before atomic durable publication at 05:17 UTC. P1 now has
14,005 XP; the others remain at 13,780/14,260/13,780. All four have 67 HP,
zero poison and the same radiation and supplies. SLOT10 remains the fixed
chip-handoff fallback.


The established inner route uses type-8 elevator level 3, then the main hall
past the library. The portal at tile 22898 leads into the eastern wing. Floor
waypoints 24084, 24060 and 22060 lead to the Overseer at 21062, elevation 2.
The return uses the same hall and elevator level 1. Gathering near 17695 and
crossing exit grid 18095 carries the party back to V13ENT near 17090. Its
world exits are around 24955 through 25562. Long cave movement requests were
rejected for the distant guests; ordinary intermediate floor waypoints were
used instead.


## Hub investigation and verified SLOT03

The party left the vault through the same ordinary elevator and exit grids,
then traveled to the Hub without an encounter. A few finite BusyObject captures
occurred around travel, followed by normal four-client convergence. There was
no layout rejection or continuing stall. All four crossed HUBENT and HUBDWNTN
through normal gathered map exits, then entered HUBOLDTN for the first time.
Long movement requests sometimes returned native InvalidAction, reason 6;
shorter floor waypoints around buildings succeeded. No source change was needed.

P4 found Jake and Vance in the northern wing, then reached Harold's residence
farther south. The host opened the ordinary door at 23140. P4 initiated the
shared conversation with Harold at 22942, paid five of his seven caps, and
heard the full mutant-expedition account. Harold described an old military base
to the northwest, Richard Grey's leadership, a central plant and Grey falling
into an acid bath. This provides an ordinary story lead for the mutant-lab
mission. It did not reveal an exact route or award XP in this retained run.

The party regrouped outside Harold's home. SLOT03 passed independent native
inspection and an identical fresh four-client load before atomic publication
at 05:43 UTC. The date is January 27, 2162. All four remain level 5 with 67 HP,
no poison and no unspent points. XP stays 14,005/13,780/14,260/13,780. P3 has
1 radiation; the others have none. Ammunition remains 196, with 12 rounds in
each equipped pistol and 6 in P2's spare. P4's donation leaves personal caps
8/8/7/2, total 25. No medicine or equipment was purchased or consumed.
Native globals 32 and 579 changed from 0 to 1 since SLOT02; the chip, pump and
completed delivery flags retain their verified values. SLOT10 and SLOT02
remain independent fallbacks.

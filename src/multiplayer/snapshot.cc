#include "multiplayer/snapshot.h"

#include <algorithm>
#include <limits>
#include <set>
#include <tuple>
#include <unordered_map>
#include <unordered_set>

#include "game/map_defs.h"
#include "game/object_types.h"
#include "multiplayer/character_lobby.h"
#include "multiplayer/combat_turn_controller.h"

namespace fallout {
namespace multiplayer {
namespace {

constexpr std::size_t kSnapshotPayloadHeaderSize = 52;
constexpr std::size_t kCharacterBuildValueCount = SAVEABLE_STAT_COUNT * 2
    + SKILL_COUNT
    + PERK_COUNT
    + NUM_TAGGED_SKILLS
    + PC_TRAIT_MAX
    + 15;
constexpr std::size_t kCharacterBuildSnapshotSize = kCharacterBuildValueCount * sizeof(std::uint32_t);
constexpr std::size_t kActorNameSnapshotSize = 1 + kCharacterNameMaxLength;
constexpr std::size_t kActorSnapshotSize = 76 + kCharacterBuildSnapshotSize + kActorNameSnapshotSize;
constexpr std::size_t kCritterSnapshotSize = 72;
constexpr std::size_t kDoorSnapshotSize = 32;
constexpr std::size_t kScenerySnapshotSize = 48;
constexpr std::size_t kItemSnapshotSize = 56;
constexpr std::size_t kTimedEventSnapshotSize = 36;
constexpr std::size_t kWorldMapSnapshotSize = 31 * 29 + 15 * 7 + 6 * sizeof(std::uint32_t);
constexpr std::size_t kWorldMapTravelSnapshotSize = 20 + 14 * sizeof(std::uint32_t);
constexpr std::size_t kCombatStateBaseSize = 32;
constexpr std::size_t kDialogueSnapshotBaseSize = 8;
constexpr std::size_t kMaximumSharedActivityEntries = 64;
constexpr std::size_t kSnapshotProtectedOffset = 20;
constexpr std::uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

void appendUint8(std::vector<std::uint8_t>& bytes, std::uint8_t value)
{
    bytes.push_back(value);
}

void appendUint16(std::vector<std::uint8_t>& bytes, std::uint16_t value)
{
    bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

void appendUint32(std::vector<std::uint8_t>& bytes, std::uint32_t value)
{
    bytes.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

void appendUint64(std::vector<std::uint8_t>& bytes, std::uint64_t value)
{
    for (int shift = 56; shift >= 0; shift -= 8) {
        bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFF));
    }
}

void appendWorldMap(std::vector<std::uint8_t>& bytes, const WorldMapState& state)
{
    bytes.insert(bytes.end(), state.grid.begin(), state.grid.end());
    bytes.insert(bytes.end(), state.knownTownEntrances.begin(), state.knownTownEntrances.end());
    appendUint32(bytes, static_cast<std::uint32_t>(state.firstVisits));
    appendUint32(bytes, static_cast<std::uint32_t>(state.specialEncounters));
    appendUint32(bytes, static_cast<std::uint32_t>(state.town));
    appendUint32(bytes, static_cast<std::uint32_t>(state.section));
    appendUint32(bytes, static_cast<std::uint32_t>(state.x));
    appendUint32(bytes, static_cast<std::uint32_t>(state.y));
}

void appendWorldMapTravel(std::vector<std::uint8_t>& bytes, const WorldMapTravelSnapshot& state)
{
    appendUint32(bytes, state.proposerActorId.value);
    appendUint32(bytes, state.controllerActorId.value);
    appendUint32(bytes, static_cast<std::uint32_t>(state.stage));
    appendUint32(bytes, static_cast<std::uint32_t>(state.targetX));
    appendUint32(bytes, static_cast<std::uint32_t>(state.targetY));
    const WorldMapTravelProgress& progress = state.progress;
    appendUint32(bytes, progress.active ? 1 : 0);
    appendUint32(bytes, static_cast<std::uint32_t>(progress.targetX));
    appendUint32(bytes, static_cast<std::uint32_t>(progress.targetY));
    appendUint32(bytes, static_cast<std::uint32_t>(progress.deltaX));
    appendUint32(bytes, static_cast<std::uint32_t>(progress.deltaY));
    appendUint32(bytes, static_cast<std::uint32_t>(progress.lineError));
    appendUint32(bytes, static_cast<std::uint32_t>(progress.lineIndex));
    appendUint32(bytes, static_cast<std::uint32_t>(progress.xIncrement));
    appendUint32(bytes, static_cast<std::uint32_t>(progress.yIncrement));
    appendUint32(bytes, static_cast<std::uint32_t>(progress.moveCounter));
    appendUint32(bytes, static_cast<std::uint32_t>(progress.visualCounter));
    appendUint32(bytes, static_cast<std::uint32_t>(progress.miles));
    appendUint32(bytes, static_cast<std::uint32_t>(progress.dayLength));
    appendUint32(bytes, static_cast<std::uint32_t>(progress.timeAdder));
}

void appendCombatTurnState(std::vector<std::uint8_t>& bytes, const CombatTurnState& state)
{
    appendUint64(bytes, state.revision);
    appendUint64(bytes, state.round);
    appendUint32(bytes, state.activeIndex);
    appendUint32(bytes, state.remainingMilliseconds);
    appendUint32(bytes, static_cast<std::uint32_t>(state.initiative.size()));
    for (const CombatInitiativeEntry& entry : state.initiative) {
        appendUint32(bytes, entry.actorId.value);
        appendUint32(bytes, entry.ownerId.value);
    }
}

std::size_t storySnapshotSize(const WorldSnapshot& state)
{
    return 32 + 4 * (state.story.slides.size() + state.story.completed.size());
}

void appendStory(std::vector<std::uint8_t>& bytes, const WorldSnapshot& state)
{
    const auto& story = state.story;
    appendUint64(bytes, story.revision);
    appendUint32(bytes, story.active ? 1 : 0);
    appendUint32(bytes, static_cast<std::uint32_t>(story.kind));
    appendUint32(bytes, static_cast<std::uint32_t>(story.movie));
    appendUint32(bytes, story.flags);
    appendUint32(bytes, static_cast<std::uint32_t>(story.slides.size()));
    appendUint32(bytes, static_cast<std::uint32_t>(story.completed.size()));
    for (auto slide : story.slides) appendUint32(bytes, slide);
    for (auto player : story.completed) appendUint32(bytes, player.value);
}

std::size_t dialogueSnapshotSize(const WorldSnapshot& snapshot)
{
    std::size_t size = kDialogueSnapshotBaseSize;
    if (!snapshot.dialoguePresentation.has_value()) return size;
    size += 20 + snapshot.dialoguePresentation->reply.size()
        + snapshot.dialogueBallots.size() * 8;
    for (const std::string& option : snapshot.dialoguePresentation->options) {
        size += 2 + option.size();
    }
    return size;
}

void appendDialogue(std::vector<std::uint8_t>& bytes, const WorldSnapshot& snapshot)
{
    appendUint32(bytes, snapshot.dialogueActorId.value);
    appendUint32(bytes, snapshot.dialoguePresentation.has_value() ? 1 : 0);
    if (!snapshot.dialoguePresentation.has_value()) return;
    const DialoguePresentationEvent& state = *snapshot.dialoguePresentation;
    appendUint32(bytes, state.targetId.value);
    appendUint64(bytes, state.revision);
    appendUint8(bytes, state.policy);
    appendUint8(bytes, static_cast<std::uint8_t>(state.options.size()));
    appendUint16(bytes, static_cast<std::uint16_t>(state.reply.size()));
    appendUint8(bytes, static_cast<std::uint8_t>(snapshot.dialogueBallots.size()));
    appendUint8(bytes, 0);
    appendUint16(bytes, 0);
    bytes.insert(bytes.end(), state.reply.begin(), state.reply.end());
    for (const std::string& option : state.options) {
        appendUint16(bytes, static_cast<std::uint16_t>(option.size()));
        bytes.insert(bytes.end(), option.begin(), option.end());
    }
    for (const DialogueBallot& ballot : snapshot.dialogueBallots) {
        appendUint32(bytes, ballot.playerId.value);
        appendUint8(bytes, ballot.option.value_or(255));
        appendUint8(bytes, ballot.connected ? 1 : 0);
        appendUint16(bytes, 0);
    }
}

std::size_t sharedActivitySnapshotSize(const WorldSnapshot& snapshot)
{
    std::size_t size = 4;
    for (const SharedActivityEntry& entry : snapshot.sharedActivity) {
        size += 24 + entry.sourceName.size() + entry.text.size();
    }
    return size;
}

void appendSharedActivity(std::vector<std::uint8_t>& bytes,
    const WorldSnapshot& snapshot)
{
    appendUint32(bytes, static_cast<std::uint32_t>(snapshot.sharedActivity.size()));
    for (const SharedActivityEntry& entry : snapshot.sharedActivity) {
        appendUint64(bytes, entry.id);
        appendUint32(bytes, entry.sourceId.value);
        appendUint8(bytes, static_cast<std::uint8_t>(entry.kind));
        appendUint8(bytes, static_cast<std::uint8_t>(entry.sourceName.size()));
        appendUint16(bytes, static_cast<std::uint16_t>(entry.text.size()));
        appendUint32(bytes, static_cast<std::uint32_t>(entry.subject));
        appendUint32(bytes, static_cast<std::uint32_t>(entry.value));
        bytes.insert(bytes.end(), entry.sourceName.begin(), entry.sourceName.end());
        bytes.insert(bytes.end(), entry.text.begin(), entry.text.end());
    }
}

std::size_t directTradeSnapshotSize(const WorldSnapshot& snapshot)
{
    std::size_t size = 4;
    if (!snapshot.directTrade.has_value()) return size;
    size += 68;
    for (const DirectTradeParticipant& participant
        : snapshot.directTrade->participants) {
        size += participant.offer.items.size() * 8;
    }
    return size;
}

void appendDirectTrade(std::vector<std::uint8_t>& bytes,
    const WorldSnapshot& snapshot)
{
    appendUint32(bytes, snapshot.directTrade.has_value() ? 1 : 0);
    if (!snapshot.directTrade.has_value()) return;
    const DirectTradeState& state = *snapshot.directTrade;
    appendUint64(bytes, state.tradeId);
    appendUint64(bytes, state.revision);
    appendUint8(bytes, static_cast<std::uint8_t>(state.status));
    appendUint8(bytes, 2);
    appendUint16(bytes, 0);
    for (const DirectTradeParticipant& participant : state.participants) {
        appendUint32(bytes, participant.playerId.value);
        appendUint32(bytes, participant.actorId.value);
        appendUint64(bytes, participant.confirmedRevision.value_or(0));
        appendUint32(bytes, participant.offer.caps);
        appendUint16(bytes,
            static_cast<std::uint16_t>(participant.offer.items.size()));
        appendUint16(bytes, 0);
        for (const DirectTradeItemOffer& item : participant.offer.items) {
            appendUint32(bytes, item.itemId.value);
            appendUint32(bytes, item.quantity);
        }
    }
}

bool validDirectTradeState(const DirectTradeState& state)
{
    if (state.tradeId == 0 || state.revision == 0
        || (state.status != DirectTradeStatus::Negotiating
            && state.status != DirectTradeStatus::ReadyToCommit)) return false;
    bool allConfirmed = true;
    for (std::size_t index = 0; index < state.participants.size(); index++) {
        const DirectTradeParticipant& participant = state.participants[index];
        if (!isValid(participant.playerId) || !isValid(participant.actorId)
            || participant.offer.items.size()
                > kMaximumDirectTradeItemsPerPlayer
            || participant.offer.caps > static_cast<std::uint32_t>(
                std::numeric_limits<std::int32_t>::max())
            || (index != 0
                && participant.playerId.value
                    <= state.participants[index - 1].playerId.value)
            || (index != 0
                && participant.actorId
                    == state.participants[index - 1].actorId)
            || (participant.confirmedRevision.has_value()
                && *participant.confirmedRevision != state.revision)) return false;
        EntityId previous;
        for (const DirectTradeItemOffer& item : participant.offer.items) {
            if (!isValid(item.itemId) || item.quantity == 0
                || item.quantity > static_cast<std::uint32_t>(
                    std::numeric_limits<std::int32_t>::max())
                || (isValid(previous) && item.itemId.value <= previous.value)) {
                return false;
            }
            previous = item.itemId;
        }
        allConfirmed = allConfirmed
            && participant.confirmedRevision == state.revision;
    }
    return (state.status == DirectTradeStatus::ReadyToCommit) == allConfirmed;
}

std::uint8_t readUint8(const std::vector<std::uint8_t>& bytes, std::size_t& offset)
{
    return bytes[offset++];
}

std::uint16_t readUint16(const std::vector<std::uint8_t>& bytes, std::size_t& offset)
{
    std::uint16_t value = static_cast<std::uint16_t>(bytes[offset]) << 8
        | static_cast<std::uint16_t>(bytes[offset + 1]);
    offset += 2;
    return value;
}

std::uint32_t readUint32(const std::vector<std::uint8_t>& bytes, std::size_t& offset)
{
    std::uint32_t value = static_cast<std::uint32_t>(bytes[offset]) << 24
        | static_cast<std::uint32_t>(bytes[offset + 1]) << 16
        | static_cast<std::uint32_t>(bytes[offset + 2]) << 8
        | static_cast<std::uint32_t>(bytes[offset + 3]);
    offset += 4;
    return value;
}

std::uint64_t readUint64(const std::vector<std::uint8_t>& bytes, std::size_t& offset)
{
    std::uint64_t value = 0;
    for (int index = 0; index < 8; index++) {
        value = (value << 8) | bytes[offset++];
    }
    return value;
}

std::uint64_t checksum(const std::uint8_t* data, std::size_t size)
{
    std::uint64_t hash = kFnvOffsetBasis;
    for (std::size_t index = 0; index < size; index++) {
        hash ^= data[index];
        hash *= kFnvPrime;
    }
    return hash;
}

bool isKnownPhase(SessionPhase phase)
{
    return phase >= SessionPhase::Lobby && phase <= SessionPhase::Ending;
}

WorldSnapshot canonicalize(const WorldSnapshot& snapshot)
{
    WorldSnapshot canonical = snapshot;
    std::sort(canonical.story.completed.begin(), canonical.story.completed.end(),
        [](PlayerId lhs, PlayerId rhs) { return lhs.value < rhs.value; });
    std::sort(canonical.actors.begin(), canonical.actors.end(), [](const ActorSnapshot& lhs, const ActorSnapshot& rhs) {
        return lhs.entityId.value < rhs.entityId.value;
    });
    std::sort(canonical.critters.begin(), canonical.critters.end(), [](const CritterSnapshot& lhs, const CritterSnapshot& rhs) {
        return lhs.entityId.value < rhs.entityId.value;
    });
    std::sort(canonical.doors.begin(), canonical.doors.end(), [](const DoorSnapshot& lhs, const DoorSnapshot& rhs) {
        return lhs.entityId.value < rhs.entityId.value;
    });
    std::sort(canonical.scenery.begin(), canonical.scenery.end(), [](const ScenerySnapshot& lhs, const ScenerySnapshot& rhs) {
        return lhs.entityId.value < rhs.entityId.value;
    });
    std::sort(canonical.items.begin(), canonical.items.end(), [](const ItemSnapshot& lhs, const ItemSnapshot& rhs) {
        return lhs.entityId.value < rhs.entityId.value;
    });
    return canonical;
}

void appendActor(std::vector<std::uint8_t>& bytes, const ActorSnapshot& actor)
{
    appendUint32(bytes, actor.entityId.value);
    appendUint32(bytes, actor.ownerId.value);
    appendUint32(bytes, static_cast<std::uint32_t>(actor.tile));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.elevation));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.rotation));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.hitPoints));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.actionPoints));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.combatResults));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.fid));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.frame));
    appendUint32(bytes, actor.objectFlags);
    appendUint32(bytes, static_cast<std::uint32_t>(actor.lightDistance));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.lightIntensity));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.combatManeuver));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.damageLastTurn));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.team));
    appendUint32(bytes, actor.whoHitMeId.value);
    for (std::int32_t value : actor.build.baseStats) {
        appendUint32(bytes, static_cast<std::uint32_t>(value));
    }
    for (std::int32_t value : actor.build.bonusStats) {
        appendUint32(bytes, static_cast<std::uint32_t>(value));
    }
    for (std::int32_t value : actor.build.skillPoints) {
        appendUint32(bytes, static_cast<std::uint32_t>(value));
    }
    for (std::int32_t value : actor.build.perkRanks) {
        appendUint32(bytes, static_cast<std::uint32_t>(value));
    }
    for (std::int32_t value : actor.build.taggedSkills) {
        appendUint32(bytes, static_cast<std::uint32_t>(value));
    }
    for (std::int32_t value : actor.build.traits) {
        appendUint32(bytes, static_cast<std::uint32_t>(value));
    }
    for (const auto& uses : actor.build.healingSkillUses) {
        for (auto time : uses) appendUint32(bytes, static_cast<std::uint32_t>(time));
    }
    appendUint32(bytes, actor.build.sneakWorking ? 1 : 0);
    appendUint32(bytes, actor.build.addictions);
    appendUint32(bytes, actor.build.prototypeFlags);
    appendUint32(bytes, static_cast<std::uint32_t>(actor.build.unspentSkillPoints));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.build.level));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.build.experience));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.build.processedLevel));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.build.pendingPerks));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.build.activeHand));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.poison));
    appendUint32(bytes, static_cast<std::uint32_t>(actor.radiation));
    appendUint8(bytes, static_cast<std::uint8_t>(actor.name.size()));
    bytes.insert(bytes.end(), actor.name.begin(), actor.name.end());
    bytes.insert(bytes.end(), kCharacterNameMaxLength - actor.name.size(), 0);
}

bool validateActorName(const std::string& name)
{
    if (name.empty() || name.size() > kCharacterNameMaxLength) return false;
    bool visible = false;
    for (unsigned char character : name) {
        if (character < 32 || character > 126) return false;
        visible = visible || character > 32;
    }
    return visible;
}

bool validateCharacterBuild(const CharacterBuild& build)
{
    for (const auto& uses : build.healingSkillUses) {
        if (std::any_of(uses.begin(), uses.end(), [](auto time) { return time < 0; })) return false;
    }
    if ((build.addictions & ~0x3FU) != 0) return false;
    if (build.activeHand < 0 || build.activeHand > 1) return false;
    if (build.processedLevel < 1 || build.processedLevel > build.level
        || build.pendingPerks < 0 || build.pendingPerks > PC_LEVEL_MAX / 3) return false;
    if (build.unspentSkillPoints < 0
        || build.level < 1
        || build.level > PC_LEVEL_MAX
        || build.experience < 0) {
        return false;
    }
    if (std::any_of(build.skillPoints.begin(), build.skillPoints.end(), [](std::int32_t value) { return value < 0; })
        || std::any_of(build.perkRanks.begin(), build.perkRanks.end(), [](std::int32_t value) { return value < 0; })) {
        return false;
    }

    std::unordered_set<std::int32_t> taggedSkills;
    for (std::int32_t skill : build.taggedSkills) {
        if (skill < -1 || skill >= SKILL_COUNT
            || (skill != -1 && !taggedSkills.insert(skill).second)) {
            return false;
        }
    }
    std::unordered_set<std::int32_t> traits;
    for (std::int32_t trait : build.traits) {
        if (trait < -1 || trait >= TRAIT_COUNT
            || (trait != -1 && !traits.insert(trait).second)) {
            return false;
        }
    }
    return true;
}

void readCharacterBuild(const std::vector<std::uint8_t>& bytes, std::size_t& offset, CharacterBuild& build)
{
    for (std::int32_t& value : build.baseStats) {
        value = static_cast<std::int32_t>(readUint32(bytes, offset));
    }
    for (std::int32_t& value : build.bonusStats) {
        value = static_cast<std::int32_t>(readUint32(bytes, offset));
    }
    for (std::int32_t& value : build.skillPoints) {
        value = static_cast<std::int32_t>(readUint32(bytes, offset));
    }
    for (std::int32_t& value : build.perkRanks) {
        value = static_cast<std::int32_t>(readUint32(bytes, offset));
    }
    for (std::int32_t& value : build.taggedSkills) {
        value = static_cast<std::int32_t>(readUint32(bytes, offset));
    }
    for (std::int32_t& value : build.traits) {
        value = static_cast<std::int32_t>(readUint32(bytes, offset));
    }
    for (auto& uses : build.healingSkillUses) {
        for (auto& time : uses) time = static_cast<std::int32_t>(readUint32(bytes, offset));
    }
    // Preserve malformed booleans as an invalid build rather than normalizing them.
    auto sneakWorking = readUint32(bytes, offset);
    build.sneakWorking = sneakWorking != 0;
    build.addictions = readUint32(bytes, offset);
    build.prototypeFlags = readUint32(bytes, offset);
    build.unspentSkillPoints = static_cast<std::int32_t>(readUint32(bytes, offset));
    build.level = static_cast<std::int32_t>(readUint32(bytes, offset));
    build.experience = static_cast<std::int32_t>(readUint32(bytes, offset));
    build.processedLevel = static_cast<std::int32_t>(readUint32(bytes, offset));
    build.pendingPerks = static_cast<std::int32_t>(readUint32(bytes, offset));
    build.activeHand = static_cast<std::int32_t>(readUint32(bytes, offset));
    if (sneakWorking > 1) build.level = -1;
}

void appendDoor(std::vector<std::uint8_t>& bytes, const DoorSnapshot& door)
{
    appendUint32(bytes, door.entityId.value);
    appendUint8(bytes, door.open ? 1 : 0);
    appendUint8(bytes, door.locked ? 1 : 0);
    appendUint16(bytes, 0);
    appendUint32(bytes, static_cast<std::uint32_t>(door.frame));
    appendUint32(bytes, static_cast<std::uint32_t>(door.pid));
    appendUint32(bytes, static_cast<std::uint32_t>(door.fid));
    appendUint32(bytes, static_cast<std::uint32_t>(door.tile));
    appendUint32(bytes, static_cast<std::uint32_t>(door.elevation));
    appendUint32(bytes, static_cast<std::uint32_t>(door.rotation));
}

void appendScenery(std::vector<std::uint8_t>& bytes, const ScenerySnapshot& scenery)
{
    appendUint32(bytes, scenery.entityId.value);
    appendUint32(bytes, static_cast<std::uint32_t>(scenery.pid));
    appendUint32(bytes, static_cast<std::uint32_t>(scenery.fid));
    appendUint32(bytes, static_cast<std::uint32_t>(scenery.tile));
    appendUint32(bytes, static_cast<std::uint32_t>(scenery.elevation));
    appendUint32(bytes, static_cast<std::uint32_t>(scenery.rotation));
    appendUint32(bytes, static_cast<std::uint32_t>(scenery.frame));
    appendUint32(bytes, scenery.objectFlags);
    appendUint32(bytes, static_cast<std::uint32_t>(scenery.lightDistance));
    appendUint32(bytes, static_cast<std::uint32_t>(scenery.lightIntensity));
    appendUint32(bytes, static_cast<std::uint32_t>(scenery.data0));
    appendUint32(bytes, static_cast<std::uint32_t>(scenery.data1));
}

void appendCritter(std::vector<std::uint8_t>& bytes, const CritterSnapshot& critter)
{
    appendUint32(bytes, critter.entityId.value);
    appendUint32(bytes, static_cast<std::uint32_t>(critter.pid));
    appendUint32(bytes, static_cast<std::uint32_t>(critter.tile));
    appendUint32(bytes, static_cast<std::uint32_t>(critter.elevation));
    appendUint32(bytes, static_cast<std::uint32_t>(critter.rotation));
    appendUint32(bytes, static_cast<std::uint32_t>(critter.hitPoints));
    appendUint32(bytes, static_cast<std::uint32_t>(critter.actionPoints));
    appendUint32(bytes, static_cast<std::uint32_t>(critter.combatResults));
    appendUint32(bytes, static_cast<std::uint32_t>(critter.team));
    appendUint32(bytes, static_cast<std::uint32_t>(critter.fid));
    appendUint32(bytes, static_cast<std::uint32_t>(critter.frame));
    appendUint32(bytes, critter.objectFlags);
    appendUint32(bytes, static_cast<std::uint32_t>(critter.lightDistance));
    appendUint32(bytes, static_cast<std::uint32_t>(critter.lightIntensity));
    appendUint32(bytes, static_cast<std::uint32_t>(critter.combatManeuver));
    appendUint32(bytes, static_cast<std::uint32_t>(critter.damageLastTurn));
    appendUint32(bytes, critter.whoHitMeId.value);
    appendUint32(bytes, critter.partyMember ? 1 : 0);
}

void appendItem(std::vector<std::uint8_t>& bytes, const ItemSnapshot& item)
{
    appendUint32(bytes, item.entityId.value);
    appendUint32(bytes, item.holderId.value);
    appendUint32(bytes, static_cast<std::uint32_t>(item.tile));
    appendUint32(bytes, static_cast<std::uint32_t>(item.elevation));
    appendUint32(bytes, item.quantity);
    appendUint32(bytes, static_cast<std::uint32_t>(item.itemDescriptor.pid));
    appendUint32(bytes, static_cast<std::uint32_t>(item.itemDescriptor.extendedFlags));
    appendUint32(bytes, static_cast<std::uint32_t>(item.itemDescriptor.data0));
    appendUint32(bytes, static_cast<std::uint32_t>(item.itemDescriptor.data1));
    appendUint32(bytes, static_cast<std::uint32_t>(item.fid));
    appendUint32(bytes, static_cast<std::uint32_t>(item.frame));
    appendUint32(bytes, item.objectFlags);
    appendUint32(bytes, static_cast<std::uint32_t>(item.lightDistance));
    appendUint32(bytes, static_cast<std::uint32_t>(item.lightIntensity));
}

void appendVariables(std::vector<std::uint8_t>& bytes, const std::vector<std::int32_t>& variables)
{
    for (std::int32_t value : variables) {
        appendUint32(bytes, static_cast<std::uint32_t>(value));
    }
}

std::uint8_t expectedTimedEventPayloadCount(std::uint8_t eventType)
{
    switch (eventType) {
    case 13: // Player-owned explosion.
    case 14: // Player-owned premature explosion.
        return 1;
    case 0: // Drug.
        return 6;
    case 2: // Withdrawal.
        return 3;
    case 3: // Script.
    case 6: // Radiation.
        return 2;
    default:
        return 0;
    }
}

void appendTimedEvent(std::vector<std::uint8_t>& bytes, const TimedEventSnapshot& event)
{
    appendUint32(bytes, static_cast<std::uint32_t>(event.time));
    appendUint8(bytes, event.eventType);
    appendUint8(bytes, event.payloadCount);
    appendUint16(bytes, 0);
    appendUint32(bytes, event.ownerId.value);
    for (std::int32_t value : event.payload) {
        appendUint32(bytes, static_cast<std::uint32_t>(value));
    }
}

std::uint64_t digestBytes(const std::vector<std::uint8_t>& bytes)
{
    return checksum(bytes.data(), bytes.size());
}

} // namespace

SnapshotError validateSnapshot(const WorldSnapshot& snapshot)
{
    if (snapshot.version != kSnapshotVersion) {
        return SnapshotError::UnsupportedVersion;
    }
    if (!isKnownPhase(snapshot.phase)) {
        return SnapshotError::InvalidPhase;
    }
    if (snapshot.phaseRevision == 0) {
        return SnapshotError::InvalidPhaseRevision;
    }
    if (!isValidCombatTurnState(snapshot.combat, snapshot.phase)) {
        return SnapshotError::InvalidCombatState;
    }
    if (snapshot.combatFreeMove < 0 || snapshot.combatFreeMove > 100
        || (snapshot.phase != SessionPhase::Combat
            && snapshot.combatFreeMove != 0)) {
        return SnapshotError::InvalidCombatState;
    }
    if (snapshot.gameTime <= 0) {
        return SnapshotError::InvalidGameTime;
    }
    if (snapshot.mapId < 0) {
        return SnapshotError::InvalidMap;
    }
    if (snapshot.actors.size() > kMaxSnapshotActors) {
        return SnapshotError::TooManyActors;
    }
    if (snapshot.critters.size() > kMaxSnapshotCritters) {
        return SnapshotError::TooManyCritters;
    }
    if (snapshot.doors.size() > kMaxSnapshotDoors) {
        return SnapshotError::TooManyDoors;
    }
    if (snapshot.scenery.size() > kMaxSnapshotScenery) {
        return SnapshotError::TooManyScenery;
    }
    if (snapshot.items.size() > kMaxSnapshotItems) {
        return SnapshotError::TooManyItems;
    }
    if (snapshot.gameGlobalVariables.size() > kMaxSnapshotVariables
        || snapshot.mapGlobalVariables.size() > kMaxSnapshotVariables
        || snapshot.mapLocalVariables.size() > kMaxSnapshotVariables) {
        return SnapshotError::TooManyVariables;
    }
    if (snapshot.timedEvents.size() > kMaxSnapshotTimedEvents) {
        return SnapshotError::TooManyTimedEvents;
    }
    bool dialogueActive = isValid(snapshot.dialogueActorId);
    bool tradeActive = snapshot.directTrade.has_value();
    if (snapshot.phase == SessionPhase::Dialogue) {
        if (dialogueActive == tradeActive) return SnapshotError::InvalidDialogueState;
        if (dialogueActive && (!isValid(snapshot.dialogueActorId)
            || !std::any_of(snapshot.actors.begin(), snapshot.actors.end(),
                [&](const ActorSnapshot& actor) {
                    return actor.entityId == snapshot.dialogueActorId;
                }))) return SnapshotError::InvalidDialogueState;
    } else if (isValid(snapshot.dialogueActorId)
        || snapshot.dialoguePresentation.has_value()
        || !snapshot.dialogueBallots.empty() || tradeActive) {
        return SnapshotError::InvalidDialogueState;
    }
    if (snapshot.dialoguePresentation.has_value()) {
        const auto& presentation = *snapshot.dialoguePresentation;
        if (presentation.actorId != snapshot.dialogueActorId
            || !isValid(presentation.targetId) || presentation.revision == 0
            || presentation.policy < 1 || presentation.policy > 4
            || presentation.reply.empty() || presentation.reply.size() > 899
            || presentation.options.empty() || presentation.options.size() > kMaximumDialogueOptions
            || snapshot.dialogueBallots.empty()
            || snapshot.dialogueBallots.size() > kMaximumTransitionPlayers) {
            return SnapshotError::InvalidDialogueState;
        }
        for (const std::string& option : presentation.options) {
            if (option.empty() || option.size() > 899) return SnapshotError::InvalidDialogueState;
        }
        std::unordered_set<std::uint32_t> seen;
        for (const DialogueBallot& ballot : snapshot.dialogueBallots) {
            if (!isValid(ballot.playerId) || !seen.insert(ballot.playerId.value).second
                || (ballot.option.has_value()
                    && *ballot.option >= presentation.options.size())) {
                return SnapshotError::InvalidDialogueState;
            }
        }
    } else if (!snapshot.dialogueBallots.empty()) {
        return SnapshotError::InvalidDialogueState;
    }
    if (tradeActive) {
        if (!validDirectTradeState(*snapshot.directTrade)) {
            return SnapshotError::InvalidTradeState;
        }
        for (const DirectTradeParticipant& participant
            : snapshot.directTrade->participants) {
            if (!std::any_of(snapshot.actors.begin(), snapshot.actors.end(),
                    [&](const ActorSnapshot& actor) {
                        return actor.entityId == participant.actorId
                            && actor.ownerId == participant.playerId;
                    })) return SnapshotError::InvalidTradeState;
        }
    }
    if (snapshot.sharedActivity.size() > kMaximumSharedActivityEntries) {
        return SnapshotError::InvalidDialogueState;
    }
    std::uint64_t previousActivityId = 0;
    for (const SharedActivityEntry& entry : snapshot.sharedActivity) {
        if (entry.id <= previousActivityId || entry.kind < SharedActivityKind::Quest
            || entry.kind > SharedActivityKind::WorldOutcome
            || entry.sourceName.empty() || entry.sourceName.size() > 32
            || entry.text.empty() || entry.text.size() > 160) {
            return SnapshotError::InvalidDialogueState;
        }
        previousActivityId = entry.id;
    }
    const WorldMapState& worldMap = snapshot.worldMap;
    if (worldMap.firstVisits < 0 || worldMap.firstVisits > 0xFFF
        || worldMap.specialEncounters < 0 || worldMap.specialEncounters > 0x3F
        || worldMap.town < 0 || worldMap.town >= TOWN_COUNT
        || worldMap.section < 0 || worldMap.section >= 7
        || worldMap.x < 0 || worldMap.x >= 1400
        || worldMap.y < 0 || worldMap.y >= 1500
        || std::any_of(worldMap.grid.begin(), worldMap.grid.end(), [](std::uint8_t value) { return value > 2; })
        || std::any_of(worldMap.knownTownEntrances.begin(), worldMap.knownTownEntrances.end(), [](std::uint8_t value) { return value > 1; })) {
        return SnapshotError::InvalidWorldMapState;
    }
    const WorldMapTravelSnapshot& travel = snapshot.worldMapTravel;
    bool noRoute = travel.targetX == -1 && travel.targetY == -1;
    bool validRoute = isValid(WorldMapRouteCommand { travel.targetX, travel.targetY, false });
    auto isPlayerActor = [&](EntityId actorId) {
        return std::any_of(snapshot.actors.begin(), snapshot.actors.end(), [&](const ActorSnapshot& actor) {
            return actor.entityId == actorId;
        });
    };
    if (!worldmap_validate_travel_progress(travel.progress, worldMap)
        || (travel.progress.active
            && (travel.stage != WorldMapTravelStage::Approved
                || travel.targetX != travel.progress.targetX
                || travel.targetY != travel.progress.targetY))
        || (travel.stage == WorldMapTravelStage::None
            && (isValid(travel.proposerActorId) || isValid(travel.controllerActorId) || !noRoute))
        || (travel.stage == WorldMapTravelStage::Proposed
            && (snapshot.phase != SessionPhase::Exploration
                || !isPlayerActor(travel.proposerActorId)
                || travel.controllerActorId != travel.proposerActorId
                || !noRoute))
        || (travel.stage == WorldMapTravelStage::Approved
            && (snapshot.phase != SessionPhase::Transition
                || !isPlayerActor(travel.proposerActorId)
                || !isPlayerActor(travel.controllerActorId)
                || (!noRoute && !validRoute)))
        || (travel.stage != WorldMapTravelStage::None
            && travel.stage != WorldMapTravelStage::Proposed
            && travel.stage != WorldMapTravelStage::Approved)) {
        return SnapshotError::InvalidWorldMapTravelState;
    }

    std::unordered_set<std::uint32_t> entityIds;
    std::unordered_set<std::uint32_t> playerIds;
    for (const ActorSnapshot& actor : snapshot.actors) {
        if (!isValid(actor.entityId)) {
            return SnapshotError::InvalidEntityId;
        }
        if (!isValid(actor.ownerId) || actor.ownerId.value > kMaxSnapshotActors) {
            return SnapshotError::InvalidPlayerId;
        }
        if (!validateCharacterBuild(actor.build)) {
            return SnapshotError::InvalidPlayerBuild;
        }
        if (!playerIds.insert(actor.ownerId.value).second) {
            return SnapshotError::InvalidPlayerId;
        }
        if (!entityIds.insert(actor.entityId.value).second) {
            return SnapshotError::DuplicateEntityId;
        }
        if (!validateActorName(actor.name)
            || !hexGridTileIsValid(actor.tile)
            || actor.elevation < 0 || actor.elevation > 2
            || actor.rotation < 0 || actor.rotation > 5
            || actor.hitPoints < 0
            || actor.actionPoints < 0
            || actor.poison < 0 || actor.radiation < 0
            || actor.fid < 0
            || FID_TYPE(actor.fid) != OBJ_TYPE_CRITTER
            || actor.frame < 0
            || (actor.objectFlags & ~kSharedObjectFlagMask) != 0
            || actor.lightDistance < 0 || actor.lightDistance > 8) {
            return SnapshotError::InvalidActorState;
        }
    }

    for (const CritterSnapshot& critter : snapshot.critters) {
        if (!isValid(critter.entityId)
            || !entityIds.insert(critter.entityId.value).second) {
            return !isValid(critter.entityId) ? SnapshotError::InvalidEntityId : SnapshotError::DuplicateEntityId;
        }
        if (critter.pid < 0
            || PID_TYPE(critter.pid) != OBJ_TYPE_CRITTER
            || !hexGridTileIsValid(critter.tile)
            || critter.elevation < 0 || critter.elevation > 2
            || critter.rotation < 0 || critter.rotation > 5
            || critter.hitPoints < 0
            || critter.actionPoints < 0
            || critter.fid < 0
            || FID_TYPE(critter.fid) != OBJ_TYPE_CRITTER
            || critter.frame < 0
            || (critter.objectFlags & ~kSharedObjectFlagMask) != 0
            || critter.lightDistance < 0 || critter.lightDistance > 8) {
            return SnapshotError::InvalidCritterState;
        }
    }

    for (const ActorSnapshot& actor : snapshot.actors) {
        if (isValid(actor.whoHitMeId)
            && entityIds.find(actor.whoHitMeId.value) == entityIds.end()) {
            return SnapshotError::InvalidActorState;
        }
    }
    for (const CritterSnapshot& critter : snapshot.critters) {
        if (isValid(critter.whoHitMeId)
            && entityIds.find(critter.whoHitMeId.value) == entityIds.end()) {
            return SnapshotError::InvalidCritterState;
        }
    }

    for (const CombatInitiativeEntry& entry : snapshot.combat.initiative) {
        if (isValid(entry.ownerId)) {
            auto actor = std::find_if(snapshot.actors.begin(), snapshot.actors.end(),
                [&](const ActorSnapshot& candidate) {
                    return candidate.entityId == entry.actorId
                        && candidate.ownerId == entry.ownerId;
                });
            if (actor == snapshot.actors.end()) {
                return SnapshotError::InvalidCombatState;
            }
        } else {
            auto critter = std::find_if(snapshot.critters.begin(), snapshot.critters.end(),
                [&](const CritterSnapshot& candidate) {
                    return candidate.entityId == entry.actorId;
                });
            if (critter == snapshot.critters.end()) {
                return SnapshotError::InvalidCombatState;
            }
        }
    }

    std::set<std::tuple<int, int, int>> doorIdentities;
    for (const DoorSnapshot& door : snapshot.doors) {
        if (!isValid(door.entityId)) {
            return SnapshotError::InvalidEntityId;
        }
        if (!entityIds.insert(door.entityId.value).second) {
            return SnapshotError::DuplicateEntityId;
        }
        if (door.frame < 0 || door.open != (door.frame != 0)
            || door.pid < 0 || FID_TYPE(door.pid) != OBJ_TYPE_SCENERY
            || door.fid < 0 || FID_TYPE(door.fid) != OBJ_TYPE_SCENERY
            || !hexGridTileIsValid(door.tile)
            || door.elevation < 0 || door.elevation > 2
            || door.rotation < 0 || door.rotation > 5
            || !doorIdentities.emplace(door.pid, door.tile, door.elevation).second) {
            return SnapshotError::InvalidDoorState;
        }
    }

    for (const ScenerySnapshot& scenery : snapshot.scenery) {
        if (!isValid(scenery.entityId)
            || !entityIds.insert(scenery.entityId.value).second) {
            return !isValid(scenery.entityId) ? SnapshotError::InvalidEntityId : SnapshotError::DuplicateEntityId;
        }
        if (scenery.pid < 0
            || (static_cast<std::uint32_t>(scenery.pid) >> 24) != 2
            || scenery.fid < 0
            || ((static_cast<std::uint32_t>(scenery.fid) & 0x0F000000) >> 24) != 2
            || !hexGridTileIsValid(scenery.tile)
            || scenery.elevation < 0 || scenery.elevation > 2
            || scenery.rotation < 0 || scenery.rotation > 5
            || scenery.frame < 0
            || (scenery.objectFlags & ~kSharedObjectFlagMask) != 0
            || scenery.lightDistance < 0 || scenery.lightDistance > 8
            || scenery.lightIntensity < 0 || scenery.lightIntensity > 65536) {
            return SnapshotError::InvalidSceneryState;
        }
    }

    for (const ItemSnapshot& item : snapshot.items) {
        if (!isValid(item.entityId)) {
            return SnapshotError::InvalidEntityId;
        }
        if (!entityIds.insert(item.entityId.value).second) {
            return SnapshotError::DuplicateEntityId;
        }
        bool onGround = !isValid(item.holderId);
        if (item.quantity == 0
            || item.quantity > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())
            || !hasItemDescriptor(item.itemDescriptor)
            || item.itemDescriptor.pid < 0
            || (static_cast<std::uint32_t>(item.itemDescriptor.pid) >> 24) != 0
            || item.fid < 0
            || ((static_cast<std::uint32_t>(item.fid) & 0x0F000000) >> 24) != 0
            || item.frame < 0
            || (item.objectFlags & ~kSharedObjectFlagMask) != 0
            || item.lightDistance < 0 || item.lightDistance > 8
            || item.lightIntensity < 0 || item.lightIntensity > 65536
            || (onGround && (item.quantity != 1 || !hexGridTileIsValid(item.tile) || item.elevation < 0 || item.elevation > 2))
            || (!onGround && (item.tile != -1 || item.elevation != -1 || item.holderId == item.entityId))) {
            return SnapshotError::InvalidItemState;
        }
    }

    // Validate the complete ownership graph before the engine attaches items.
    // A forward reference is legal, but dangling holders and container cycles
    // would otherwise reach recursive native inventory/owner traversal.
    std::unordered_set<std::uint32_t> inventoryRoots;
    for (const ActorSnapshot& actor : snapshot.actors) inventoryRoots.insert(actor.entityId.value);
    for (const CritterSnapshot& critter : snapshot.critters) inventoryRoots.insert(critter.entityId.value);
    // Scripts can store inventory on native scenery and doors as well.
    for (const DoorSnapshot& door : snapshot.doors) inventoryRoots.insert(door.entityId.value);
    for (const ScenerySnapshot& scenery : snapshot.scenery) inventoryRoots.insert(scenery.entityId.value);
    std::unordered_map<std::uint32_t, std::uint32_t> holders;
    for (const ItemSnapshot& item : snapshot.items) holders.emplace(item.entityId.value, item.holderId.value);
    std::unordered_map<std::uint32_t, unsigned char> ownershipState;
    for (const ItemSnapshot& item : snapshot.items) {
        std::vector<std::uint32_t> path;
        std::uint32_t current = item.entityId.value;
        while (current != 0 && inventoryRoots.count(current) == 0) {
            auto holder = holders.find(current);
            if (holder == holders.end() || ownershipState[current] == 1) return SnapshotError::InvalidItemState;
            if (ownershipState[current] == 2) break;
            ownershipState[current] = 1;
            path.push_back(current);
            current = holder->second;
        }
        for (std::uint32_t entry : path) ownershipState[entry] = 2;
    }

    std::int32_t previousEventTime = 0;
    for (const TimedEventSnapshot& event : snapshot.timedEvents) {
        if (event.time <= 0
            || event.time < previousEventTime
            || event.eventType >= 15
            || (isValid(event.ownerId) && entityIds.count(event.ownerId.value) == 0)
            || event.payloadCount != expectedTimedEventPayloadCount(event.eventType)
            || ((event.eventType == 4 || event.eventType == 12) && isValid(event.ownerId))
            || (event.eventType != 3 && event.eventType != 4 && event.eventType != 12 && !isValid(event.ownerId))) {
            return SnapshotError::InvalidTimedEventState;
        }
        if ((event.eventType == 13 || event.eventType == 14)
            && std::none_of(snapshot.actors.begin(), snapshot.actors.end(), [&](const auto& player) {
                return event.payload[0] > 0 && player.ownerId.value == static_cast<std::uint32_t>(event.payload[0]);
            })) return SnapshotError::InvalidTimedEventState;
        for (std::size_t index = event.payloadCount; index < event.payload.size(); index++) {
            if (event.payload[index] != 0) {
                return SnapshotError::InvalidTimedEventState;
            }
        }
        previousEventTime = event.time;
    }

    const auto& story = snapshot.story;
    if (static_cast<std::uint32_t>(story.kind) > 2 || story.movie < 0 || story.movie >= 14
        || (story.flags & ~15u) != 0 || story.slides.size() > 10 || story.completed.size() > snapshot.actors.size()
        || (story.active && story.revision == 0)
        || (story.revision == 0 && (!story.slides.empty() || !story.completed.empty())))
        return SnapshotError::InvalidDialogueState;
    if (story.revision != 0 && ((story.kind == StoryPresentationKind::Finale && story.movie != 8 && story.movie != 9)
        || (story.kind != StoryPresentationKind::Slides && !story.slides.empty())
        || (story.kind == StoryPresentationKind::Slides && (story.movie != 0 || story.flags != 0))))
        return SnapshotError::InvalidDialogueState;
    for (auto slide : story.slides) {
        constexpr int narrationIds[] = { 10, 11, 12, 13, 15, 16, 18, 19, 20, 21, 22, 23, 24, 25, 27, 28, 29, 32, 34, 35, 36, 37, 40 };
        if (std::find(std::begin(narrationIds), std::end(narrationIds), slide) == std::end(narrationIds))
            return SnapshotError::InvalidDialogueState;
    }
    std::vector<PlayerId> completedPlayers;
    for (auto player : story.completed) {
        if (std::find(completedPlayers.begin(), completedPlayers.end(), player) != completedPlayers.end()
            || std::none_of(snapshot.actors.begin(), snapshot.actors.end(),
                [&](const auto& actor) { return actor.ownerId == player; }))
            return SnapshotError::InvalidDialogueState;
        completedPlayers.push_back(player);
    }
    std::size_t payloadSize = kSnapshotPayloadHeaderSize
        + snapshot.actors.size() * kActorSnapshotSize
        + snapshot.critters.size() * kCritterSnapshotSize
        + snapshot.doors.size() * kDoorSnapshotSize
        + snapshot.scenery.size() * kScenerySnapshotSize
        + snapshot.items.size() * kItemSnapshotSize
        + (snapshot.gameGlobalVariables.size()
              + snapshot.mapGlobalVariables.size()
              + snapshot.mapLocalVariables.size())
            * sizeof(std::uint32_t)
        + snapshot.timedEvents.size() * kTimedEventSnapshotSize
        + kWorldMapSnapshotSize
        + kWorldMapTravelSnapshotSize
        + kCombatStateBaseSize
        + snapshot.combat.initiative.size() * 8
        + dialogueSnapshotSize(snapshot)
        + sharedActivitySnapshotSize(snapshot)
        + directTradeSnapshotSize(snapshot)
        + storySnapshotSize(snapshot);
    if (payloadSize > kMaxSnapshotPayloadSize) {
        return SnapshotError::PayloadTooLarge;
    }

    return SnapshotError::None;
}

SnapshotError encodeSnapshot(const WorldSnapshot& snapshot, std::vector<std::uint8_t>& packet)
{
    packet.clear();
    SnapshotError error = validateSnapshot(snapshot);
    if (error != SnapshotError::None) {
        return error;
    }

    WorldSnapshot canonical = canonicalize(snapshot);
    std::vector<std::uint8_t> payload;
    payload.reserve(kSnapshotPayloadHeaderSize
        + canonical.actors.size() * kActorSnapshotSize
        + canonical.critters.size() * kCritterSnapshotSize
        + canonical.doors.size() * kDoorSnapshotSize
        + canonical.scenery.size() * kScenerySnapshotSize
        + canonical.items.size() * kItemSnapshotSize
        + (canonical.gameGlobalVariables.size()
              + canonical.mapGlobalVariables.size()
              + canonical.mapLocalVariables.size())
            * sizeof(std::uint32_t)
        + canonical.timedEvents.size() * kTimedEventSnapshotSize
        + kWorldMapSnapshotSize
        + kWorldMapTravelSnapshotSize
        + kCombatStateBaseSize
        + canonical.combat.initiative.size() * 8
        + dialogueSnapshotSize(canonical)
        + sharedActivitySnapshotSize(canonical)
        + directTradeSnapshotSize(canonical)
        + storySnapshotSize(canonical));

    appendUint8(payload, static_cast<std::uint8_t>(canonical.phase));
    appendUint8(payload, 0);
    appendUint16(payload, 0);
    appendUint32(payload, canonical.phaseRevision);
    appendUint32(payload, static_cast<std::uint32_t>(canonical.gameTime));
    appendUint32(payload, static_cast<std::uint32_t>(canonical.mapId));
    appendUint32(payload, static_cast<std::uint32_t>(canonical.actors.size()));
    appendUint32(payload, static_cast<std::uint32_t>(canonical.critters.size()));
    appendUint32(payload, static_cast<std::uint32_t>(canonical.doors.size()));
    appendUint32(payload, static_cast<std::uint32_t>(canonical.scenery.size()));
    appendUint32(payload, static_cast<std::uint32_t>(canonical.items.size()));
    appendUint32(payload, static_cast<std::uint32_t>(canonical.gameGlobalVariables.size()));
    appendUint32(payload, static_cast<std::uint32_t>(canonical.mapGlobalVariables.size()));
    appendUint32(payload, static_cast<std::uint32_t>(canonical.mapLocalVariables.size()));
    appendUint32(payload, static_cast<std::uint32_t>(canonical.timedEvents.size()));
    for (const ActorSnapshot& actor : canonical.actors) {
        appendActor(payload, actor);
    }
    for (const CritterSnapshot& critter : canonical.critters) {
        appendCritter(payload, critter);
    }
    for (const DoorSnapshot& door : canonical.doors) {
        appendDoor(payload, door);
    }
    for (const ScenerySnapshot& scenery : canonical.scenery) {
        appendScenery(payload, scenery);
    }
    for (const ItemSnapshot& item : canonical.items) {
        appendItem(payload, item);
    }
    appendVariables(payload, canonical.gameGlobalVariables);
    appendVariables(payload, canonical.mapGlobalVariables);
    appendVariables(payload, canonical.mapLocalVariables);
    for (const TimedEventSnapshot& event : canonical.timedEvents) {
        appendTimedEvent(payload, event);
    }
    appendWorldMap(payload, canonical.worldMap);
    appendWorldMapTravel(payload, canonical.worldMapTravel);
    appendCombatTurnState(payload, canonical.combat);
    appendUint32(payload, static_cast<std::uint32_t>(canonical.combatFreeMove));
    appendDialogue(payload, canonical);
    appendSharedActivity(payload, canonical);
    appendDirectTrade(payload, canonical);
    appendStory(payload, canonical);

    std::vector<std::uint8_t> protectedBytes;
    protectedBytes.reserve(sizeof(std::uint64_t) + payload.size());
    appendUint64(protectedBytes, canonical.lastIncludedEvent.value);
    protectedBytes.insert(protectedBytes.end(), payload.begin(), payload.end());

    packet.reserve(kSnapshotProtectedOffset + protectedBytes.size());
    appendUint32(packet, kSnapshotMagic);
    appendUint16(packet, canonical.version);
    appendUint16(packet, 0);
    appendUint32(packet, static_cast<std::uint32_t>(payload.size()));
    appendUint64(packet, checksum(protectedBytes.data(), protectedBytes.size()));
    packet.insert(packet.end(), protectedBytes.begin(), protectedBytes.end());
    return SnapshotError::None;
}

SnapshotDecodeResult decodeSnapshot(const std::vector<std::uint8_t>& packet)
{
    SnapshotDecodeResult result;
    if (packet.size() < kSnapshotHeaderSize) {
        result.error = SnapshotError::PacketTooShort;
        return result;
    }

    std::size_t offset = 0;
    if (readUint32(packet, offset) != kSnapshotMagic) {
        result.error = SnapshotError::InvalidMagic;
        return result;
    }

    result.snapshot.version = readUint16(packet, offset);
    if (result.snapshot.version != kSnapshotVersion) {
        result.error = SnapshotError::UnsupportedVersion;
        return result;
    }
    if (readUint16(packet, offset) != 0) {
        result.error = SnapshotError::InvalidReservedField;
        return result;
    }

    std::uint32_t payloadSize = readUint32(packet, offset);
    if (payloadSize > kMaxSnapshotPayloadSize) {
        result.error = SnapshotError::PayloadTooLarge;
        return result;
    }
    std::uint64_t expectedChecksum = readUint64(packet, offset);
    result.snapshot.lastIncludedEvent.value = readUint64(packet, offset);

    std::size_t expectedPacketSize = kSnapshotHeaderSize + payloadSize;
    if (packet.size() < expectedPacketSize) {
        result.error = SnapshotError::TruncatedPayload;
        return result;
    }
    if (packet.size() > expectedPacketSize) {
        result.error = SnapshotError::TrailingData;
        return result;
    }
    if (checksum(packet.data() + kSnapshotProtectedOffset, sizeof(std::uint64_t) + payloadSize) != expectedChecksum) {
        result.error = SnapshotError::ChecksumMismatch;
        return result;
    }
    if (payloadSize < kSnapshotPayloadHeaderSize) {
        result.error = SnapshotError::TruncatedPayload;
        return result;
    }

    offset = kSnapshotHeaderSize;
    result.snapshot.phase = static_cast<SessionPhase>(readUint8(packet, offset));
    if (readUint8(packet, offset) != 0 || readUint16(packet, offset) != 0) {
        result.error = SnapshotError::InvalidReservedField;
        return result;
    }
    result.snapshot.phaseRevision = readUint32(packet, offset);
    result.snapshot.gameTime = static_cast<std::int32_t>(readUint32(packet, offset));
    result.snapshot.mapId = static_cast<std::int32_t>(readUint32(packet, offset));
    std::uint32_t actorCount = readUint32(packet, offset);
    std::uint32_t critterCount = readUint32(packet, offset);
    std::uint32_t doorCount = readUint32(packet, offset);
    std::uint32_t sceneryCount = readUint32(packet, offset);
    std::uint32_t itemCount = readUint32(packet, offset);
    std::uint32_t gameGlobalCount = readUint32(packet, offset);
    std::uint32_t mapGlobalCount = readUint32(packet, offset);
    std::uint32_t mapLocalCount = readUint32(packet, offset);
    std::uint32_t timedEventCount = readUint32(packet, offset);

    if (actorCount > kMaxSnapshotActors) {
        result.error = SnapshotError::TooManyActors;
        return result;
    }
    if (critterCount > kMaxSnapshotCritters) {
        result.error = SnapshotError::TooManyCritters;
        return result;
    }
    if (doorCount > kMaxSnapshotDoors) {
        result.error = SnapshotError::TooManyDoors;
        return result;
    }
    if (sceneryCount > kMaxSnapshotScenery) {
        result.error = SnapshotError::TooManyScenery;
        return result;
    }
    if (itemCount > kMaxSnapshotItems) {
        result.error = SnapshotError::TooManyItems;
        return result;
    }
    if (gameGlobalCount > kMaxSnapshotVariables
        || mapGlobalCount > kMaxSnapshotVariables
        || mapLocalCount > kMaxSnapshotVariables) {
        result.error = SnapshotError::TooManyVariables;
        return result;
    }
    if (timedEventCount > kMaxSnapshotTimedEvents) {
        result.error = SnapshotError::TooManyTimedEvents;
        return result;
    }

    std::size_t expectedPayloadSize = kSnapshotPayloadHeaderSize
        + static_cast<std::size_t>(actorCount) * kActorSnapshotSize
        + static_cast<std::size_t>(critterCount) * kCritterSnapshotSize
        + static_cast<std::size_t>(doorCount) * kDoorSnapshotSize
        + static_cast<std::size_t>(sceneryCount) * kScenerySnapshotSize
        + static_cast<std::size_t>(itemCount) * kItemSnapshotSize
        + (static_cast<std::size_t>(gameGlobalCount)
              + static_cast<std::size_t>(mapGlobalCount)
              + static_cast<std::size_t>(mapLocalCount))
            * sizeof(std::uint32_t)
        + static_cast<std::size_t>(timedEventCount) * kTimedEventSnapshotSize
        + kWorldMapSnapshotSize
        + kWorldMapTravelSnapshotSize
        + kCombatStateBaseSize;
    if (payloadSize < expectedPayloadSize) {
        result.error = SnapshotError::TruncatedPayload;
        return result;
    }
    std::size_t combatCountOffset = kSnapshotHeaderSize
        + expectedPayloadSize - 2 * sizeof(std::uint32_t);
    std::uint32_t combatCount = readUint32(packet, combatCountOffset);
    if (combatCount > kMaximumCombatInitiative
        || payloadSize < expectedPayloadSize
            + static_cast<std::size_t>(combatCount) * 8
            + kDialogueSnapshotBaseSize + 4) {
        result.error = SnapshotError::TrailingData;
        return result;
    }

    result.snapshot.actors.reserve(actorCount);
    for (std::uint32_t index = 0; index < actorCount; index++) {
        ActorSnapshot actor;
        actor.entityId.value = readUint32(packet, offset);
        actor.ownerId.value = readUint32(packet, offset);
        actor.tile = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.elevation = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.rotation = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.hitPoints = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.actionPoints = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.combatResults = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.fid = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.frame = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.objectFlags = readUint32(packet, offset);
        actor.lightDistance = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.lightIntensity = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.combatManeuver = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.damageLastTurn = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.team = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.whoHitMeId.value = readUint32(packet, offset);
        readCharacterBuild(packet, offset, actor.build);
        actor.poison = static_cast<std::int32_t>(readUint32(packet, offset));
        actor.radiation = static_cast<std::int32_t>(readUint32(packet, offset));
        const std::size_t nameLength = readUint8(packet, offset);
        if (nameLength == 0 || nameLength > kCharacterNameMaxLength
            || std::any_of(packet.begin() + offset + nameLength,
                packet.begin() + offset + kCharacterNameMaxLength,
                [](std::uint8_t byte) { return byte != 0; })) {
            result.error = SnapshotError::InvalidActorState;
            return result;
        }
        actor.name.assign(packet.begin() + offset, packet.begin() + offset + nameLength);
        offset += kCharacterNameMaxLength;
        if (!validateActorName(actor.name)) {
            result.error = SnapshotError::InvalidActorState;
            return result;
        }
        result.snapshot.actors.push_back(actor);
    }

    result.snapshot.critters.reserve(critterCount);
    for (std::uint32_t index = 0; index < critterCount; index++) {
        CritterSnapshot critter;
        critter.entityId.value = readUint32(packet, offset);
        critter.pid = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.tile = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.elevation = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.rotation = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.hitPoints = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.actionPoints = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.combatResults = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.team = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.fid = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.frame = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.objectFlags = readUint32(packet, offset);
        critter.lightDistance = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.lightIntensity = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.combatManeuver = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.damageLastTurn = static_cast<std::int32_t>(readUint32(packet, offset));
        critter.whoHitMeId.value = readUint32(packet, offset);
        auto partyMember = readUint32(packet, offset);
        if (partyMember > 1) {
            result.error = SnapshotError::InvalidCritterState;
            return result;
        }
        critter.partyMember = partyMember != 0;
        result.snapshot.critters.push_back(critter);
    }

    result.snapshot.doors.reserve(doorCount);
    for (std::uint32_t index = 0; index < doorCount; index++) {
        DoorSnapshot door;
        door.entityId.value = readUint32(packet, offset);
        std::uint8_t open = readUint8(packet, offset);
        std::uint8_t locked = readUint8(packet, offset);
        if (open > 1 || locked > 1 || readUint16(packet, offset) != 0) {
            result.error = SnapshotError::InvalidDoorState;
            return result;
        }
        door.open = open != 0;
        door.locked = locked != 0;
        door.frame = static_cast<std::int32_t>(readUint32(packet, offset));
        door.pid = static_cast<std::int32_t>(readUint32(packet, offset));
        door.fid = static_cast<std::int32_t>(readUint32(packet, offset));
        door.tile = static_cast<std::int32_t>(readUint32(packet, offset));
        door.elevation = static_cast<std::int32_t>(readUint32(packet, offset));
        door.rotation = static_cast<std::int32_t>(readUint32(packet, offset));
        result.snapshot.doors.push_back(door);
    }

    result.snapshot.scenery.reserve(sceneryCount);
    for (std::uint32_t index = 0; index < sceneryCount; index++) {
        ScenerySnapshot scenery;
        scenery.entityId.value = readUint32(packet, offset);
        scenery.pid = static_cast<std::int32_t>(readUint32(packet, offset));
        scenery.fid = static_cast<std::int32_t>(readUint32(packet, offset));
        scenery.tile = static_cast<std::int32_t>(readUint32(packet, offset));
        scenery.elevation = static_cast<std::int32_t>(readUint32(packet, offset));
        scenery.rotation = static_cast<std::int32_t>(readUint32(packet, offset));
        scenery.frame = static_cast<std::int32_t>(readUint32(packet, offset));
        scenery.objectFlags = readUint32(packet, offset);
        scenery.lightDistance = static_cast<std::int32_t>(readUint32(packet, offset));
        scenery.lightIntensity = static_cast<std::int32_t>(readUint32(packet, offset));
        scenery.data0 = static_cast<std::int32_t>(readUint32(packet, offset));
        scenery.data1 = static_cast<std::int32_t>(readUint32(packet, offset));
        result.snapshot.scenery.push_back(scenery);
    }

    result.snapshot.items.reserve(itemCount);
    for (std::uint32_t index = 0; index < itemCount; index++) {
        ItemSnapshot item;
        item.entityId.value = readUint32(packet, offset);
        item.holderId.value = readUint32(packet, offset);
        item.tile = static_cast<std::int32_t>(readUint32(packet, offset));
        item.elevation = static_cast<std::int32_t>(readUint32(packet, offset));
        item.quantity = readUint32(packet, offset);
        item.itemDescriptor.pid = static_cast<std::int32_t>(readUint32(packet, offset));
        item.itemDescriptor.extendedFlags = static_cast<std::int32_t>(readUint32(packet, offset));
        item.itemDescriptor.data0 = static_cast<std::int32_t>(readUint32(packet, offset));
        item.itemDescriptor.data1 = static_cast<std::int32_t>(readUint32(packet, offset));
        item.fid = static_cast<std::int32_t>(readUint32(packet, offset));
        item.frame = static_cast<std::int32_t>(readUint32(packet, offset));
        item.objectFlags = readUint32(packet, offset);
        item.lightDistance = static_cast<std::int32_t>(readUint32(packet, offset));
        item.lightIntensity = static_cast<std::int32_t>(readUint32(packet, offset));
        result.snapshot.items.push_back(item);
    }

    result.snapshot.gameGlobalVariables.reserve(gameGlobalCount);
    for (std::uint32_t index = 0; index < gameGlobalCount; index++) {
        result.snapshot.gameGlobalVariables.push_back(static_cast<std::int32_t>(readUint32(packet, offset)));
    }
    result.snapshot.mapGlobalVariables.reserve(mapGlobalCount);
    for (std::uint32_t index = 0; index < mapGlobalCount; index++) {
        result.snapshot.mapGlobalVariables.push_back(static_cast<std::int32_t>(readUint32(packet, offset)));
    }
    result.snapshot.mapLocalVariables.reserve(mapLocalCount);
    for (std::uint32_t index = 0; index < mapLocalCount; index++) {
        result.snapshot.mapLocalVariables.push_back(static_cast<std::int32_t>(readUint32(packet, offset)));
    }
    result.snapshot.timedEvents.reserve(timedEventCount);
    for (std::uint32_t index = 0; index < timedEventCount; index++) {
        TimedEventSnapshot event;
        event.time = static_cast<std::int32_t>(readUint32(packet, offset));
        event.eventType = readUint8(packet, offset);
        event.payloadCount = readUint8(packet, offset);
        if (readUint16(packet, offset) != 0) {
            result.error = SnapshotError::InvalidReservedField;
            return result;
        }
        event.ownerId.value = readUint32(packet, offset);
        for (std::int32_t& value : event.payload) {
            value = static_cast<std::int32_t>(readUint32(packet, offset));
        }
        result.snapshot.timedEvents.push_back(event);
    }
    WorldMapState& worldMap = result.snapshot.worldMap;
    std::copy_n(packet.begin() + offset, worldMap.grid.size(), worldMap.grid.begin());
    offset += worldMap.grid.size();
    std::copy_n(packet.begin() + offset, worldMap.knownTownEntrances.size(), worldMap.knownTownEntrances.begin());
    offset += worldMap.knownTownEntrances.size();
    worldMap.firstVisits = static_cast<std::int32_t>(readUint32(packet, offset));
    worldMap.specialEncounters = static_cast<std::int32_t>(readUint32(packet, offset));
    worldMap.town = static_cast<std::int32_t>(readUint32(packet, offset));
    worldMap.section = static_cast<std::int32_t>(readUint32(packet, offset));
    worldMap.x = static_cast<std::int32_t>(readUint32(packet, offset));
    worldMap.y = static_cast<std::int32_t>(readUint32(packet, offset));
    WorldMapTravelSnapshot& travel = result.snapshot.worldMapTravel;
    travel.proposerActorId.value = readUint32(packet, offset);
    travel.controllerActorId.value = readUint32(packet, offset);
    travel.stage = static_cast<WorldMapTravelStage>(readUint32(packet, offset));
    travel.targetX = static_cast<std::int32_t>(readUint32(packet, offset));
    travel.targetY = static_cast<std::int32_t>(readUint32(packet, offset));
    WorldMapTravelProgress& progress = travel.progress;
    std::uint32_t active = readUint32(packet, offset);
    progress.active = active == 1;
    progress.targetX = static_cast<std::int32_t>(readUint32(packet, offset));
    progress.targetY = static_cast<std::int32_t>(readUint32(packet, offset));
    progress.deltaX = static_cast<std::int32_t>(readUint32(packet, offset));
    progress.deltaY = static_cast<std::int32_t>(readUint32(packet, offset));
    progress.lineError = static_cast<std::int32_t>(readUint32(packet, offset));
    progress.lineIndex = static_cast<std::int32_t>(readUint32(packet, offset));
    progress.xIncrement = static_cast<std::int32_t>(readUint32(packet, offset));
    progress.yIncrement = static_cast<std::int32_t>(readUint32(packet, offset));
    progress.moveCounter = static_cast<std::int32_t>(readUint32(packet, offset));
    progress.visualCounter = static_cast<std::int32_t>(readUint32(packet, offset));
    progress.miles = static_cast<std::int32_t>(readUint32(packet, offset));
    progress.dayLength = static_cast<std::int32_t>(readUint32(packet, offset));
    progress.timeAdder = static_cast<std::int32_t>(readUint32(packet, offset));
    if (active > 1) {
        result.error = SnapshotError::InvalidWorldMapTravelState;
        return result;
    }

    CombatTurnState& combat = result.snapshot.combat;
    combat.revision = readUint64(packet, offset);
    combat.round = readUint64(packet, offset);
    combat.activeIndex = readUint32(packet, offset);
    combat.remainingMilliseconds = readUint32(packet, offset);
    if (readUint32(packet, offset) != combatCount) {
        result.error = SnapshotError::InvalidCombatState;
        return result;
    }
    for (std::uint32_t index = 0; index < combatCount; index++) {
        combat.initiative.push_back({
            EntityId { readUint32(packet, offset) },
            PlayerId { readUint32(packet, offset) },
        });
    }
    result.snapshot.combatFreeMove = static_cast<std::int32_t>(readUint32(packet, offset));
    result.snapshot.dialogueActorId.value = readUint32(packet, offset);
    std::uint32_t dialoguePresent = readUint32(packet, offset);
    if (dialoguePresent > 1) {
        result.error = SnapshotError::InvalidDialogueState;
        return result;
    }
    if (dialoguePresent != 0) {
        if (offset + 20 > packet.size()) {
            result.error = SnapshotError::TruncatedPayload;
            return result;
        }
        DialoguePresentationEvent presentation;
        presentation.actorId = result.snapshot.dialogueActorId;
        presentation.targetId.value = readUint32(packet, offset);
        presentation.revision = readUint64(packet, offset);
        presentation.policy = readUint8(packet, offset);
        std::uint8_t optionCount = readUint8(packet, offset);
        std::uint16_t replyLength = readUint16(packet, offset);
        std::uint8_t ballotCount = readUint8(packet, offset);
        if (readUint8(packet, offset) != 0 || readUint16(packet, offset) != 0
            || optionCount == 0 || optionCount > kMaximumDialogueOptions
            || replyLength == 0 || replyLength > 899
            || ballotCount == 0 || ballotCount > kMaximumTransitionPlayers
            || offset + replyLength > packet.size()) {
            result.error = SnapshotError::InvalidDialogueState;
            return result;
        }
        presentation.reply.assign(packet.begin() + offset,
            packet.begin() + offset + replyLength);
        offset += replyLength;
        for (std::uint8_t index = 0; index < optionCount; index++) {
            if (offset + 2 > packet.size()) {
                result.error = SnapshotError::TruncatedPayload;
                return result;
            }
            std::uint16_t length = readUint16(packet, offset);
            if (length == 0 || length > 899 || offset + length > packet.size()) {
                result.error = SnapshotError::InvalidDialogueState;
                return result;
            }
            presentation.options.emplace_back(packet.begin() + offset,
                packet.begin() + offset + length);
            offset += length;
        }
        for (std::uint8_t index = 0; index < ballotCount; index++) {
            if (offset + 8 > packet.size()) {
                result.error = SnapshotError::TruncatedPayload;
                return result;
            }
            DialogueBallot ballot;
            ballot.playerId.value = readUint32(packet, offset);
            std::uint8_t choice = readUint8(packet, offset);
            std::uint8_t connected = readUint8(packet, offset);
            if (readUint16(packet, offset) != 0 || connected > 1
                || (choice != 255 && choice >= optionCount)) {
                result.error = SnapshotError::InvalidDialogueState;
                return result;
            }
            if (choice != 255) ballot.option = choice;
            ballot.connected = connected != 0;
            result.snapshot.dialogueBallots.push_back(ballot);
        }
        result.snapshot.dialoguePresentation = std::move(presentation);
    }
    if (offset + 4 > packet.size()) {
        result.error = SnapshotError::TruncatedPayload;
        return result;
    }
    std::uint32_t activityCount = readUint32(packet, offset);
    if (activityCount > kMaximumSharedActivityEntries) {
        result.error = SnapshotError::InvalidDialogueState;
        return result;
    }
    for (std::uint32_t index = 0; index < activityCount; index++) {
        if (offset + 24 > packet.size()) {
            result.error = SnapshotError::TruncatedPayload;
            return result;
        }
        SharedActivityEntry entry;
        entry.id = readUint64(packet, offset);
        entry.sourceId.value = readUint32(packet, offset);
        entry.kind = static_cast<SharedActivityKind>(readUint8(packet, offset));
        std::uint8_t nameLength = readUint8(packet, offset);
        std::uint16_t textLength = readUint16(packet, offset);
        entry.subject = static_cast<std::int32_t>(readUint32(packet, offset));
        entry.value = static_cast<std::int32_t>(readUint32(packet, offset));
        if (nameLength == 0 || nameLength > 32 || textLength == 0
            || textLength > 160
            || offset + nameLength + textLength > packet.size()) {
            result.error = SnapshotError::InvalidDialogueState;
            return result;
        }
        entry.sourceName.assign(packet.begin() + offset,
            packet.begin() + offset + nameLength);
        offset += nameLength;
        entry.text.assign(packet.begin() + offset,
            packet.begin() + offset + textLength);
        offset += textLength;
        result.snapshot.sharedActivity.push_back(std::move(entry));
    }
    if (offset + 4 > packet.size()) {
        result.error = SnapshotError::TruncatedPayload;
        return result;
    }
    std::uint32_t hasTrade = readUint32(packet, offset);
    if (hasTrade > 1) {
        result.error = SnapshotError::InvalidTradeState;
        return result;
    }
    if (hasTrade != 0) {
        if (offset + 68 > packet.size()) {
            result.error = SnapshotError::TruncatedPayload;
            return result;
        }
        DirectTradeState trade;
        trade.tradeId = readUint64(packet, offset);
        trade.revision = readUint64(packet, offset);
        trade.status = static_cast<DirectTradeStatus>(readUint8(packet, offset));
        if (readUint8(packet, offset) != 2 || readUint16(packet, offset) != 0) {
            result.error = SnapshotError::InvalidTradeState;
            return result;
        }
        for (DirectTradeParticipant& participant : trade.participants) {
            participant.playerId.value = readUint32(packet, offset);
            participant.actorId.value = readUint32(packet, offset);
            std::uint64_t confirmation = readUint64(packet, offset);
            if (confirmation != 0) participant.confirmedRevision = confirmation;
            participant.offer.caps = readUint32(packet, offset);
            std::uint16_t itemCount = readUint16(packet, offset);
            if (readUint16(packet, offset) != 0
                || itemCount > kMaximumDirectTradeItemsPerPlayer
                || offset + static_cast<std::size_t>(itemCount) * 8
                    > packet.size()) {
                result.error = SnapshotError::InvalidTradeState;
                return result;
            }
            for (std::uint16_t index = 0; index < itemCount; index++) {
                participant.offer.items.push_back(DirectTradeItemOffer {
                    EntityId { readUint32(packet, offset) },
                    readUint32(packet, offset),
                });
            }
        }
        result.snapshot.directTrade = std::move(trade);
    }
    if (packet.size() - offset < 32) {
        result.error = SnapshotError::TruncatedPayload;
        return result;
    }
    auto& story = result.snapshot.story;
    story.revision = readUint64(packet, offset);
    auto storyActive = readUint32(packet, offset);
    story.active = storyActive != 0;
    story.kind = static_cast<StoryPresentationKind>(readUint32(packet, offset));
    story.movie = static_cast<std::int32_t>(readUint32(packet, offset));
    story.flags = readUint32(packet, offset);
    auto slides = readUint32(packet, offset);
    auto completed = readUint32(packet, offset);
    if (storyActive > 1 || slides > 10 || completed > kMaxSnapshotActors) {
        result.error = SnapshotError::InvalidDialogueState;
        return result;
    }
    if (packet.size() - offset < 4 * (slides + completed)) {
        result.error = SnapshotError::TruncatedPayload;
        return result;
    }
    for (std::uint32_t index = 0; index < slides; ++index)
        story.slides.push_back(static_cast<std::int32_t>(readUint32(packet, offset)));
    for (std::uint32_t index = 0; index < completed; ++index)
        story.completed.push_back(PlayerId { readUint32(packet, offset) });
    if (offset != packet.size()) {
        result.error = SnapshotError::TrailingData;
        return result;
    }

    result.error = validateSnapshot(result.snapshot);
    if (result.error == SnapshotError::None) {
        result.snapshot = canonicalize(result.snapshot);
    }
    return result;
}

SnapshotDigestResult computeSnapshotDigest(const WorldSnapshot& snapshot)
{
    SnapshotDigestResult result;
    result.error = validateSnapshot(snapshot);
    if (result.error != SnapshotError::None) {
        return result;
    }

    WorldSnapshot canonical = canonicalize(snapshot);

    std::vector<std::uint8_t> sessionBytes;
    appendUint16(sessionBytes, canonical.version);
    appendUint64(sessionBytes, canonical.lastIncludedEvent.value);
    appendUint8(sessionBytes, static_cast<std::uint8_t>(canonical.phase));
    appendUint32(sessionBytes, canonical.phaseRevision);
    appendUint32(sessionBytes, static_cast<std::uint32_t>(canonical.gameTime));
    appendUint32(sessionBytes, static_cast<std::uint32_t>(canonical.mapId));
    CombatTurnState digestCombat = canonical.combat;
    // Deadlines are host-monotonic and drift between state captures. The
    // authoritative identity/order/revision, not the UI countdown, is state.
    digestCombat.remainingMilliseconds = 0;
    appendCombatTurnState(sessionBytes, digestCombat);
    appendUint32(sessionBytes, static_cast<std::uint32_t>(canonical.combatFreeMove));
    appendDialogue(sessionBytes, canonical);
    appendSharedActivity(sessionBytes, canonical);
    appendDirectTrade(sessionBytes, canonical);
    appendStory(sessionBytes, canonical);
    result.digest.session = digestBytes(sessionBytes);

    std::vector<std::uint8_t> actorBytes;
    appendUint32(actorBytes, static_cast<std::uint32_t>(canonical.actors.size()));
    for (const ActorSnapshot& actor : canonical.actors) {
        appendActor(actorBytes, actor);
    }
    result.digest.actors = digestBytes(actorBytes);

    std::vector<std::uint8_t> critterBytes;
    appendUint32(critterBytes, static_cast<std::uint32_t>(canonical.critters.size()));
    for (const CritterSnapshot& critter : canonical.critters) {
        appendCritter(critterBytes, critter);
    }
    result.digest.critters = digestBytes(critterBytes);

    std::vector<std::uint8_t> doorBytes;
    appendUint32(doorBytes, static_cast<std::uint32_t>(canonical.doors.size()));
    for (const DoorSnapshot& door : canonical.doors) {
        appendDoor(doorBytes, door);
    }
    result.digest.doors = digestBytes(doorBytes);

    std::vector<std::uint8_t> sceneryBytes;
    appendUint32(sceneryBytes, static_cast<std::uint32_t>(canonical.scenery.size()));
    for (const ScenerySnapshot& scenery : canonical.scenery) {
        appendScenery(sceneryBytes, scenery);
    }
    result.digest.scenery = digestBytes(sceneryBytes);

    std::vector<std::uint8_t> itemBytes;
    appendUint32(itemBytes, static_cast<std::uint32_t>(canonical.items.size()));
    for (const ItemSnapshot& item : canonical.items) {
        appendItem(itemBytes, item);
    }
    result.digest.items = digestBytes(itemBytes);

    std::vector<std::uint8_t> globalBytes;
    appendUint32(globalBytes, static_cast<std::uint32_t>(canonical.gameGlobalVariables.size()));
    appendVariables(globalBytes, canonical.gameGlobalVariables);
    result.digest.globals = digestBytes(globalBytes);

    std::vector<std::uint8_t> mapVariableBytes;
    appendUint32(mapVariableBytes, static_cast<std::uint32_t>(canonical.mapGlobalVariables.size()));
    appendVariables(mapVariableBytes, canonical.mapGlobalVariables);
    appendUint32(mapVariableBytes, static_cast<std::uint32_t>(canonical.mapLocalVariables.size()));
    appendVariables(mapVariableBytes, canonical.mapLocalVariables);
    result.digest.mapVariables = digestBytes(mapVariableBytes);

    std::vector<std::uint8_t> timedEventBytes;
    appendUint32(timedEventBytes, static_cast<std::uint32_t>(canonical.timedEvents.size()));
    for (const TimedEventSnapshot& event : canonical.timedEvents) {
        appendTimedEvent(timedEventBytes, event);
    }
    result.digest.timedEvents = digestBytes(timedEventBytes);

    std::vector<std::uint8_t> worldMapBytes;
    worldMapBytes.reserve(kWorldMapSnapshotSize + kWorldMapTravelSnapshotSize);
    appendWorldMap(worldMapBytes, canonical.worldMap);
    appendWorldMapTravel(worldMapBytes, canonical.worldMapTravel);
    result.digest.worldMap = digestBytes(worldMapBytes);

    std::vector<std::uint8_t> overallBytes;
    appendUint64(overallBytes, result.digest.session);
    appendUint64(overallBytes, result.digest.actors);
    appendUint64(overallBytes, result.digest.critters);
    appendUint64(overallBytes, result.digest.doors);
    appendUint64(overallBytes, result.digest.scenery);
    appendUint64(overallBytes, result.digest.items);
    appendUint64(overallBytes, result.digest.globals);
    appendUint64(overallBytes, result.digest.mapVariables);
    appendUint64(overallBytes, result.digest.timedEvents);
    appendUint64(overallBytes, result.digest.worldMap);
    result.digest.overall = digestBytes(overallBytes);
    return result;
}

SnapshotSection firstDivergentSection(const SectionedStateDigest& expected, const SectionedStateDigest& actual)
{
    if (expected.session != actual.session) {
        return SnapshotSection::Session;
    }
    if (expected.actors != actual.actors) {
        return SnapshotSection::Actors;
    }
    if (expected.critters != actual.critters) {
        return SnapshotSection::Critters;
    }
    if (expected.doors != actual.doors) {
        return SnapshotSection::Doors;
    }
    if (expected.scenery != actual.scenery) {
        return SnapshotSection::Scenery;
    }
    if (expected.items != actual.items) {
        return SnapshotSection::Items;
    }
    if (expected.globals != actual.globals) {
        return SnapshotSection::Globals;
    }
    if (expected.mapVariables != actual.mapVariables) {
        return SnapshotSection::MapVariables;
    }
    if (expected.timedEvents != actual.timedEvents) {
        return SnapshotSection::TimedEvents;
    }
    if (expected.worldMap != actual.worldMap) {
        return SnapshotSection::WorldMap;
    }
    return SnapshotSection::None;
}

SnapshotError SnapshotReplica::apply(const WorldSnapshot& snapshot)
{
    SnapshotError error = validateSnapshot(snapshot);
    if (error != SnapshotError::None) {
        return error;
    }

    _state = canonicalize(snapshot);
    _hasState = true;
    return SnapshotError::None;
}

bool SnapshotReplica::hasState() const
{
    return _hasState;
}

const WorldSnapshot& SnapshotReplica::state() const
{
    return _state;
}

SnapshotDigestResult SnapshotReplica::digest() const
{
    return computeSnapshotDigest(_state);
}

void SnapshotReplica::clear()
{
    _state = {};
    _hasState = false;
}

} // namespace multiplayer
} // namespace fallout

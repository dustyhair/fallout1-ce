#ifndef FALLOUT_MULTIPLAYER_TYPES_H_
#define FALLOUT_MULTIPLAYER_TYPES_H_

#include <algorithm>
#include <array>
#include "game/perk_defs.h"
#include "game/skill_defs.h"
#include "game/trait.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace fallout {
namespace multiplayer {

struct PlayerId {
    std::uint32_t value = 0;
};

constexpr PlayerId kHostPlayerId { 1 };
constexpr PlayerId kGuestPlayerId { 2 };
constexpr std::size_t kMaximumSessionPlayers = 4;

constexpr bool isSessionPlayerId(PlayerId id)
{
    return id.value >= 1 && id.value <= kMaximumSessionPlayers;
}

constexpr bool isValid(PlayerId id)
{
    return id.value != 0;
}

constexpr bool operator==(PlayerId lhs, PlayerId rhs)
{
    return lhs.value == rhs.value;
}

constexpr bool operator!=(PlayerId lhs, PlayerId rhs)
{
    return !(lhs == rhs);
}

struct PlayerIdHash {
    std::size_t operator()(PlayerId id) const
    {
        return static_cast<std::size_t>(id.value);
    }
};

struct EntityId {
    std::uint32_t value = 0;
};

constexpr bool isValid(EntityId id)
{
    return id.value != 0;
}

constexpr bool operator==(EntityId lhs, EntityId rhs)
{
    return lhs.value == rhs.value;
}

constexpr bool operator!=(EntityId lhs, EntityId rhs)
{
    return !(lhs == rhs);
}

struct EntityIdHash {
    std::size_t operator()(EntityId id) const
    {
        return static_cast<std::size_t>(id.value);
    }
};

struct SessionId {
    std::uint64_t value = 0;
};

constexpr bool operator==(SessionId lhs, SessionId rhs)
{
    return lhs.value == rhs.value;
}

constexpr bool operator!=(SessionId lhs, SessionId rhs)
{
    return !(lhs == rhs);
}

struct CommandSequence {
    std::uint64_t value = 0;
};

constexpr bool operator==(CommandSequence lhs, CommandSequence rhs)
{
    return lhs.value == rhs.value;
}

constexpr bool operator!=(CommandSequence lhs, CommandSequence rhs)
{
    return !(lhs == rhs);
}

struct EventSequence {
    std::uint64_t value = 0;
};

constexpr bool operator==(EventSequence lhs, EventSequence rhs)
{
    return lhs.value == rhs.value;
}

constexpr bool operator!=(EventSequence lhs, EventSequence rhs)
{
    return !(lhs == rhs);
}

enum class SessionPhase : std::uint8_t {
    Lobby = 1,
    Loading = 2,
    Exploration = 3,
    Combat = 4,
    Dialogue = 5,
    Transition = 6,
    Ending = 7,
};

enum class SharedModalKind : std::uint8_t {
    Dialogue = 1,
    Barter = 2,
    Rest = 3,
    Elevator = 4,
    WorldMap = 5,
    Theft = 6,
};

constexpr bool isValid(SharedModalKind kind)
{
    return kind >= SharedModalKind::Dialogue && kind <= SharedModalKind::Theft;
}

constexpr SessionPhase sharedModalPhase(SharedModalKind kind)
{
    if (kind == SharedModalKind::Theft) return SessionPhase::Exploration;
    return kind == SharedModalKind::Dialogue || kind == SharedModalKind::Barter
        ? SessionPhase::Dialogue
        : SessionPhase::Transition;
}

struct MoveCommand {
    std::int32_t destinationTile = -1;
    std::int32_t elevation = -1;
    bool running = false;
};

struct FaceCommand {
    std::int32_t rotation = 0;
};

struct InteractCommand {
    EntityId targetId;
    std::uint64_t turnRevision = 0;
};

struct PickupCommand {
    EntityId targetId;
    std::uint64_t turnRevision = 0;
};

struct LootCommand {
    EntityId targetId;
    std::uint64_t turnRevision = 0;
    bool targetChange = false;
};

// These values intentionally match Fallout's Skill enum. Only targeted,
// exploration-safe skills belong in the multiplayer command surface.
enum class ExplorationSkill : std::int32_t {
    FirstAid = 6,
    Doctor = 7,
    Sneak = 8,
    Lockpick = 9,
    Steal = 10,
    Traps = 11,
    Science = 12,
    Repair = 13,
};

constexpr bool isValid(ExplorationSkill skill)
{
    switch (skill) {
    case ExplorationSkill::FirstAid:
    case ExplorationSkill::Doctor:
    case ExplorationSkill::Sneak:
    case ExplorationSkill::Lockpick:
    case ExplorationSkill::Steal:
    case ExplorationSkill::Traps:
    case ExplorationSkill::Science:
    case ExplorationSkill::Repair:
        return true;
    }
    return false;
}

struct UseSkillCommand {
    EntityId targetId;
    ExplorationSkill skill = ExplorationSkill::FirstAid;
    std::uint64_t turnRevision = 0; // Combat supports only self-targeted Sneak.
};

struct UseItemOnCommand {
    EntityId itemId;
    EntityId targetId;
};

struct ElevatorCommand {
    std::int32_t elevatorType = -1;
    std::int32_t destinationLevel = -1;
};

struct ExitGridCommand {
    EntityId exitId;
};

struct SceneryTransitionCommand {
    EntityId transitionId;
};

// Positive values are fixed minutes; zero withdraws consent. Negative values
// preserve the Pip-Boy choice until the host resolves it at unanimous consent.
constexpr std::int32_t kRestUntilMorning = -1;
constexpr std::int32_t kRestUntilNoon = -2;
constexpr std::int32_t kRestUntilEvening = -3;
constexpr std::int32_t kRestUntilMidnight = -4;
constexpr std::int32_t kRestUntilHealed = -5;
struct RestCommand {
    std::int32_t minutes = 0;
};

constexpr bool isValidRestMinutes(std::int32_t minutes)
{
    return (minutes >= kRestUntilHealed && minutes <= 0)
        || minutes == 10 || minutes == 30
        || (minutes >= 60 && minutes <= 360 && minutes % 60 == 0);
}

// Returns 1..1440 minutes. Selecting the current hour means the next day.
constexpr int restMinutesUntilHour(std::int32_t choice, int gameHour)
{
    int target = choice == kRestUntilMorning ? 6
        : choice == kRestUntilNoon ? 12
        : choice == kRestUntilEvening ? 18
        : choice == kRestUntilMidnight ? 0
        : -1;
    int currentHour = gameHour / 100;
    int currentMinute = gameHour % 100;
    if (target < 0 || currentHour < 0 || currentHour >= 24
        || currentMinute < 0 || currentMinute >= 60) {
        return 0;
    }
    int minutes = (target * 60 - currentHour * 60 - currentMinute + 1440) % 1440;
    return minutes == 0 ? 1440 : minutes;
}

constexpr const char* restChoiceName(std::int32_t choice)
{
    return choice == kRestUntilMorning ? "until_morning"
        : choice == kRestUntilNoon ? "until_noon"
        : choice == kRestUntilEvening ? "until_evening"
        : choice == kRestUntilMidnight ? "until_midnight"
        : choice == kRestUntilHealed ? "until_healed"
        : "fixed";
}

struct ItemDescriptor {
    std::int32_t pid = -1;
    std::int32_t extendedFlags = 0;
    std::int32_t data0 = 0;
    std::int32_t data1 = 0;
};

constexpr std::size_t kMaximumDirectTradeItemsPerPlayer = 64;

struct DirectTradeItemOffer {
    EntityId itemId;
    std::uint32_t quantity = 0;
};

bool operator==(const DirectTradeItemOffer& lhs,
    const DirectTradeItemOffer& rhs);

struct DirectTradeOffer {
    std::vector<DirectTradeItemOffer> items;
    std::uint32_t caps = 0;
};

bool operator==(const DirectTradeOffer& lhs, const DirectTradeOffer& rhs);

struct DirectTradeParticipant {
    PlayerId playerId;
    EntityId actorId;
    DirectTradeOffer offer;
    std::optional<std::uint64_t> confirmedRevision;
};

enum class DirectTradeStatus : std::uint8_t {
    Inactive = 0,
    Negotiating = 1,
    ReadyToCommit = 2,
    Committed = 3,
    Cancelled = 4,
};

struct DirectTradeState {
    std::uint64_t tradeId = 0;
    std::uint64_t revision = 0;
    DirectTradeStatus status = DirectTradeStatus::Inactive;
    std::array<DirectTradeParticipant, 2> participants;
};

struct DirectTradeLeg {
    PlayerId sourcePlayerId;
    EntityId sourceActorId;
    PlayerId destinationPlayerId;
    EntityId destinationActorId;
    DirectTradeOffer offer;
};

struct DirectTradeCommitPlan {
    std::uint64_t tradeId = 0;
    std::uint64_t revision = 0;
    std::array<DirectTradeLeg, 2> legs;
};

enum class DirectTradeAction : std::uint8_t {
    Begin = 1,
    SetOffer = 2,
    Confirm = 3,
    Cancel = 4,
};

struct DirectTradeCommand {
    DirectTradeAction action = DirectTradeAction::Begin;
    std::uint64_t tradeId = 0;
    std::uint64_t revision = 0;
    PlayerId otherPlayerId;
    EntityId otherActorId;
    DirectTradeOffer offer;
};

enum class NpcBarterAction : std::uint8_t { Begin = 1, Offer = 2, Accept = 3, Cancel = 4 };
enum class NpcBarterStatus : std::uint8_t { Negotiating = 1, Rejected = 2, Committed = 3, Cancelled = 4 };

struct NpcBarterCommand {
    NpcBarterAction action = NpcBarterAction::Begin;
    EntityId sellerId;
    std::uint64_t revision = 0;
    DirectTradeOffer buyerOffer;
    DirectTradeOffer sellerOffer;
};

struct NpcBarterState {
    EntityId buyerId;
    EntityId sellerId;
    std::uint64_t revision = 0;
    NpcBarterStatus status = NpcBarterStatus::Negotiating;
    DirectTradeOffer buyerOffer;
    DirectTradeOffer sellerOffer;
    std::uint32_t offeredValue = 0;
    std::uint32_t askingValue = 0;
};

inline bool isValidBarterOffer(const DirectTradeOffer& offer)
{
    if (offer.caps > INT32_MAX || offer.items.size() > kMaximumDirectTradeItemsPerPlayer) return false;
    std::uint32_t previous = 0;
    for (const auto& item : offer.items) {
        if (item.itemId.value <= previous || item.quantity == 0 || item.quantity > INT32_MAX) return false;
        previous = item.itemId.value;
    }
    return true;
}

inline bool isValid(const NpcBarterCommand& command)
{
    if (command.action < NpcBarterAction::Begin || command.action > NpcBarterAction::Cancel
        || !isValid(command.sellerId) || !isValidBarterOffer(command.buyerOffer)
        || !isValidBarterOffer(command.sellerOffer)) return false;
    if ((command.action == NpcBarterAction::Begin) != (command.revision == 0)) return false;
    return command.action == NpcBarterAction::Offer
        || (command.buyerOffer.items.empty() && command.buyerOffer.caps == 0
            && command.sellerOffer.items.empty() && command.sellerOffer.caps == 0);
}

struct NpcBarterStateChangedEvent {
    NpcBarterState state;
    std::uint32_t phaseRevision = 0;
};

constexpr bool hasItemDescriptor(const ItemDescriptor& descriptor)
{
    return descriptor.pid != -1;
}

struct InventoryTransferCommand {
    EntityId sourceId;
    EntityId destinationId;
    EntityId itemId;
    std::uint32_t quantity = 0;
    std::uint32_t sourceQuantity = 0;
    ItemDescriptor itemDescriptor;
    std::uint64_t turnRevision = 0;
};

struct ItemDropCommand {
    EntityId sourceId;
    EntityId itemId;
    std::uint32_t quantity = 0;
    std::uint32_t sourceQuantity = 0;
    ItemDescriptor itemDescriptor;
};

struct AttackCommand {
    EntityId targetId;
    std::int32_t hitMode = 0;
    std::int32_t hitLocation = 0;
    std::uint64_t turnRevision = 0;
};

enum class CombatActionKind : std::uint8_t {
    Move = 1,
    UseItem = 2,
    Reload = 3,
    Face = 4,
};

constexpr bool isValid(CombatActionKind kind)
{
    return kind >= CombatActionKind::Move && kind <= CombatActionKind::Face;
}

struct StartCombatCommand {
    EntityId targetId; // Empty means enter combat without an initial attack.
    std::int32_t hitMode = 4;
    std::int32_t hitLocation = 8;
};

inline bool isValid(const StartCombatCommand& command)
{
    return command.hitMode >= 0 && command.hitMode < 20
        && command.hitMode != 6 && command.hitMode != 7
        && command.hitLocation >= 0 && command.hitLocation < 9;
}

struct CombatRequestedEvent {
    EntityId actorId;
};

struct CombatMoveCommand {
    std::uint64_t turnRevision = 0;
    std::int32_t destinationTile = -1;
    std::int32_t elevation = -1;
    bool running = false;
};

constexpr bool isValidExplosiveTimerChoice(std::int32_t seconds)
{
    return seconds == 0 || (seconds >= 10 && seconds <= 180 && seconds % 10 == 0);
}

struct CombatItemCommand {
    std::uint64_t turnRevision = 0;
    EntityId itemId;
    EntityId targetId; // Empty for self-use.
    std::int32_t timerSeconds = 0; // Explicit explosive timer; zero for other items.
};

struct CombatReloadCommand {
    std::uint64_t turnRevision = 0;
    EntityId weaponId;
    std::int32_t hitMode = 0;
};

enum class EquipmentAction : std::int32_t {
    Set = 0,
    OpenInventory = 1,
    CloseInventory = 2,
};

struct EquipmentCommand {
    std::uint64_t turnRevision = 0; // Zero outside combat.
    EntityId leftHand;
    EntityId rightHand;
    EntityId armor;
    std::int32_t activeHand = 1;
    EquipmentAction action = EquipmentAction::Set;
};

// Intent only: the host derives costs, eligibility, and resulting stats.
struct CharacterAdvanceCommand {
    std::uint64_t expectedBuild = 0;
    std::array<std::int32_t, SKILL_COUNT> skillIncrements {};
    std::int32_t perk = -1;
    std::int32_t taggedSkill = -1;
    std::int32_t removedTrait = -1;
    std::int32_t addedTrait = -1;
};

inline bool isValid(const CharacterAdvanceCommand& command)
{
    return command.expectedBuild != 0
        && std::all_of(command.skillIncrements.begin(), command.skillIncrements.end(),
            [](int count) { return count >= 0 && count <= 99; })
        && command.perk >= -1 && command.perk < PERK_COUNT
        && command.taggedSkill >= -1 && command.taggedSkill < SKILL_COUNT
        && command.removedTrait >= -1 && command.removedTrait < TRAIT_COUNT
        && command.addedTrait >= -1 && command.addedTrait < TRAIT_COUNT;
}

enum class InventoryAction : std::int32_t {
    Use = 0,
    Reload = 1,
    Unload = 2,
    Drop = 3,
    Scan = 4, // Equipped sensor activation from the local automap, no inventory-open charge.
};

// Inventory edits are free after the native inventory-open AP charge.
// HUD use/reload in combat continue through CombatItem/CombatReload.
struct InventoryActionCommand {
    std::uint64_t turnRevision = 0;
    EntityId itemId;
    InventoryAction action = InventoryAction::Use;
    EntityId ammoId; // Empty selects native automatic reload.
    std::uint32_t quantity = 1; // Selected ammo stacks, dropped items, or caps.
    std::int32_t timerSeconds = 0;
};

constexpr bool isValid(const InventoryActionCommand& command)
{
    return isValid(command.itemId)
        && isValidExplosiveTimerChoice(command.timerSeconds)
        && (command.action == InventoryAction::Use || command.timerSeconds == 0)
        && command.action >= InventoryAction::Use && command.action <= InventoryAction::Scan
        && command.quantity > 0 && command.quantity <= 2147483647U
        && command.itemId != command.ammoId
        && (command.action == InventoryAction::Reload
            || (!isValid(command.ammoId) && (command.action == InventoryAction::Drop || command.quantity == 1)));
}

struct EquipmentChangedEvent {
    EntityId actorId; // Equipment and AP arrive in the following checkpoint.
};

struct CombatFaceCommand {
    std::uint64_t turnRevision = 0;
    std::int32_t rotation = 0;
};

// A player may end only the combat turn identified by this revision. Combat
// actions remain disabled until their full effects can be replicated in 4B.
struct EndTurnCommand {
    std::uint64_t turnRevision = 0;
};

struct SharedModalCommand {
    SharedModalKind kind = SharedModalKind::Dialogue;
    bool open = false;
};

struct TalkCommand {
    EntityId targetId;
};

struct DialogueVoteCommand {
    std::uint64_t revision = 0;
    std::uint8_t option = 0;
};

constexpr std::uint8_t kMaximumDialogueOptions = 30;

constexpr std::int32_t kWorldMapWidth = 1400;
constexpr std::int32_t kWorldMapHeight = 1500;

struct WorldMapRouteCommand {
    std::int32_t targetX = -1;
    std::int32_t targetY = -1;
    bool clear = false;
};

constexpr bool isValid(const WorldMapRouteCommand& route)
{
    return route.clear
        ? route.targetX == -1 && route.targetY == -1
        : route.targetX >= 0 && route.targetX < kWorldMapWidth
            && route.targetY >= 0 && route.targetY < kWorldMapHeight;
}

using GameCommandPayload = std::variant<MoveCommand, FaceCommand, InteractCommand, PickupCommand, LootCommand, UseSkillCommand, UseItemOnCommand, ElevatorCommand, ExitGridCommand, SceneryTransitionCommand, RestCommand, InventoryTransferCommand, ItemDropCommand, AttackCommand, CombatMoveCommand, CombatItemCommand, CombatReloadCommand, CombatFaceCommand, EndTurnCommand, SharedModalCommand, WorldMapRouteCommand, TalkCommand, DialogueVoteCommand, DirectTradeCommand, NpcBarterCommand, EquipmentCommand, InventoryActionCommand, CharacterAdvanceCommand, StartCombatCommand>;

struct GameCommand {
    CommandSequence sequence;
    PlayerId playerId;
    EntityId actorId;
    SessionPhase expectedPhase = SessionPhase::Lobby;
    std::uint32_t expectedPhaseRevision = 0;
    GameCommandPayload payload;
};

enum class CommandStatus : std::uint8_t {
    Accepted = 1,
    Rejected = 2,
};

enum class CommandRejection : std::uint8_t {
    None = 0,
    Malformed = 1,
    WrongPhase = 2,
    Stale = 3,
    NotOwner = 4,
    MissingEntity = 5,
    InvalidAction = 6,
};

struct CommandResult {
    CommandSequence commandSequence;
    CommandStatus status = CommandStatus::Rejected;
    CommandRejection rejection = CommandRejection::Malformed;
    EventSequence firstEventSequence;
    std::uint32_t eventCount = 0;
};

struct ActorMovementStartedEvent {
    EntityId actorId;
    std::int32_t destinationTile = -1;
    std::int32_t elevation = -1;
    bool running = false;
    std::int32_t startingTile = -1;
    std::vector<std::uint8_t> path;
};

constexpr std::size_t kMaximumMovementPathLength = 800;

struct ActorFacingChangedEvent {
    EntityId actorId;
    std::int32_t rotation = 0;
};

constexpr std::int32_t kActorRotationCount = 6;

struct DoorUseStartedEvent {
    EntityId actorId;
    EntityId targetId;
    bool open = false;
    bool locked = false;
    std::int32_t frame = 0;
};

struct ItemPickupStartedEvent {
    EntityId actorId;
    EntityId targetId;
};

struct ItemPickupCompletedEvent {
    EntityId actorId;
    EntityId targetId;
    bool succeeded = false;
    std::uint32_t quantity = 0;
    ItemDescriptor itemDescriptor;
};

struct LootStartedEvent {
    EntityId actorId;
    EntityId targetId;
    std::uint64_t turnRevision = 0;
};

struct SkillUseStartedEvent {
    EntityId actorId;
    EntityId targetId;
    ExplorationSkill skill = ExplorationSkill::FirstAid;
    bool inventoryOpened = false;
};

struct ItemUseStartedEvent {
    EntityId actorId;
    EntityId itemId;
    EntityId targetId;
};

constexpr std::size_t kMaximumTransitionPlayers = 16;

struct PlayerTransitionPlacement {
    PlayerId playerId;
    EntityId actorId;
    std::int32_t tile = -1;
    std::int32_t elevation = -1;
    std::int32_t rotation = 0;
};

struct ElevatorTransitionedEvent {
    EntityId actorId;
    std::int32_t elevatorType = -1;
    std::int32_t map = -1;
    std::vector<PlayerTransitionPlacement> placements;
    std::uint32_t phaseRevision = 0;
};

struct ExitGridTransitionedEvent {
    EntityId actorId;
    EntityId exitId;
    std::int32_t map = -1;
    std::vector<PlayerTransitionPlacement> placements;
    std::uint32_t phaseRevision = 0;
};

enum class WorldMapArrivalKind : std::uint8_t {
    City = 0,
    Terrain = 1,
    Encounter = 2,
    Interrupted = 3,
    Fatal = 4,
};

struct WorldMapArrivedEvent {
    EntityId actorId;
    std::int32_t map = -1;
    std::int32_t entranceIndex = 0;
    std::vector<PlayerTransitionPlacement> placements;
    std::uint32_t phaseRevision = 0;
    std::int32_t worldX = -1;
    std::int32_t worldY = -1;
    std::int32_t gameTime = 0;
    WorldMapArrivalKind kind = WorldMapArrivalKind::Terrain;
};

struct SceneryTransitionedEvent {
    EntityId actorId;
    EntityId transitionId;
    std::int32_t map = -1;
    std::vector<PlayerTransitionPlacement> placements;
    std::uint32_t phaseRevision = 0;
};

struct RestStateChangedEvent {
    EntityId actorId;
    std::int32_t minutes = 0;
    bool completed = false;
    std::int32_t gameTime = 0;
    std::uint32_t phaseRevision = 0;
    bool interrupted = false;
};

struct InventoryTransferredEvent {
    EntityId actorId;
    EntityId sourceId;
    EntityId destinationId;
    EntityId itemId;
    std::uint32_t quantity = 0;
    std::uint32_t sourceQuantity = 0;
    EntityId remainderItemId;
    ItemDescriptor itemDescriptor;
};

struct PlayerCapShare {
    PlayerId playerId;
    EntityId actorId;
    std::uint32_t caps = 0;
};

struct CapsDistributedEvent {
    EntityId actorId;
    EntityId sourceId;
    std::uint32_t caps = 0;
    std::vector<PlayerCapShare> shares;
};

// Inventory effects of a committed trade are carried by the immediately
// following authoritative checkpoint. Replicas never apply trade rules.
struct DirectTradeStateChangedEvent {
    EntityId actorId;
    DirectTradeState state;
    SessionPhase phase = SessionPhase::Exploration;
    std::uint32_t phaseRevision = 0;
    bool inventoryChanged = false;
};

struct ItemDroppedEvent {
    EntityId actorId;
    EntityId sourceId;
    EntityId itemId;
    std::uint32_t quantity = 0;
    std::uint32_t sourceQuantity = 0;
    EntityId remainderItemId;
    std::int32_t tile = -1;
    std::int32_t elevation = -1;
    ItemDescriptor itemDescriptor;
};

struct AttackStartedEvent {
    EntityId actorId;
    EntityId targetId;
    std::int32_t hitMode = 0;
    std::int32_t hitLocation = 0;
};

struct CombatInitiativeEntry {
    EntityId actorId;
    PlayerId ownerId; // Zero identifies host-controlled AI.
};

constexpr std::size_t kMaximumCombatInitiative = 2048;

struct CombatTurnState {
    std::uint64_t revision = 0;
    std::uint64_t round = 0;
    std::uint32_t activeIndex = 0;
    std::uint32_t remainingMilliseconds = 0;
    std::vector<CombatInitiativeEntry> initiative;
};

struct CombatTurnStateChangedEvent {
    EntityId actorId; // Host actor identifies system-generated boundaries.
    SessionPhase phase = SessionPhase::Exploration;
    std::uint32_t phaseRevision = 0;
    CombatTurnState state;
};

// Effects are committed by the immediately following authoritative state
// checkpoint. The guest does not acknowledge this event before applying it.
struct CombatActionResolvedEvent {
    EntityId actorId;
    CombatActionKind kind = CombatActionKind::Move;
    EntityId subjectId;
    std::uint64_t turnRevision = 0;
    std::uint32_t phaseRevision = 0;
};

struct PlayerProgressionResult {
    PlayerId playerId;
    EntityId actorId;
    std::int32_t experience = 0;
    std::int32_t level = 1;
    std::int32_t unspentSkillPoints = 0;
};

// The host has already applied the XP and level-up rules. A following state
// checkpoint carries the complete build; this event attributes the award.
struct PartyExperienceAwardedEvent {
    EntityId actorId; // Host/system origin; player results remain roster-keyed.
    std::int32_t amount = 0;
    std::vector<PlayerProgressionResult> players;
};

struct SharedModalStateChangedEvent {
    EntityId actorId;
    SharedModalKind kind = SharedModalKind::Dialogue;
    bool open = false;
    SessionPhase phase = SessionPhase::Exploration;
    std::uint32_t phaseRevision = 0;
};

struct DialogueRequestedEvent {
    EntityId actorId;
    EntityId targetId;
    std::uint32_t phaseRevision = 0;
};

struct DialogueVoteRecordedEvent {
    EntityId actorId;
    std::uint64_t revision = 0;
    std::uint8_t option = 0;
};

struct DialoguePresentationEvent {
    EntityId actorId;
    EntityId targetId;
    std::uint64_t revision = 0;
    std::uint8_t policy = 1;
    std::string reply;
    std::vector<std::string> options;
};

enum class SharedActivityKind : std::uint8_t {
    Quest = 1,
    Discovery = 2,
    WorldOutcome = 3,
};

struct SharedActivityEntry {
    std::uint64_t id = 0;
    PlayerId sourceId; // Zero means the world/system, not a player.
    std::string sourceName;
    SharedActivityKind kind = SharedActivityKind::Quest;
    std::int32_t subject = 0; // Quest message id or world-map town id.
    std::int32_t value = 0;
    std::string text;
};

struct PlayerFeedbackEvent {
    EntityId actorId;
    std::string text;
};

struct SharedActivityPublishedEvent {
    EntityId actorId; // Host actor for system-originated entries.
    SharedActivityEntry entry;
};

struct WorldMapRouteSelectedEvent {
    EntityId actorId;
    std::int32_t targetX = -1;
    std::int32_t targetY = -1;
    bool clear = false;
};

using GameEventPayload = std::variant<ActorMovementStartedEvent, ActorFacingChangedEvent, DoorUseStartedEvent, ItemPickupStartedEvent, ItemPickupCompletedEvent, LootStartedEvent, SkillUseStartedEvent, ItemUseStartedEvent, ElevatorTransitionedEvent, ExitGridTransitionedEvent, SceneryTransitionedEvent, RestStateChangedEvent, InventoryTransferredEvent, CapsDistributedEvent, DirectTradeStateChangedEvent, NpcBarterStateChangedEvent, ItemDroppedEvent, AttackStartedEvent, CombatTurnStateChangedEvent, CombatActionResolvedEvent, PartyExperienceAwardedEvent, SharedModalStateChangedEvent, WorldMapRouteSelectedEvent, WorldMapArrivedEvent, DialogueRequestedEvent, DialogueVoteRecordedEvent, DialoguePresentationEvent, SharedActivityPublishedEvent, EquipmentChangedEvent, PlayerFeedbackEvent, CombatRequestedEvent>;

struct GameEvent {
    EventSequence sequence;
    CommandSequence causedBy;
    GameEventPayload payload;
};

} // namespace multiplayer
} // namespace fallout

#endif /* FALLOUT_MULTIPLAYER_TYPES_H_ */

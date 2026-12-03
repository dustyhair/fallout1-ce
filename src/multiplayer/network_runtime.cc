#include "multiplayer/network_runtime.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstring>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <unordered_set>
#include <vector>

#include "agent_journal.h"
#include "game/actions.h"
#include "game/automap.h"
#include "game/anim.h"
#include "game/combat.h"
#include "game/combatai.h"
#include "game/critter.h"
#include "game/display.h"
#include "game/editor.h"
#include "game/endgame.h"
#include "game/gmovie.h"
#include "game/game.h"
#include "game/game_vars.h"
#include "game/gconfig.h"
#include "game/gmouse.h"
#include "game/gdialog.h"
#include "game/intface.h"
#include "game/inventry.h"
#include "game/item.h"
#include "game/loadsave.h"
#include "game/mainmenu.h"
#include "game/map.h"
#include "game/object.h"
#include "game/pipboy.h"
#include "game/perk_defs.h"
#include "game/party.h"
#include "game/protinst.h"
#include "game/proto.h"
#include "game/proto_types.h"
#include "game/queue.h"
#include "game/roll.h"
#include "game/scripts.h"
#include "game/skill.h"
#include "game/stat.h"
#include "game/textobj.h"
#include "game/tile.h"
#include "game/worldmap.h"
#include "multiplayer/character_build_bridge.h"
#include "multiplayer/acting_player_context.h"
#include "multiplayer/content_manifest.h"
#include "multiplayer/gameplay_wire.h"
#include "multiplayer/local_player_context.h"
#include "multiplayer/network_bootstrap.h"
#include "multiplayer/network_lobby.h"
#include "multiplayer/host_roster_bootstrap.h"
#include "multiplayer/roster_network_lobby.h"
#include "multiplayer/network_world.h"
#include "multiplayer/protocol.h"
#include "plib/color/color.h"
#include "plib/gnw/debug.h"
#include "plib/gnw/gnw.h"
#include "plib/gnw/input.h"
#include "plib/gnw/intrface.h"
#include "plib/gnw/kb.h"
#include "plib/gnw/memory.h"
#include "plib/gnw/mouse.h"
#include "plib/gnw/svga.h"
#include "plib/gnw/text.h"

namespace fallout {
namespace multiplayer {
static bool tickRosterEncounterSmoke();
static bool tickRosterDialogueVoteSmoke();
namespace {

NetworkLaunchOptions launchOptions;
NetworkBootstrap bootstrap;
NetworkLobby lobby;
HostRosterBootstrap rosterBootstrap;
RosterNetworkLobby rosterLobby;
std::size_t configuredPlayers = 2;
bool rosterPregameStarted = false;
bool rosterGameplayStarted = false;
bool smokeNativeRoster = false;
bool smokeRosterHostReleased = false;
bool smokeNativeRosterTravel = false;
bool smokeNativeRosterRoundTrip = false;
unsigned smokeRosterWorldMapProposer = 0;
bool smokeRosterWorldMapTakeover = false;
struct RosterWorldMapSmokeState {
    unsigned leg = 0;
    unsigned approvals = 0;
    unsigned approvalCount = 0;
    unsigned arrivals = 0;
    bool begun = false;
    bool submitted = false;
    bool routed = false;
    bool landed = false;
    bool reported = false;
    bool completed = false;
    bool failed = false;
    bool baselineCaptured = false;
    int originMap = -1;
    int destinationMap = -1;
    int targetX = -1;
    int targetY = -1;
    std::array<EntityId, 5> actorIds {};
    std::array<std::uint64_t, 5> inventories {};
    std::uint64_t expectedDigest = 0;
    std::uint64_t expectedBoundary = 0;
    EventSequence stableBoundary;
    std::chrono::steady_clock::time_point stableAt {};
    bool diagnosticReported = false;
    bool disconnectRequested = false;
    bool reconnected = false;
    bool takeoverObserved = false;
    std::chrono::steady_clock::time_point approveAt {};
};
RosterWorldMapSmokeState rosterWorldMapSmoke;
bool smokeRosterSave = false;
bool smokeRosterReconnect = false;
bool smokeRosterCombat = false;
bool smokeRosterRest = false;
bool smokeRosterTrade = false;
bool smokeRosterRewards = false;
bool smokeRosterEncounter = false;
bool smokeRosterCompanions = false;
bool smokeRosterLoot = false;
unsigned smokeRosterDialogueProposer = 0;
int smokeRosterSavedSlot = -1;
std::vector<CharacterCreationSheet> rosterSheets;
std::vector<PlayerId> rosterSmokeFacedPlayers;
std::vector<PlayerId> rosterSmokeReconnectedPlayers;
struct RosterTradeSmokeResult {
    CommandSequence sequence;
    DirectTradeAction action;
    CommandStatus expected;
    bool received = false;
};
struct RosterTradeSmokeState {
    bool prepared = false;
    bool published = false;
    bool began = false;
    bool offered = false;
    bool confirmed = false;
    bool observerSubmitted = false;
    bool observerReported = false;
    bool observersReady = false;
    bool offersAllowed = false;
    bool completed = false;
    bool failed = false;
    std::array<unsigned, 5> accepted {};
    std::array<unsigned, 5> rejected {};
    std::array<unsigned, 5> rejectionActions {};
    std::array<std::uint64_t, 2> observerInventories {};
    std::array<int, 2> observerCaps {};
    std::vector<RosterTradeSmokeResult> results;
};
RosterTradeSmokeState rosterTradeSmoke;
struct RosterRewardSmokeState {
    bool replicaChecked = false;
    bool baselineCaptured = false;
    bool completed = false;
    bool failed = false;
    unsigned awardsIssued = 0;
    unsigned eventsSeen = 0;
    int eventAmount = 0;
    std::array<bool, 5> replicasReady {};
    std::array<int, 5> initialHitPointBonus {};
};
RosterRewardSmokeState rosterRewardSmoke;
struct RosterEncounterSmokeState {
    bool started = false;
    bool running = false;
    bool submitting = false;
    bool sawCombat = false;
    bool initiativeChecked = false;
    bool aiTurnSeen = false;
    bool completed = false;
    bool failed = false;
    std::uint64_t submittedTurn = 0;
    std::chrono::steady_clock::time_point deadline {};
    std::array<unsigned, 5> attacks {};
    std::array<unsigned, 5> endTurns {};
    std::array<unsigned, 5> observedAttacks {};
    std::array<bool, 5> replicasCompleted {};
    std::vector<CommandSequence> pendingResults;
    unsigned resultsReceived = 0;
};
RosterEncounterSmokeState rosterEncounterSmoke;
struct RosterCompanionSmokeState {
    bool baselineCaptured = false;
    bool prepared = false;
    bool published = false;
    bool completed = false;
    std::array<int, 5> humanIds {};
    std::array<int, 5> humanScripts {};
    std::array<bool, 5> replicasCompleted {};
};
RosterCompanionSmokeState rosterCompanionSmoke;
constexpr unsigned kRosterDialogueAllVoters = (1u << 1) | (1u << 2) | (1u << 3) | (1u << 4);
struct RosterDialogueSmokeRound {
    std::uint64_t revision = 0;
    std::uint8_t desired = 255;
    unsigned acceptedVoters = 0;
    bool continuation = false;
    bool resolved = false;
};
struct RosterDialogueSmokeState {
    bool prepared = false;
    bool published = false;
    bool mayBegin = false;
    bool reopenSent = false;
    unsigned talksSubmitted = 0;
    unsigned talksAccepted = 0;
    unsigned conversationsCompleted = 0;
    unsigned requestsSeen = 0;
    bool nativeUi = false;
    bool introName = false;
    bool replyName = false;
    bool completed = false;
    bool failed = false;
    EntityId target;
    std::uint64_t lastVotedRevision = 0;
    std::uint64_t continuationObservedRevision = 0;
    unsigned votesSubmitted = 0;
    unsigned resultsReceived = 0;
    std::array<bool, 5> replicasCompleted {};
    std::vector<RosterDialogueSmokeRound> rounds;
    std::vector<CommandSequence> pendingResults;
};
RosterDialogueSmokeState rosterDialogueSmoke;

RosterDialogueSmokeRound& rosterDialogueRound(std::uint64_t revision)
{
    for (auto& round : rosterDialogueSmoke.rounds)
        if (round.revision == revision) return round;
    rosterDialogueSmoke.rounds.push_back({ revision });
    return rosterDialogueSmoke.rounds.back();
}
ReconnectTokenRegistry reconnectTokens;
NetworkBootstrapState reportedState = NetworkBootstrapState::Disabled;
std::optional<CharacterCreationSheet> pendingLocalSheet;
std::optional<MultiplayerSaveSidecar> pendingLoadedSave;
std::vector<std::pair<PlayerId, Object*>> pendingLoadedRemoteActors;
std::string runtimeStatus;
bool backgroundProcessRegistered = false;
bool lobbyStarted = false;
bool smokeTestEnabled = false;
std::optional<PlayerId> announcedWorldMapProposer;
std::vector<PlayerId> announcedWorldMapReadyPlayers;
std::string announcedLocalIdentity;
std::string announcedExitGathering;
enum class SmokeScenario {
    Movement,
    Door,
    Pickup,
    Loot,
    PlayerTransfer,
    DirectTrade,
    Skill,
    Scenery,
    Container,
    Quest,
    Elevation,
    MapTransition,
    ExitGrid,
    Stairs,
    TypedStairsIndependent,
    TypedStairsCrossMap,
    Rest,
    WorldMapTravel,
    CombatTurn,
    CombatAttack,
    CombatMove,
    CombatKill,
    CombatFace,
    CombatItem,
    CombatItemTarget,
    CombatReload,
    CombatReconnect,
    CombatElevation,
    CombatScriptStatus,
    Dialogue,
    DialogueGuest,
    Recovery,
};
SmokeScenario smokeScenario = SmokeScenario::Movement;
bool isDialogueSmokeScenario()
{
    return smokeScenario == SmokeScenario::Dialogue
        || smokeScenario == SmokeScenario::DialogueGuest;
}
bool smokeWorldMapGuestController = false;
bool smokeWorldMapTakeover = false;
bool smokeWorldMapTown = false;
bool smokeWorldMapEncounter = false;
bool smokeWorldMapQueue = false;
bool smokeWorldMapPeerCompleted = false;
int smokeRestMinutes = 10;
bool smokeRestInterrupt = false;
bool smokeWorldMapState = false;
bool smokeCombatAutoEnd = false;
std::uint64_t smokeCombatAutoEndRevision = 0;
int smokeCombatHostTurnCount = 0;
int smokeCombatAcceptedAttackCount = 0;
bool smokeCombatHostReattached = false;
bool smokeCombatPostReconnectGuestTurnCompleted = false;
bool smokeCombatScriptStatusObserved = false;
bool smokeCombatScriptStatusSeeded = false;
std::uint64_t smokeDialogueLastVotedRevision = 0;
int smokeDialogueRounds = 0;
bool smokeDialogueTieObserved = false;
bool smokeDialogueTalkerStatsObserved = false;
bool smokeDialogueSkillCheckExecuted = false;
bool smokeDialogueGuestPresentationObserved = false;
bool smokeDialogueStatWinnerObserved = false;
std::vector<PlayerId> smokeCombatObservedOwners;
bool smokeCombatObservedExit = false;
bool smokeCombatReceivedExplorationState = false;
bool smokeCombatExitAfterAttack = false;
bool smokeKnifeGift = false;
bool smokeNativeWorldDiscovery = false;
bool smokeNativeSnapshotCapacity = false;
std::optional<PlayerId> smokeNativeCompanion;
bool smokeNativeCompanionDeath = false;
bool smokeNativeCompanionCleanup = false;
bool smokeNativeCompanionBattle = false;
bool smokeNativeCompanionHostility = false;
bool smokeNativeCompanionIntroName = false;
bool smokeNativeCompanionReplyName = false;
bool smokeNativeCompanionNameFailed = false;
bool companionCombatRunning = false;
bool companionCombatObserved = false;
int companionCombatPid = -1;
EntityId companionCombatTarget;
int companionCombatInitialAmmo = 0;
int companionCombatInitialHp = 0;
int companionCombatInitialGuestHp = 0;
int companionCombatTurns = 0;
std::uint64_t companionCombatRevision = 0;
bool smokeNativeStory = false;
bool smokeNativeStoryReconnect = false;
bool smokeNativeStoryReconnectRequested = false;
bool smokeNativeStoryMissing = false;
bool storyPlaying = false;
const WorldSnapshot* stableStoryCheckpoint = nullptr;
bool storyFailed = false;
std::uint64_t playedStoryRevision = 0;
std::uint64_t storyCompletionSent = 0;
bool smokeNativeInventory = false;
bool smokeNativeInventoryDefeat = false;
bool smokeNativeInventoryDefeatTriggered = false;
std::chrono::steady_clock::time_point smokeNativeInventoryHeldAt {};
bool smokeNativeCharacterEditor = false;
bool smokeNativeAutomap = false;
std::optional<PlayerId> smokeNativeAutomapDefeat;
bool smokeNativeAutomapDefeatArmed = false;
bool smokeNativeAutomapDefeatTriggered = false;
std::optional<PlayerId> smokeNativeDialogueDefeat;
bool smokeNativeBarterDefeat = false;
bool smokeNativeBarterQuantityDefeat = false;
bool smokeNativeDialogueDefeatTriggered = false;
std::chrono::steady_clock::time_point smokeNativeDialogueReadyAt {};
std::string smokeNativeDefeatMethod;
bool smokeNativeDefeatReconnect = false;
bool smokeNativeDefeatReconnectRequested = false;
std::chrono::steady_clock::time_point smokeNativeGuestDialogueAt {};
bool smokeNativePipboyDefeat = false;
bool smokeNativePipboyScreensaver = false;
std::chrono::steady_clock::time_point smokeNativePipboyReadyAt {};
std::string smokeNativeDefeatHazard;
bool smokeNativeDefeatHazardPassed = false;
bool smokeNativeExplosiveTimer = false;
std::optional<PlayerId> smokeNativeTimerDefeat;
bool smokeNativeTimerDefeatTriggered = false;
bool smokeGuestCombatStart = false;
bool smokeGuestCombatAttack = false;
bool smokeGuestCombatFloor = false;
bool smokeGuestCombatStartSent = false;
bool smokeNativeCombatInventory = false;
bool smokeNativeCombatLoot = false;
bool smokeNativeContainerLoot = false;
bool smokeNativeContainerLootHost = false;
bool smokeInventoryActions = false;
bool smokeSavedSlot = false;
int smokePeerInventoryActions = 0;
int smokeCombatSneakPeerEvents = 0;
bool replicaWorldReady = false;
struct AgentStartupProbeState {
    std::chrono::steady_clock::time_point nextReport;
    SessionId credentialSession;
    std::optional<ReconnectToken> credential;
    std::optional<TransportPeerIdentity> pin;
    EngineExecutionProbeCounts liveCounts;
    bool liveProbeActive = false;
};
AgentStartupProbeState agentStartupProbe;
bool initialHostWorldWaiting = false;
bool initialSetupAnimationDrain = false;
bool initialHostCanceled = false;
std::optional<WorldSnapshot> initialWorldCheckpoint;
int smokeWeaponPid = 0;
std::string smokeNativeWeaponFamily;
int smokeNativeDenseMap = -1;
std::string smokeNativeDenseMapName;
bool smokeNativeWeaponChecksPassed = true;
int smokeNativeWeaponAttacksChecked = 0;
int smokeNativeWeaponInventoryChecked = 0;
int smokeNativeWeaponPeerInventoryChecked = 0;
int smokeNativeWeaponTargetDamage = 0;
int smokeNativeWeaponFriendlyDamage = 0;
int smokeAttackHitMode = HIT_MODE_PUNCH;
int smokeAttackLocation = HIT_LOCATION_UNCALLED;
bool smokeHostWeaponAttackAccepted = false;
bool smokeCombatAttackAccepted = false;
bool smokeCombatAttackSent = false;
bool smokeCombatAttackObserved = false;
bool smokeCombatAttackStateApplied = false;
bool smokeCombatActionCheckpointConserved = false;
int smokeCombatInitialAp = -1;
int smokeCombatInitialAmmoUnits = -1;
int smokeCombatInitialRotation = -1;
EntityId smokeCombatActionItemId;
EventSequence smokeCombatAttackEventSequence;
bool smokeCombatReconnectRequested = false;
std::uint64_t smokeCombatLastLoggedAck = std::numeric_limits<std::uint64_t>::max();

const char* smokeScenarioName()
{
    switch (smokeScenario) {
    case SmokeScenario::Movement:
        return "move";
    case SmokeScenario::Door:
        return "door";
    case SmokeScenario::Pickup:
        return "pickup";
    case SmokeScenario::Loot:
        return "loot";
    case SmokeScenario::PlayerTransfer:
        return "transfer";
    case SmokeScenario::DirectTrade:
        return "trade";
    case SmokeScenario::Skill:
        return "skill";
    case SmokeScenario::Scenery:
        return "scenery";
    case SmokeScenario::Container:
        return "container";
    case SmokeScenario::Quest:
        return "quest";
    case SmokeScenario::Elevation:
        return "elevation";
    case SmokeScenario::MapTransition:
        return "map-transition";
    case SmokeScenario::ExitGrid:
        return "exit-grid";
    case SmokeScenario::Stairs:
        return "stairs";
    case SmokeScenario::TypedStairsIndependent:
        return "typed-stairs-independent";
    case SmokeScenario::TypedStairsCrossMap:
        return "typed-stairs-cross-map";
    case SmokeScenario::Rest:
        return "rest";
    case SmokeScenario::WorldMapTravel:
        return smokeWorldMapEncounter ? "worldmap-encounter"
            : smokeWorldMapQueue ? "worldmap-queue"
            : smokeWorldMapTown && smokeWorldMapGuestController ? "worldmap-town-guest"
            : smokeWorldMapTown ? "worldmap-town"
            : smokeWorldMapTakeover ? "worldmap-takeover"
            : smokeWorldMapGuestController ? "worldmap-guest" : "worldmap-host";
    case SmokeScenario::CombatTurn:
        return "combat-turn";
    case SmokeScenario::CombatAttack:
        return "combat-attack";
    case SmokeScenario::CombatMove:
        return "combat-move";
    case SmokeScenario::CombatKill:
        return "combat-kill";
    case SmokeScenario::CombatFace:
        return "combat-face";
    case SmokeScenario::CombatItem:
        return "combat-item";
    case SmokeScenario::CombatItemTarget:
        return "combat-item-target";
    case SmokeScenario::CombatReload:
        return "combat-reload";
    case SmokeScenario::CombatReconnect:
        return "combat-reconnect";
    case SmokeScenario::CombatElevation:
        return "combat-elevation";
    case SmokeScenario::CombatScriptStatus:
        return "combat-script-status";
    case SmokeScenario::Dialogue:
        return "dialogue";
    case SmokeScenario::DialogueGuest:
        return "dialogue-guest";
    case SmokeScenario::Recovery:
        return "recovery";
    }
    return "unknown";
}

bool isSceneryTransitionSmokeScenario()
{
    return smokeScenario == SmokeScenario::Stairs
        || smokeScenario == SmokeScenario::TypedStairsIndependent
        || smokeScenario == SmokeScenario::TypedStairsCrossMap;
}

bool isAuthorityProbedSmokeScenario()
{
    return smokeScenario == SmokeScenario::Quest
        || isSceneryTransitionSmokeScenario()
        || smokeScenario == SmokeScenario::Rest
        || smokeScenario == SmokeScenario::MapTransition
        || smokeScenario == SmokeScenario::ExitGrid;
}

int lastSentLocalRotation = -1;
std::optional<EventSequence> pendingRecoveryRequest;
std::optional<PeerRecoveryRequest> pendingRosterRecoveryRequest;
std::unique_ptr<Transport> reconnectTransport;
std::chrono::steady_clock::time_point reconnectDeadline;
std::chrono::steady_clock::time_point nextReconnectAttempt;
EventSequence reconnectLastApplied;
std::uint64_t nextHostCommandSequence = 1;
struct PendingScannerActivation {
    CommandSequence sequence;
    std::optional<CommandResult> result;
};
std::optional<PendingScannerActivation> pendingScannerActivation;

std::uint64_t nextDirectTradeId = 1;
std::uint64_t lastSentCombatEndRevision = 0;
std::deque<EventSequence> pendingCombatEffectAcks;
std::deque<std::pair<EventSequence, SkillUseStartedEvent>> pendingTheftPresentations;
std::deque<std::pair<EventSequence, LootStartedEvent>> pendingLootPresentations;
std::chrono::steady_clock::time_point nextAuthoritativeState;
std::chrono::steady_clock::time_point nextAgentWorldReport;
std::optional<std::int32_t> pendingLocalRestRequest;
struct DeferredPeerRestCommand {
    GameCommand command;
    std::uint64_t streamGeneration;
};
std::optional<DeferredPeerRestCommand> deferredPeerRestCommand;

bool queueEventStatesEqual(const std::vector<QueueEventState>& lhs, const std::vector<QueueEventState>& rhs)
{
    if (lhs.size() != rhs.size()) {
        return false;
    }
    for (std::size_t index = 0; index < lhs.size(); index++) {
        if (lhs[index].time != rhs[index].time
            || lhs[index].eventType != rhs[index].eventType
            || lhs[index].owner != rhs[index].owner
            || lhs[index].payloadCount != rhs[index].payloadCount
            || lhs[index].payload != rhs[index].payload) {
            return false;
        }
    }
    return true;
}

bool smokeTestRejectedQueueReplacement()
{
    if (obj_dude == nullptr) return false;
    std::vector<QueueEventState> before;
    if (!queue_capture_state(before)) return false;
    int savedFlags = obj_dude->flags;
    obj_dude->flags &= ~OBJECT_USED;
    QueueEventState valid;
    valid.time = game_time() + 1000;
    valid.eventType = EVENT_TYPE_SNEAK;
    valid.owner = obj_dude;
    QueueEventState invalid = valid;
    invalid.eventType = EVENT_TYPE_COUNT;
    bool rejected = !queue_replace_state({ valid, invalid });
    std::vector<QueueEventState> after;
    bool preserved = rejected && (obj_dude->flags & OBJECT_USED) == 0
        && queue_capture_state(after) && queueEventStatesEqual(before, after);
    obj_dude->flags = savedFlags;
    std::fprintf(stderr, "NATIVE_QUEUE_REPLACEMENT_ATOMIC_%s owner_flags=1 queue=1\n",
        preserved ? "PASS" : "FAIL");
    return preserved;
}

bool smokeTestTimedQueueRoundTrip()
{
    std::vector<QueueEventState> original;
    if (!queue_capture_state(original)) {
        return false;
    }
    ScriptEvent* scriptEvent = (ScriptEvent*)mem_malloc(sizeof(*scriptEvent));
    if (scriptEvent == nullptr) {
        return false;
    }
    scriptEvent->sid = 0x01000042;
    scriptEvent->fixedParam = -7;
    if (queue_add(1000000, nullptr, scriptEvent, EVENT_TYPE_SCRIPT) == -1) {
        mem_free(scriptEvent);
        return false;
    }

    std::vector<QueueEventState> expected;
    std::vector<QueueEventState> actual;
    bool passed = smokeTestRejectedQueueReplacement()
        && queue_capture_state(expected)
        && queue_replace_state(expected)
        && queue_capture_state(actual)
        && queueEventStatesEqual(expected, actual);
    // Native saves load the queue before the separate multiplayer guest.
    // Simulate that missing actor ID, then bind it to the live actor.
    int savedId = obj_dude->id;
    int savedFlags = obj_dude->flags;
    constexpr int absentActorId = 2000000000;
    Object* delayedActor = nullptr;
    Object* delayedItem = nullptr;
    Object* collidingItem = nullptr;
    bool fixtureReady = obj_pid_new(&delayedActor, obj_dude->pid) == 0
        && obj_pid_new(&delayedItem, PROTO_ID_FLARE) == 0
        && obj_pid_new(&collidingItem, PROTO_ID_STIMPACK) == 0
        && obj_disconnect(delayedItem, nullptr) == 0
        && obj_disconnect(collidingItem, nullptr) == 0
        && item_add_force(delayedActor, delayedItem, 1) == 0
        && item_add_force(delayedActor, collidingItem, 1) == 0;
    auto eraseFixture = [&]() {
        if (delayedItem != nullptr && delayedItem->owner == nullptr) obj_erase_object(delayedItem, nullptr);
        if (collidingItem != nullptr && collidingItem->owner == nullptr) obj_erase_object(collidingItem, nullptr);
        if (delayedActor != nullptr) {
            delayedActor->flags &= ~OBJECT_NO_REMOVE;
            obj_erase_object(delayedActor, nullptr);
        }
    };
    if (!fixtureReady) {
        queue_replace_state(original);
        eraseFixture();
        obj_dude->flags = savedFlags;
        return false;
    }
    delayedActor->id = absentActorId - 1;
    delayedItem->id = absentActorId + 1;
    // A freshly loaded map can reuse an absent guest item's native ID.
    // Resolve this one to the host first, then attach the correct inventory.
    collidingItem->id = savedId;
    obj_dude->id = absentActorId;
    passed = queue_add(1000000, obj_dude, nullptr, EVENT_TYPE_SNEAK) == 0 && passed;
    passed = queue_add(1000000, delayedItem, nullptr, EVENT_TYPE_FLARE) == 0 && passed;
    passed = queue_add(1000000, collidingItem, nullptr, EVENT_TYPE_ITEM_TRICKLE) == 0 && passed;
    DB_FILE* stream = db_fopen("QUEUE-REVIEW.TMP", "wb");
    passed = stream != nullptr && queue_save(stream) == 0 && passed;
    if (stream != nullptr) passed = db_fclose(stream) == 0 && passed;
    obj_dude->id = savedId;
    stream = db_fopen("QUEUE-REVIEW.TMP", "rb");
    passed = stream != nullptr && queue_load(stream) == 0 && passed;
    if (stream != nullptr) db_fclose(stream);
    passed = !queue_find(delayedItem, EVENT_TYPE_FLARE)
        && queue_find(obj_dude, EVENT_TYPE_ITEM_TRICKLE) && passed;
    queue_bind_loaded_owner(delayedActor->id, delayedActor);
    passed = queue_find(delayedItem, EVENT_TYPE_FLARE)
        && queue_find(collidingItem, EVENT_TYPE_ITEM_TRICKLE)
        && !queue_find(obj_dude, EVENT_TYPE_ITEM_TRICKLE)
        && (delayedItem->flags & OBJECT_USED) != 0
        && (collidingItem->flags & OBJECT_USED) != 0 && passed;
    queue_bind_loaded_owner(absentActorId, obj_dude);
    passed = queue_find(obj_dude, EVENT_TYPE_SNEAK) && passed;
    std::vector<QueueEventState> beforeBadLoad;
    passed = queue_capture_state(beforeBadLoad) && passed;
    stream = db_fopen("QUEUE-REVIEW.TMP", "wb");
    if (stream != nullptr) {
        passed = db_fwriteInt(stream, 1) == 0 && db_fwriteInt(stream, game_time() + 1000) == 0
            && db_fwriteInt(stream, EVENT_TYPE_COUNT) == 0 && db_fwriteInt(stream, -2) == 0 && passed;
        db_fclose(stream);
    } else passed = false;
    stream = db_fopen("QUEUE-REVIEW.TMP", "rb");
    passed = stream != nullptr && queue_load(stream) == -1 && passed;
    if (stream != nullptr) db_fclose(stream);
    std::vector<QueueEventState> afterBadLoad;
    passed = queue_capture_state(afterBadLoad) && queueEventStatesEqual(beforeBadLoad, afterBadLoad) && passed;
    bool restored = queue_replace_state(original);
    eraseFixture();
    obj_dude->flags = savedFlags;
    std::fprintf(stderr, "NATIVE_QUEUE_RECOVERY_%s owner_binding=1 inventory_binding=1 collision_rebound=1 malformed_type=1 atomic_load=1\n", passed ? "PASS" : "FAIL");
    return passed && restored;
}

struct PendingLocalItemDrop {
    Object* source = nullptr;
    Object* item = nullptr;
    EntityId sourceId;
    EntityId currentItemId;
    std::uint32_t remainingQuantity = 0;
};

std::optional<PendingLocalItemDrop> pendingLocalItemDrop;
std::optional<EntityId> pendingLocalExitGrid;

void discardPendingLoadedSave()
{
    pendingLoadedSave.reset();
    for (const auto& entry : pendingLoadedRemoteActors) obj_free_detached_tree(entry.second);
    pendingLoadedRemoteActors.clear();
}

constexpr std::uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

void continuePendingLocalItemDrop(const ItemDroppedEvent& drop)
{
    if (launchOptions.mode != NetworkLaunchMode::Join
        || !pendingLocalItemDrop.has_value()
        || drop.actorId != networkWorldFindEntity(localPlayerActor()).value_or(EntityId {})
        || drop.sourceId != pendingLocalItemDrop->sourceId
        || (isValid(pendingLocalItemDrop->currentItemId)
            && drop.itemId != pendingLocalItemDrop->currentItemId)
        || drop.quantity > pendingLocalItemDrop->remainingQuantity) {
        return;
    }

    pendingLocalItemDrop->remainingQuantity -= drop.quantity;
    if (pendingLocalItemDrop->remainingQuantity == 0) {
        pendingLocalItemDrop.reset();
        return;
    }

    std::uint32_t nextSourceQuantity = drop.sourceQuantity - drop.quantity;
    if (!isValid(drop.remainderItemId)
        || nextSourceQuantity == 0
        || !lobby.sendLocalItemDrop(drop.sourceId,
            drop.remainderItemId,
            1,
            nextSourceQuantity,
            networkWorldPhaseRevision())) {
        debug_printf("Multiplayer queued item drop could not continue.\n");
        pendingLocalItemDrop.reset();
        return;
    }
    pendingLocalItemDrop->currentItemId = drop.remainderItemId;
}

void hashBytes(std::uint64_t& digest, const void* data, std::size_t size)
{
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    for (std::size_t index = 0; index < size; index++) {
        digest ^= bytes[index];
        digest *= kFnvPrime;
    }
}

void hashString(std::uint64_t& digest, const char* value)
{
    if (value != nullptr) {
        hashBytes(digest, value, std::char_traits<char>::length(value));
    }
    const std::uint8_t separator = 0;
    hashBytes(digest, &separator, sizeof(separator));
}

void hashUInt64(std::uint64_t& digest, std::uint64_t value)
{
    std::array<std::uint8_t, 8> bytes;
    for (int index = 7; index >= 0; index--) {
        bytes[index] = static_cast<std::uint8_t>(value & 0xFF);
        value >>= 8;
    }
    hashBytes(digest, bytes.data(), bytes.size());
}

std::uint64_t compatibilityDigest()
{
    char* masterDat = nullptr;
    char* critterDat = nullptr;
    char* masterPatches = nullptr;
    char* critterPatches = nullptr;
    char* language = nullptr;
    int gameDifficulty = 0;
    int combatDifficulty = 0;
    int violenceLevel = 0;
    int interruptWalk = 0;
    int objectHashing = 0;
    if (!config_get_string(&game_config, GAME_CONFIG_SYSTEM_KEY, GAME_CONFIG_MASTER_DAT_KEY, &masterDat)
        || !config_get_string(&game_config, GAME_CONFIG_SYSTEM_KEY, GAME_CONFIG_CRITTER_DAT_KEY, &critterDat)
        || !config_get_string(&game_config, GAME_CONFIG_SYSTEM_KEY, GAME_CONFIG_MASTER_PATCHES_KEY, &masterPatches)
        || !config_get_string(&game_config, GAME_CONFIG_SYSTEM_KEY, GAME_CONFIG_CRITTER_PATCHES_KEY, &critterPatches)
        || !config_get_value(&game_config, GAME_CONFIG_PREFERENCES_KEY, GAME_CONFIG_GAME_DIFFICULTY_KEY, &gameDifficulty)
        || !config_get_value(&game_config, GAME_CONFIG_PREFERENCES_KEY, GAME_CONFIG_COMBAT_DIFFICULTY_KEY, &combatDifficulty)
        || !config_get_value(&game_config, GAME_CONFIG_PREFERENCES_KEY, GAME_CONFIG_VIOLENCE_LEVEL_KEY, &violenceLevel)
        || !config_get_value(&game_config, GAME_CONFIG_SYSTEM_KEY, GAME_CONFIG_INTERRUPT_WALK_KEY, &interruptWalk)
        || !config_get_value(&game_config, GAME_CONFIG_SYSTEM_KEY, GAME_CONFIG_HASHING_KEY, &objectHashing)) {
        return 0;
    }
    config_get_string(&game_config, GAME_CONFIG_SYSTEM_KEY, GAME_CONFIG_LANGUAGE_KEY, &language);

    ContentManifestResult manifest = buildContentManifest(
        masterDat,
        critterDat,
        masterPatches,
        critterPatches);
    if (!manifest) {
        debug_printf("Multiplayer content manifest failed: %s.\n",
            contentManifestErrorMessage(manifest.error));
        return 0;
    }
    std::uint64_t digest = kFnvOffsetBasis;
    hashString(digest, "fallout-ce-multiplayer-compatibility-v2");
    hashUInt64(digest, kProtocolVersion);
    hashUInt64(digest, kConnectionHandshakeVersion);
    hashUInt64(digest, kGameplayWireVersion);
    hashUInt64(digest, kNetworkLobbyVersion);
    hashUInt64(digest, kSnapshotVersion);
    if (configuredPlayers > 2) {
        hashString(digest, "fallout-ce-roster-session");
        hashUInt64(digest, configuredPlayers);
        hashUInt64(digest, kRosterNetworkLobbyVersion);
    }
    hashString(digest, language);
    hashUInt64(digest, static_cast<std::uint64_t>(gameDifficulty));
    hashUInt64(digest, static_cast<std::uint64_t>(combatDifficulty));
    hashUInt64(digest, static_cast<std::uint64_t>(violenceLevel));
    hashUInt64(digest, static_cast<std::uint64_t>(interruptWalk));
    hashUInt64(digest, static_cast<std::uint64_t>(objectHashing));
    hashUInt64(digest, manifest.digest);
    return digest != 0 ? digest : 1;
}

SessionId createSessionId()
{
    std::uint64_t value = static_cast<std::uint64_t>(
        std::chrono::high_resolution_clock::now().time_since_epoch().count());
    value ^= static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(&bootstrap));
    value ^= value << 13;
    value ^= value >> 7;
    value ^= value << 17;
    return SessionId { value != 0 ? value : 1 };
}

void setStatus(const std::string& status)
{
    if (runtimeStatus == status) {
        return;
    }
    runtimeStatus = status;
    agentJournalWriteText("multiplayer_status", runtimeStatus.c_str());
    main_menu_set_multiplayer_status(runtimeStatus.c_str());
    std::fprintf(stderr, "%s\n", runtimeStatus.c_str());
    debug_printf("%s\n", runtimeStatus.c_str());
}

void discardReconnectTransport();

bool snapshotCapacityFailed()
{
    return lobby.state() == NetworkLobbyState::Failed
        && lobby.error() == NetworkLobbyError::SnapshotCapacityExceeded;
}

void handleSnapshotCaptureFailure()
{
    const auto& diagnostic = networkWorldLastSnapshotCaptureDiagnostic();
    if (diagnostic.failure != SnapshotCaptureFailure::SnapshotValidation) return;
    switch (diagnostic.snapshotError) {
    case SnapshotError::PayloadTooLarge:
    case SnapshotError::TooManyActors:
    case SnapshotError::TooManyCritters:
    case SnapshotError::TooManyDoors:
    case SnapshotError::TooManyScenery:
    case SnapshotError::TooManyItems:
    case SnapshotError::TooManyVariables:
    case SnapshotError::TooManyTimedEvents:
        if (snapshotCapacityFailed()) return;
        lobby.abortSnapshotCapacity();
        bootstrap.stop();
        discardReconnectTransport();
        pendingRecoveryRequest.reset();
        pendingLocalRestRequest.reset();
        deferredPeerRestCommand.reset();
        setStatus("MULTIPLAYER STOPPED: WORLD CHECKPOINT EXCEEDS CAPACITY. LOAD THE LAST SUCCESSFUL SAVE.");
        {
            char message[] = "Multiplayer stopped: world checkpoint exceeds capacity. Load the last successful save.";
            display_print(message);
        }
        return;
    default:
        return;
    }
}

bool captureRuntimeCheckpoint(EventSequence boundary, WorldSnapshot& snapshot)
{
    if (snapshotCapacityFailed()) return false;
    if (networkWorldCaptureAuthoritativeState(boundary, snapshot)) return true;
    handleSnapshotCaptureFailure();
    return false;
}

std::string playerLabel(PlayerId playerId)
{
    return playerId == kHostPlayerId ? "HOST" : "GUEST";
}

std::string playerDisplayLabel(PlayerId playerId)
{
    return "P" + std::to_string(playerId.value) + " " + networkRuntimePlayerName(playerId);
}

std::string playerNumberList(const std::vector<PlayerId>& players)
{
    std::string result;
    for (PlayerId player : players) {
        if (!result.empty()) result += ", ";
        result += "P" + std::to_string(player.value);
    }
    return result;
}

void presentPartyReadiness()
{
    if (!networkWorldActive() || networkWorldPhase() != SessionPhase::Exploration) {
        announcedExitGathering.clear();
        return;
    }
    PlayerId local = networkRuntimePresentedPlayerId();
    if (networkWorldPlayerActor(local) == nullptr) return;
    std::string identity = playerDisplayLabel(local);
    if (identity != announcedLocalIdentity) {
        announcedLocalIdentity = identity;
        std::string message = "You are " + identity + ".";
        display_print(message.data());
    }

    std::optional<ExitGatheringState> waiting;
    PlayerId source;
    for (PlayerId player : networkWorldPlayerIds()) {
        auto gathering = networkWorldExitGatheringState(player);
        if (!gathering.has_value()) continue;
        // A ready exit will be submitted by its actor. Do not ask the party
        // to gather at a different, adjacent grid while that request is sent.
        if (gathering->missingPlayers.empty()) {
            announcedExitGathering.clear();
            return;
        }
        if (!waiting.has_value()) {
            waiting = std::move(gathering);
            source = player;
        }
    }
    if (!waiting.has_value()) {
        announcedExitGathering.clear();
        return;
    }
    std::string key = std::to_string(networkWorldPhaseRevision()) + ":"
        + std::to_string(source.value) + ":"
        + std::to_string(waiting->exitId.value) + ":"
        + playerNumberList(waiting->missingPlayers);
    if (key != announcedExitGathering) {
        announcedExitGathering = std::move(key);
        std::string message = "P" + std::to_string(source.value)
            + " at exit. Gather " + playerNumberList(waiting->missingPlayers)
            + " within 4 hexes on the same level.";
        display_print(message.data());
    }
}

const CharacterCreationSheet* playerSheet(PlayerId playerId)
{
    return networkRuntimeSheet(playerId);
}

std::string trimmedChatText(const char* input)
{
    std::string text = input != nullptr ? input : "";
    text.erase(text.begin(), std::find_if(text.begin(), text.end(), [](unsigned char ch) {
        return !std::isspace(ch);
    }));
    text.erase(std::find_if(text.rbegin(), text.rend(), [](unsigned char ch) {
        return !std::isspace(ch);
    }).base(), text.end());
    return text;
}

void presentGameChatMessage(const LobbyChatMessage& message, const char* direction)
{
    std::string name = networkRuntimePlayerName(message.playerId);
    agentJournalWriteChat(direction, message.playerId.value, name.c_str(), message.text.c_str());
    std::array<char, 128> monitorText = {};
    std::snprintf(monitorText.data(), monitorText.size(), "P%u %s: %s",
        message.playerId.value, name.c_str(), message.text.c_str());
    display_print(monitorText.data());

    Object* actor = networkWorldPlayerActor(message.playerId);
    if (actor == nullptr || actor->elevation != map_elevation) {
        return;
    }
    std::array<char, kMaxLobbyChatMessageLength + 1> floatingText = {};
    std::snprintf(floatingText.data(), floatingText.size(), "%s", message.text.c_str());
    Rect rect;
    if (text_object_create(actor,
            floatingText.data(),
            101,
            colorTable[32747],
            colorTable[0],
            &rect)
        != -1) {
        tile_refresh_rect(&rect, actor->elevation);
    }
}

void presentPendingGameChatMessages()
{
    while (std::optional<LobbyChatMessage> message = lobby.takeChatMessage()) {
        if (smokeTestEnabled && smokeNativeRoster && configuredPlayers > 2
            && launchOptions.mode == NetworkLaunchMode::Join
            && message->playerId == kHostPlayerId
            && message->text == "All players are ready. The shared game is starting.") {
            smokeRosterHostReleased = true;
        }
        if (smokeRosterWorldMapProposer != 0) {
            unsigned leg = 0;
            int map = -1;
            int x = -1;
            int y = -1;
            unsigned long long boundary = 0;
            unsigned long long digest = 0;
            if (message->playerId == kHostPlayerId
                && std::sscanf(message->text.c_str(), "Roster world-map begin %u %d %d %d", &leg, &map, &x, &y) == 4
                && leg == rosterWorldMapSmoke.leg + 1 && leg <= 2) {
                rosterWorldMapSmoke = {};
                rosterWorldMapSmoke.leg = leg;
                rosterWorldMapSmoke.destinationMap = map;
                rosterWorldMapSmoke.targetX = x;
                rosterWorldMapSmoke.targetY = y;
                rosterWorldMapSmoke.begun = true;
            }
            if (message->playerId == kHostPlayerId
                && std::sscanf(message->text.c_str(), "Roster world-map checkpoint %u %llu %llu", &leg, &boundary, &digest) == 3
                && leg == rosterWorldMapSmoke.leg) {
                rosterWorldMapSmoke.expectedBoundary = boundary;
                rosterWorldMapSmoke.expectedDigest = digest;
            }
            if (launchOptions.mode == NetworkLaunchMode::Host
                && message->playerId.value >= 2 && message->playerId.value <= configuredPlayers
                && std::sscanf(message->text.c_str(), "Roster world-map arrived %u %d", &leg, &map) == 2
                && leg == rosterWorldMapSmoke.leg && map == rosterWorldMapSmoke.destinationMap)
                rosterWorldMapSmoke.arrivals |= 1u << message->playerId.value;
        }
        if (smokeTestEnabled && smokeScenario == SmokeScenario::WorldMapTravel) {
            if (launchOptions.mode == NetworkLaunchMode::Host && message->playerId == kGuestPlayerId
                && (message->text == "World-map smoke native arrival complete"
                    || message->text == "World-map smoke host completion received"))
                smokeWorldMapPeerCompleted = true;
            if (launchOptions.mode == NetworkLaunchMode::Join && message->playerId == kHostPlayerId
                && message->text == "World-map smoke host completion confirmed")
                smokeWorldMapPeerCompleted = true;
        }
        if (smokeRosterTrade) {
            if (message->playerId == PlayerId { 2 } && message->text == "Trade observers are ready")
                rosterTradeSmoke.observersReady = true;
            if (message->playerId == kHostPlayerId && message->text == "Trade offers may proceed")
                rosterTradeSmoke.offersAllowed = true;
        }
        if (smokeRosterRewards && message->playerId.value >= 2 && message->playerId.value <= 4
            && message->text == "Party reward replicas are ready")
            rosterRewardSmoke.replicasReady[message->playerId.value] = true;
        if (smokeRosterEncounter && message->playerId.value >= 2 && message->playerId.value <= 4
            && message->text == "Roster encounter replicas are complete")
            rosterEncounterSmoke.replicasCompleted[message->playerId.value] = true;
        if (smokeRosterCompanions && message->playerId.value >= 2 && message->playerId.value <= 4
            && message->text == "Roster companion replicas are complete")
            rosterCompanionSmoke.replicasCompleted[message->playerId.value] = true;
        if (smokeRosterDialogueProposer != 0) {
            unsigned long long continuationRevision = 0;
            if (message->playerId == PlayerId { 4 }
                && std::sscanf(message->text.c_str(), "Roster dialogue continuation %llu", &continuationRevision) == 1)
                rosterDialogueSmoke.continuationObservedRevision = continuationRevision;
            if (message->playerId == kHostPlayerId && message->text == "Roster dialogue may begin")
                rosterDialogueSmoke.mayBegin = true;
            if (message->playerId.value >= 2 && message->playerId.value <= 4
                && message->text == "Roster dialogue replicas are complete")
                rosterDialogueSmoke.replicasCompleted[message->playerId.value] = true;
        }
        presentGameChatMessage(*message, "incoming");
    }
}

const char* phaseLabel(SessionPhase phase)
{
    switch (phase) {
    case SessionPhase::Lobby:
        return "lobby";
    case SessionPhase::Loading:
        return "loading";
    case SessionPhase::Exploration:
        return "exploration";
    case SessionPhase::Combat:
        return "combat";
    case SessionPhase::Dialogue:
        return "dialogue";
    case SessionPhase::Transition:
        return "transition";
    case SessionPhase::Ending:
        return "ending";
    }
    return "unknown";
}

AgentJournalActorState actorJournalState(PlayerId playerId, bool local)
{
    AgentJournalActorState state;
    state.playerId = playerId.value;
    state.local = local;
    state.name = networkRuntimePlayerName(playerId);
    Object* actor = networkWorldPlayerActor(playerId);
    if (actor != nullptr) {
        if (std::optional<EntityId> entityId = networkWorldFindEntity(actor)) {
            state.entityId = entityId->value;
        }
        state.tile = actor->tile;
        state.elevation = actor->elevation;
        state.rotation = actor->rotation;
        if (actor->elevation == map_elevation) {
            Rect bounds;
            obj_bound(actor, &bounds);
            state.screenX = (bounds.ulx + bounds.lrx) / 2;
            state.screenY = (bounds.uly + bounds.lry) / 2;
        }
        state.hitPoints = critter_get_hits(actor);
        state.actionPoints = actor->data.critter.combat.ap;
        state.poison = critter_get_poison(actor);
        state.radiation = critter_get_rads(actor);
    }
    return state;
}

bool isOnScreen(const Rect& bounds)
{
    return bounds.lrx >= 0
        && bounds.lry >= 0
        && bounds.ulx < screenGetWidth()
        && bounds.uly < screenGetHeight();
}

std::string critterDisposition(Object* critter, Object* localActor)
{
    if (critter_is_dead(critter)) {
        return "dead";
    }
    int playerTeam = localActor->data.critter.combat.team;
    if (critter->data.critter.combat.team == playerTeam) {
        return "friendly";
    }

    Object* whoHitCritter = critter->data.critter.combat.whoHitMe;
    bool attackedByPlayer = playerStateForActor(whoHitCritter) != nullptr;
    auto wasAttackedByCritterTeam = [&](Object* player) {
        Object* attacker = player != nullptr ? player->data.critter.combat.whoHitMe : nullptr;
        return attacker != nullptr
            && attacker->data.critter.combat.team == critter->data.critter.combat.team;
    };
    bool playerAttacked = false;
    for (PlayerId id : networkWorldPlayerIds()) playerAttacked = playerAttacked || wasAttackedByCritterTeam(networkWorldPlayerActor(id));
    if (attackedByPlayer || playerAttacked || combat_is_critter_involved(critter)) {
        return "hostile";
    }
    return "neutral";
}

std::vector<AgentJournalCritterState> visibleCritterJournalStates(Object* localActor)
{
    std::vector<AgentJournalCritterState> states;
    Object** critters = nullptr;
    int critterCount = obj_create_list(-1, map_elevation, OBJ_TYPE_CRITTER, &critters);
    for (int index = 0; index < critterCount; index++) {
        Object* critter = critters[index];
        if (critter == nullptr
            || playerStateForActor(critter) != nullptr
            || critter->tile < 0
            || (critter->flags & OBJECT_HIDDEN) != 0) {
            continue;
        }
        Rect bounds;
        obj_bound(critter, &bounds);
        if (!isOnScreen(bounds)) {
            continue;
        }

        AgentJournalCritterState state;
        if (std::optional<EntityId> entityId = networkWorldFindEntity(critter)) {
            state.entityId = entityId->value;
        }
        state.pid = critter->pid;
        const char* name = object_name(critter);
        state.name = name != nullptr ? name : "";
        state.disposition = critterDisposition(critter, localActor);
        state.team = critter->data.critter.combat.team;
        state.tile = critter->tile;
        state.elevation = critter->elevation;
        state.rotation = critter->rotation;
        state.screenX = (bounds.ulx + bounds.lrx) / 2;
        state.screenY = (bounds.uly + bounds.lry) / 2;
        state.distance = obj_dist(localActor, critter);
        state.hitPoints = critter_get_hits(critter);
        states.push_back(std::move(state));
    }
    if (critters != nullptr) {
        obj_delete_list(critters);
    }
    std::sort(states.begin(), states.end(), [](const auto& left, const auto& right) {
        if (left.entityId != right.entityId) {
            return left.entityId < right.entityId;
        }
        if (left.tile != right.tile) {
            return left.tile < right.tile;
        }
        return left.pid < right.pid;
    });
    return states;
}

std::vector<AgentJournalInventoryItemState> localInventoryJournalStates(Object* localActor)
{
    std::vector<AgentJournalInventoryItemState> states;
    if (localActor == nullptr) {
        return states;
    }
    const Inventory& inventory = localActor->data.inventory;
    for (int index = 0; index < inventory.length; index++) {
        Object* item = inventory.items[index].item;
        if (item == nullptr || inventory.items[index].quantity <= 0) {
            continue;
        }
        std::optional<EntityId> entityId = networkWorldFindEntity(item);
        if (!entityId.has_value()) {
            continue;
        }
        AgentJournalInventoryItemState state;
        state.entityId = entityId->value;
        state.inventoryIndex = index;
        state.holderId = networkWorldFindEntity(localActor).value_or(EntityId {}).value;
        state.pid = item->pid;
        const char* name = object_name(item);
        state.name = name != nullptr ? name : "";
        state.quantity = static_cast<std::uint32_t>(inventory.items[index].quantity);
        state.equipped = (item->flags & (OBJECT_EQUIPPED | OBJECT_USED)) != 0;
        state.leftHand = (item->flags & OBJECT_IN_LEFT_HAND) != 0;
        state.rightHand = (item->flags & OBJECT_IN_RIGHT_HAND) != 0;
        state.armor = (item->flags & OBJECT_WORN) != 0;
        state.ammo = item_get_type(item) == ITEM_TYPE_WEAPON || item_get_type(item) == ITEM_TYPE_AMMO
            ? item_w_curr_ammo(item) : -1;
        states.push_back(std::move(state));
    }
    std::sort(states.begin(), states.end(), [](const auto& left, const auto& right) {
        return left.entityId < right.entityId;
    });
    return states;
}

std::vector<AgentJournalInteractableState> visibleInteractableJournalStates(Object* localActor)
{
    std::vector<AgentJournalInteractableState> states;
    auto appendType = [&](int objectType) {
        Object** objects = nullptr;
        int objectCount = obj_create_list(-1, map_elevation, objectType, &objects);
        for (int index = 0; index < objectCount; index++) {
            Object* object = objects[index];
            bool exitGrid = object != nullptr
                && objectType == OBJ_TYPE_MISC
                && object->pid >= PROTO_ID_0x5000010
                && object->pid <= PROTO_ID_0x5000017;
            if (object == nullptr
                || object->owner != nullptr
                || object->tile < 0
                || (objectType == OBJ_TYPE_MISC && !exitGrid)
                || ((object->flags & OBJECT_HIDDEN) != 0 && !exitGrid)) {
                continue;
            }
            bool door = obj_is_a_portal(object);
            bool container = objectType == OBJ_TYPE_ITEM
                && item_get_type(object) == ITEM_TYPE_CONTAINER;
            int sceneryType = -1;
            Proto* sceneryProto = nullptr;
            bool sceneryTransition = objectType == OBJ_TYPE_SCENERY
                && proto_ptr(object->pid, &sceneryProto) == 0
                && ((sceneryType = sceneryProto->scenery.type) == SCENERY_TYPE_STAIRS
                    || sceneryType == SCENERY_TYPE_LADDER_UP
                    || sceneryType == SCENERY_TYPE_LADDER_DOWN);
            std::optional<EntityId> entityId = networkWorldFindEntity(object);
            if (!entityId.has_value()) {
                continue;
            }
            Rect bounds;
            obj_bound(object, &bounds);
            if (!isOnScreen(bounds)) {
                continue;
            }

            AgentJournalInteractableState state;
            state.entityId = entityId->value;
            state.pid = object->pid;
            state.kind = exitGrid ? "exit" : sceneryTransition
                    ? sceneryType == SCENERY_TYPE_STAIRS ? "stairs" : "ladder"
                : door                                ? "door"
                : container                           ? "container"
                : objectType == OBJ_TYPE_SCENERY      ? "scenery"
                                                      : "item";
            const char* name = object_name(object);
            state.name = name != nullptr ? name : "";
            state.tile = object->tile;
            state.elevation = object->elevation;
            state.screenX = (bounds.ulx + bounds.lrx) / 2;
            state.screenY = (bounds.uly + bounds.lry) / 2;
            state.distance = obj_dist(localActor, object);
            if (door || container) {
                state.open = obj_is_open(object) != 0;
                state.locked = obj_is_locked(object);
            }
            states.push_back(std::move(state));
        }
        if (objects != nullptr) {
            obj_delete_list(objects);
        }
    };
    appendType(OBJ_TYPE_SCENERY);
    appendType(OBJ_TYPE_ITEM);
    appendType(OBJ_TYPE_MISC);
    std::sort(states.begin(), states.end(), [](const auto& left, const auto& right) {
        if (left.entityId != right.entityId) {
            return left.entityId < right.entityId;
        }
        if (left.tile != right.tile) {
            return left.tile < right.tile;
        }
        return left.pid < right.pid;
    });
    return states;
}

bool agentStartupProbeEnabled()
{
    const char* enabled = std::getenv("FALLOUT_AGENT_STARTUP_PROBE");
    return !smokeTestEnabled && agentJournalEnabled()
        && enabled != nullptr && std::strcmp(enabled, "1") == 0;
}

void beginAgentStartupLiveProbe()
{
    if (!agentStartupProbeEnabled()) return;
    if (launchOptions.mode == NetworkLaunchMode::Join) {
        agentStartupProbe.liveCounts = {};
        agentStartupProbe.liveProbeActive = true;
        engineExecutionProbeBegin();
    }
    agentStartupProbe.nextReport = {};
}

void reportAgentStartupProbe()
{
    if (!agentStartupProbeEnabled() || launchOptions.mode == NetworkLaunchMode::Disabled) return;
    const auto now = std::chrono::steady_clock::now();
    if (agentStartupProbe.nextReport.time_since_epoch().count() != 0
        && now < agentStartupProbe.nextReport) return;
    agentStartupProbe.nextReport = now + std::chrono::milliseconds(200);
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    const SessionId currentSession = host && configuredPlayers > 2
        ? rosterBootstrap.sessionId() : bootstrap.sessionId();
    const PlayerId local = host ? kHostPlayerId : bootstrap.localPlayerId();
    const auto pin = host && configuredPlayers > 2 ? rosterBootstrap.identity() : bootstrap.peerIdentity();
    const ReconnectToken credential = bootstrap.reconnectToken();
    if (currentSession.value != 0 && currentSession != agentStartupProbe.credentialSession) {
        agentStartupProbe.credentialSession = currentSession;
        agentStartupProbe.credential.reset();
        agentStartupProbe.pin.reset();
    }
    const bool credentialValid = !host && isValid(credential);
    if (credentialValid && !agentStartupProbe.credential.has_value()) agentStartupProbe.credential = credential;
    if (pin.has_value() && !agentStartupProbe.pin.has_value()) agentStartupProbe.pin = pin;
    const bool credentialUnchanged = credentialValid && agentStartupProbe.credential.has_value()
        && reconnectTokensEqual(credential, *agentStartupProbe.credential);
    const bool pinUnchanged = pin.has_value() && agentStartupProbe.pin == pin;
    if (agentStartupProbe.liveProbeActive) {
        const auto delta = engineExecutionProbeEnd();
        agentStartupProbe.liveCounts.scriptProcedures += delta.scriptProcedures;
        agentStartupProbe.liveCounts.combatAttacks += delta.combatAttacks;
        agentStartupProbe.liveCounts.randomDraws += delta.randomDraws;
        engineExecutionProbeBegin();
    }
    char text[768];
    std::snprintf(text, sizeof(text),
        "{\"local\":%u,\"session\":%llu,\"world_active\":%d,\"replica_ready\":%d,\"startup_waiting\":%d,"
        "\"queued_events\":%zu,\"queued_checkpoints\":%zu,\"queued_recovery_snapshots\":%zu,\"applied\":%llu,"
        "\"credential_valid\":%d,\"credential_unchanged\":%d,\"pin_valid\":%d,\"pin_unchanged\":%d,"
        "\"live_probe_active\":%d,\"live_scripts\":%u,\"live_attacks\":%u,\"live_rng\":%u}",
        local.value, static_cast<unsigned long long>(currentSession.value), networkWorldActive(), replicaWorldReady, initialHostWorldWaiting,
        lobby.queuedPeerEventCount(), lobby.queuedAuthoritativeStateCount(), lobby.queuedRecoverySnapshotCount(),
        static_cast<unsigned long long>(lobby.lastAppliedEvent().value), credentialValid, credentialUnchanged,
        pin.has_value(), pinUnchanged, agentStartupProbe.liveProbeActive,
        agentStartupProbe.liveCounts.scriptProcedures, agentStartupProbe.liveCounts.combatAttacks,
        agentStartupProbe.liveCounts.randomDraws);
    agentJournalWriteText("multiplayer_startup_probe", text);
}

void reportAgentWorldState()
{
    if (!agentJournalEnabled()) {
        return;
    }
    reportAgentStartupProbe();
    if (!networkWorldActive()) {
        agentJournalWriteWorldExit();
        nextAgentWorldReport = {};
        return;
    }
    auto now = std::chrono::steady_clock::now();
    if (nextAgentWorldReport.time_since_epoch().count() != 0 && now < nextAgentWorldReport) {
        return;
    }
    nextAgentWorldReport = now + std::chrono::milliseconds(200);
    bool hostIsLocal = launchOptions.mode == NetworkLaunchMode::Host;
    AgentJournalWorldState state;
    state.map = map_data.name;
    state.phase = phaseLabel(networkWorldPhase());
    state.connected = networkRuntimeConnected();
    state.combat = networkWorldPhase() == SessionPhase::Combat;
    state.lootWindowOpen = inven_loot_window_is_active();
    state.combatTurnRevision = networkWorldCombatTurnRevision();
    state.combatOwnerPlayerId = networkWorldActiveCombatOwner().value_or(PlayerId {}).value;
    state.pendingRestMinutes = networkWorldPendingRestMinutes();
    state.pendingRestProposerId = networkWorldPendingRestProposer().value;
    state.pendingRestProposerName = networkWorldPendingRestProposerName();
    if (const auto* presentation = networkWorldDialoguePresentation()) {
        AgentJournalWorldState::Dialogue dialogue;
        dialogue.revision = presentation->revision;
        dialogue.talkerPlayerId = networkWorldCombatOwner(
            networkWorldFindObject(presentation->actorId)).value_or(PlayerId {}).value;
        dialogue.targetId = presentation->targetId.value;
        dialogue.reply = presentation->reply;
        dialogue.options = presentation->options;
        for (const DialogueBallot& ballot : networkWorldDialogueBallots()) {
            dialogue.votes.push_back({ ballot.playerId.value,
                ballot.option.has_value() ? static_cast<int>(*ballot.option) + 1 : 0,
                ballot.connected });
        }
        state.dialogue = std::move(dialogue);
    }
    if (std::optional<DirectTradeState> activeTrade
        = networkWorldDirectTradeState()) {
        AgentJournalWorldState::Trade trade;
        trade.id = activeTrade->tradeId;
        trade.revision = activeTrade->revision;
        for (const DirectTradeParticipant& source
            : activeTrade->participants) {
            AgentJournalWorldState::Trade::Participant participant;
            participant.playerId = source.playerId.value;
            participant.actorId = source.actorId.value;
            participant.caps = source.offer.caps;
            participant.confirmed
                = source.confirmedRevision == activeTrade->revision;
            for (const DirectTradeItemOffer& item : source.offer.items) {
                participant.items.push_back({ item.itemId.value,
                    item.quantity });
            }
            trade.participants.push_back(std::move(participant));
        }
        state.trade = std::move(trade);
    }
    if (const auto* barter = networkWorldNpcBarterState()) {
        AgentJournalWorldState::Trade trade;
        trade.id = barter->sellerId.value; trade.revision = barter->revision; trade.npc = true;
        trade.offeredValue = barter->offeredValue; trade.askingValue = barter->askingValue;
        trade.status = static_cast<unsigned>(barter->status);
        for (int side = 0; side < 2; ++side) {
            auto actorId = side == 0 ? barter->buyerId : barter->sellerId;
            const auto& offer = side == 0 ? barter->buyerOffer : barter->sellerOffer;
            AgentJournalWorldState::Trade::Participant participant;
            participant.actorId = actorId.value;
            participant.playerId = networkWorldCombatOwner(networkWorldFindObject(actorId)).value_or(PlayerId {}).value;
            participant.caps = offer.caps;
            for (const auto& item : offer.items) participant.items.push_back({ item.itemId.value, item.quantity });
            trade.participants.push_back(std::move(participant));
        }
        state.trade = std::move(trade);
    }
    for (const SharedActivityEntry& entry : networkWorldSharedActivity()) {
        state.sharedActivity.push_back({ entry.id, entry.sourceId.value,
            entry.sourceName,
            entry.kind == SharedActivityKind::Quest ? "quest"
                : entry.kind == SharedActivityKind::Discovery ? "discovery"
                : "world_outcome",
            entry.subject, entry.value, entry.text });
    }
    state.localPlayerId = networkRuntimePresentedPlayerId().value;
    for (PlayerId id : networkWorldPlayerIds()) {
        state.players.push_back(actorJournalState(id, id.value == state.localPlayerId));
    }
    state.host = actorJournalState(kHostPlayerId, state.localPlayerId == kHostPlayerId.value);
    state.guest = actorJournalState(kGuestPlayerId, state.localPlayerId == kGuestPlayerId.value);
    Object* localActor = networkWorldPlayerActor(networkRuntimePresentedPlayerId());
    if (localActor != nullptr) {
        state.localInventory = localInventoryJournalStates(localActor);
        std::vector<Object*> holders { localActor };
        std::unordered_set<Object*> visited { localActor };
        for (std::size_t index = 0; index < holders.size(); ++index) {
            Object* holder = holders[index];
            if (holder != localActor) {
                auto contents = localInventoryJournalStates(holder);
                state.containedInventory.insert(state.containedInventory.end(), contents.begin(), contents.end());
            }
            for (int slot = 0; slot < holder->data.inventory.length; ++slot) {
                Object* item = holder->data.inventory.items[slot].item;
                if (item != nullptr && item->data.inventory.length > 0 && visited.insert(item).second)
                    holders.push_back(item);
            }
        }
        state.visibleCritters = visibleCritterJournalStates(localActor);
        state.visibleInteractables = visibleInteractableJournalStates(localActor);
    }
    agentJournalWriteWorldState(state);
}

void reportLobbyStatus()
{
    if (snapshotCapacityFailed()) return;
    if (configuredPlayers > 2 && !rosterGameplayStarted) {
        std::size_t submitted = 0;
        for (std::uint32_t id = 1; id <= configuredPlayers; ++id) {
            if (rosterLobby.sheet(PlayerId { id }) != nullptr) ++submitted;
        }
        if (rosterLobby.state() == NetworkLobbyState::Failed || rosterLobby.state() == NetworkLobbyState::Disconnected) {
            setStatus(std::string("MULTIPLAYER ROSTER LOBBY FAILED: ") + networkLobbyErrorMessage(rosterLobby.error()));
        } else if (rosterLobby.state() == NetworkLobbyState::Ready) {
            setStatus("MULTIPLAYER LOBBY READY: " + std::to_string(configuredPlayers) + " PLAYERS");
        } else {
            setStatus("MULTIPLAYER: " + std::to_string(submitted) + "/" + std::to_string(configuredPlayers) + " CHARACTERS READY");
        }
        return;
    }
    if (configuredPlayers > 2) {
        setStatus("MULTIPLAYER GAME STARTED: " + std::to_string(configuredPlayers) + " PLAYERS");
        return;
    }
    NetworkLobbyState state = lobby.state();
    const CharacterCreationSheet* local = lobby.localSheet();
    const CharacterCreationSheet* peer = lobby.peerSheet();

    if (state == NetworkLobbyState::Waiting) {
        if (local != nullptr && peer == nullptr) {
            setStatus("MULTIPLAYER: CHARACTER SENT, WAITING FOR THE OTHER PLAYER");
        } else if (local == nullptr && peer != nullptr) {
            setStatus("MULTIPLAYER: OTHER PLAYER READY, CHOOSE NEW GAME");
        } else {
            setStatus(configuredPlayers > 2
            ? "MULTIPLAYER CONNECTED: ALL PLAYERS CHOOSE NEW GAME"
            : "MULTIPLAYER CONNECTED: BOTH PLAYERS CHOOSE NEW GAME");
        }
    } else if (state == NetworkLobbyState::Ready && local != nullptr && peer != nullptr) {
        const CharacterCreationSheet* host = local->playerId == kHostPlayerId ? local : peer;
        const CharacterCreationSheet* guest = local->playerId == kGuestPlayerId ? local : peer;
        if (lobby.startRequested()) {
            setStatus("MULTIPLAYER GAME STARTED: " + networkRuntimePlayerName(host->playerId)
                + " + " + networkRuntimePlayerName(guest->playerId));
        } else {
            setStatus("MULTIPLAYER LOBBY READY: " + host->name + " + " + guest->name);
        }
    } else if (state == NetworkLobbyState::Disconnected) {
        setStatus(launchOptions.mode == NetworkLaunchMode::Host
                ? "MULTIPLAYER: GUEST DISCONNECTED, WAITING FOR RECONNECT"
                : "MULTIPLAYER: CONNECTION LOST, RECONNECTING");
    } else if (state == NetworkLobbyState::Rejected) {
        setStatus(std::string("MULTIPLAYER CHARACTER REJECTED: ") + characterLobbyErrorMessage(lobby.sheetError()));
    } else if (state == NetworkLobbyState::Failed) {
        setStatus(std::string("MULTIPLAYER LOBBY FAILED: ") + networkLobbyErrorMessage(lobby.error()));
    }
}

bool sendReconnectHandshake(Transport& transport, const HandshakeMessage& message)
{
    ProtocolEnvelope envelope;
    envelope.sequence = 1;
    Packet packet;
    return encodeHandshakeMessage(message, envelope) == HandshakeError::None
        && encodeEnvelope(envelope, packet) == ProtocolError::None
        && transport.send(std::move(packet)) == TransportSendResult::Sent;
}

std::optional<HandshakeMessage> receiveReconnectHandshake(Transport& transport)
{
    std::optional<Packet> packet = transport.receive();
    if (!packet.has_value()) {
        return std::nullopt;
    }
    ProtocolDecodeResult envelope = decodeEnvelope(*packet);
    if (!envelope || envelope.envelope.sequence != 1) {
        transport.close();
        return std::nullopt;
    }
    HandshakeDecodeResult handshake = decodeHandshakeMessage(envelope.envelope);
    if (!handshake) {
        transport.close();
        return std::nullopt;
    }
    return std::move(handshake.message);
}

void discardReconnectTransport()
{
    if (reconnectTransport != nullptr) {
        reconnectTransport->close();
        reconnectTransport.reset();
    }
}

void pollReconnect()
{
    if (configuredPlayers > 2 && launchOptions.mode == NetworkLaunchMode::Host) {
        rosterBootstrap.setLatestEvent(lobby.latestAuthoritativeEvent());
        for (PlayerId id : networkWorldPlayerIds()) {
            if (id != kHostPlayerId && !lobby.peerConnected(id)) rosterBootstrap.markPeerDisconnected(id);
        }
        rosterBootstrap.poll();
        while (auto peer = rosterBootstrap.takeReconnectPeer()) {
            PlayerId id = peer->playerId;
            EventSequence boundary = peer->lastAppliedEvent;
            if (!lobby.reattachPeerTransport(NetworkPeerStream { id, std::move(peer->transport), 2, 2 })
                || !lobby.queueRecovery(id, boundary)) {
                debug_printf("Multiplayer peer reconnect could not be attached.\n");
            } else {
                if (std::find(rosterSmokeReconnectedPlayers.begin(), rosterSmokeReconnectedPlayers.end(), id)
                    == rosterSmokeReconnectedPlayers.end()) rosterSmokeReconnectedPlayers.push_back(id);
                std::fprintf(stderr, "MULTIPLAYER_ROSTER_RECONNECTED player=%u boundary=%llu\n", id.value,
                    static_cast<unsigned long long>(boundary.value));
            }
        }
        return;
    }
    if (lobby.state() != NetworkLobbyState::Disconnected) {
        discardReconnectTransport();
        return;
    }

    auto now = std::chrono::steady_clock::now();
    if (reconnectTransport != nullptr
        && (now >= reconnectDeadline || !reconnectTransport->isConnected())) {
        discardReconnectTransport();
        nextReconnectAttempt = now + std::chrono::milliseconds(500);
    }

    if (launchOptions.mode == NetworkLaunchMode::Host) {
        if (reconnectTransport == nullptr) {
            reconnectTransport = bootstrap.acceptReconnectTransport();
            if (reconnectTransport == nullptr) {
                return;
            }
            reconnectDeadline = now + std::chrono::seconds(5);
        }

        std::optional<HandshakeMessage> message = receiveReconnectHandshake(*reconnectTransport);
        if (!message.has_value()) {
            return;
        }
        const ReconnectHello* reconnect = std::get_if<ReconnectHello>(&*message);
        if (reconnect == nullptr
            || reconnect->sessionId != bootstrap.sessionId()
            || reconnect->playerId != kGuestPlayerId
            || !reconnectTokens.validate(reconnect->sessionId, reconnect->playerId, reconnect->reconnectToken)
            || reconnect->lastAppliedEvent.value > lobby.latestAuthoritativeEvent().value) {
            sendReconnectHandshake(*reconnectTransport,
                HandshakeRejected { HandshakeRejection::InvalidReconnect });
            discardReconnectTransport();
            return;
        }
        EventSequence lastApplied = reconnect->lastAppliedEvent;
        if (!sendReconnectHandshake(*reconnectTransport,
                ReconnectWelcome { bootstrap.sessionId(), lobby.latestAuthoritativeEvent() })
            || !lobby.reattachTransport(std::move(reconnectTransport))
            || !lobby.queueRecovery(lastApplied)) {
            discardReconnectTransport();
            return;
        }
        setStatus("MULTIPLAYER: GUEST RECONNECTED, RESYNCHRONIZING");
        if (smokeScenario == SmokeScenario::CombatReconnect) {
            smokeCombatHostReattached = true;
            smokeCombatReconnectRequested = true;
        }
        return;
    }

    if (reconnectTransport == nullptr) {
        if (now < nextReconnectAttempt) {
            return;
        }
        std::optional<TransportPeerIdentity> identity = bootstrap.peerIdentity();
        if (!identity.has_value()) {
            setStatus("MULTIPLAYER RECONNECT FAILED: MISSING HOST IDENTITY");
            return;
        }
        TcpConnectResult connection = connectTcp(
            launchOptions.address, launchOptions.port, 250, identity);
        if (!connection) {
            nextReconnectAttempt = now + std::chrono::milliseconds(500);
            return;
        }
        reconnectTransport = std::move(connection.transport);
        reconnectLastApplied = lobby.lastAppliedEvent();
        reconnectDeadline = now + std::chrono::seconds(5);
        if (!sendReconnectHandshake(*reconnectTransport,
                ReconnectHello { bootstrap.sessionId(), networkRuntimePresentedPlayerId(),
                    bootstrap.reconnectToken(), reconnectLastApplied })) {
            discardReconnectTransport();
            nextReconnectAttempt = now + std::chrono::milliseconds(500);
            return;
        }
    }

    std::optional<HandshakeMessage> message = receiveReconnectHandshake(*reconnectTransport);
    if (!message.has_value()) {
        return;
    }
    const ReconnectWelcome* welcome = std::get_if<ReconnectWelcome>(&*message);
    if (welcome == nullptr
        || welcome->sessionId != bootstrap.sessionId()
        || welcome->latestEvent.value < reconnectLastApplied.value
        || !lobby.reattachTransport(std::move(reconnectTransport))
        || !lobby.beginReconnectRecovery(reconnectLastApplied)) {
        discardReconnectTransport();
        nextReconnectAttempt = now + std::chrono::milliseconds(500);
        return;
    }
    setStatus("MULTIPLAYER: RECONNECTED, RESYNCHRONIZING");
}

bool confirmEndingAndDrain(std::uint32_t revision)
{
    if (!lobby.confirmSessionEndingApplied(revision)) return false;

    // TLS accepts queued frames before the socket has written them. Terminal
    // presentation may return straight into process shutdown, so give this last
    // acknowledgement a bounded transport pump before the guest can exit.
    auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
    while (lobby.state() == NetworkLobbyState::Ready
        && std::chrono::steady_clock::now() < deadline) {
        lobby.poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

void pumpStableStoryRecovery()
{
    if (configuredPlayers <= 2 || !storyPlaying || launchOptions.mode != NetworkLaunchMode::Host
        || stableStoryCheckpoint == nullptr) return;

    // A movie can run inside an attack script before the command returns.
    // Reconnect from the complete state captured at the presentation boundary,
    // without executing queued gameplay or capturing unfinished combat effects.
    pollReconnect();
    if (stableStoryCheckpoint->lastIncludedEvent != lobby.latestAuthoritativeEvent()) return;
    for (std::size_t handled = 0; handled + 1 < configuredPlayers; handled++) {
        if (!pendingRosterRecoveryRequest.has_value())
            pendingRosterRecoveryRequest = lobby.takePeerRecoveryRequest();
        if (!pendingRosterRecoveryRequest.has_value()) break;
        if (!lobby.peerConnected(pendingRosterRecoveryRequest->playerId)) {
            pendingRosterRecoveryRequest.reset();
            continue;
        }
        WorldSnapshot recovery = *stableStoryCheckpoint;
        recovery.story = networkWorldStory();
        bool sent = lobby.sendRecovery(pendingRosterRecoveryRequest->playerId,
            pendingRosterRecoveryRequest->lastApplied, recovery);
        if (sent || !lobby.peerConnected(pendingRosterRecoveryRequest->playerId))
            pendingRosterRecoveryRequest.reset();
        if (!sent) break;
    }
}

bool startLobby()
{
    std::unique_ptr<Transport> transport = bootstrap.takeTransport();
    lobbyStarted = true;
    if (!lobby.start(launchOptions.mode, bootstrap.sessionId(), std::move(transport))) {
        setStatus(std::string("MULTIPLAYER LOBBY FAILED: ") + networkLobbyErrorMessage(lobby.error()));
        return false;
    }
    if (pendingLocalSheet.has_value()) {
        CharacterLobbyError error = lobby.submitLocalSheet(*pendingLocalSheet);
        if (error != CharacterLobbyError::None) {
            setStatus(std::string("MULTIPLAYER CHARACTER REJECTED: ") + characterLobbyErrorMessage(error));
            return false;
        }
    }
    reportLobbyStatus();
    return true;
}

void reportState();

void pollRosterPregame()
{
    if (rosterGameplayStarted) return;
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        rosterBootstrap.poll();
        for (const auto& admitted : rosterBootstrap.peers()) {
            if (!admitted.transportAvailable) continue;
            auto peer = rosterBootstrap.takePeer(admitted.playerId);
            if (!peer.has_value()) continue;
            if (reconnectTokens.install(peer->playerId, peer->reconnectToken) != ReconnectTokenError::None
                || !rosterLobby.attachPeer(peer->playerId, std::move(peer->transport))) {
                setStatus("MULTIPLAYER ROSTER LOBBY FAILED: PEER HANDOFF");
                rosterLobby.stop();
                return;
            }
        }
    } else {
        bootstrap.poll();
        if (!rosterPregameStarted && bootstrap.state() == NetworkBootstrapState::Connected) {
            rosterPregameStarted = rosterLobby.startGuest(bootstrap.sessionId(), bootstrap.localPlayerId(),
                configuredPlayers, bootstrap.takeTransport());
        }
        if (!rosterPregameStarted) {
            reportState();
            return;
        }
    }
    if (pendingLocalSheet.has_value() && rosterLobby.sheet(networkRuntimePresentedPlayerId()) == nullptr
        && rosterLobby.state() == NetworkLobbyState::Waiting) {
        pendingLocalSheet->playerId = networkRuntimePresentedPlayerId();
        auto error = rosterLobby.submitLocalSheet(*pendingLocalSheet);
        if (error != CharacterLobbyError::None) {
            setStatus(std::string("MULTIPLAYER CHARACTER REJECTED: ") + characterLobbyErrorMessage(error));
            return;
        }
    }
    rosterLobby.poll();
    reportLobbyStatus();
    if (!rosterLobby.startRequested()) return;
    rosterSheets.clear();
    for (std::uint32_t id = 1; id <= configuredPlayers; ++id) {
        const auto* accepted = rosterLobby.sheet(PlayerId { id });
        if (accepted == nullptr) {
            setStatus("MULTIPLAYER ROSTER LOBBY FAILED: INCOMPLETE ROSTER");
            return;
        }
        rosterSheets.push_back(*accepted);
    }
    bool started = false;
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        std::vector<NetworkPeerStream> streams;
        for (std::uint32_t id = 2; id <= configuredPlayers; ++id) {
            auto stream = rosterLobby.takePeerStream(PlayerId { id });
            if (!stream.has_value()) return;
            streams.push_back(std::move(*stream));
        }
        started = lobby.startRosterHost(rosterBootstrap.sessionId(), rosterSheets, std::move(streams));
    } else {
        auto stream = rosterLobby.takePeerStream(kHostPlayerId);
        started = stream.has_value() && lobby.startRosterGuest(bootstrap.sessionId(), bootstrap.localPlayerId(),
            rosterSheets, std::move(*stream));
    }
    rosterGameplayStarted = lobbyStarted = started;
    if (!started) setStatus("MULTIPLAYER ROSTER GAMEPLAY FAILED: STREAM HANDOFF");
}

void reportState()
{
    NetworkBootstrapState state = bootstrap.state();
    if (state == reportedState) {
        return;
    }
    reportedState = state;

    switch (state) {
    case NetworkBootstrapState::Connected:
        setStatus(configuredPlayers > 2
            ? "MULTIPLAYER CONNECTED: ALL PLAYERS CHOOSE NEW GAME"
            : "MULTIPLAYER CONNECTED: BOTH PLAYERS CHOOSE NEW GAME");
        break;
    case NetworkBootstrapState::Rejected:
        setStatus(std::string("MULTIPLAYER CONNECTION REJECTED: ") + handshakeRejectionMessage(bootstrap.rejection()));
        break;
    case NetworkBootstrapState::Failed:
        setStatus(std::string("MULTIPLAYER CONNECTION FAILED: ") + networkBootstrapErrorMessage(bootstrap.error()));
        break;
    default:
        break;
    }
}

bool isCheckpointedCombatAction(const GameCommandPayload& payload)
{
    if (const auto* door = std::get_if<InteractCommand>(&payload)) return door->turnRevision != 0;
    if (const auto* pickup = std::get_if<PickupCommand>(&payload)) return pickup->turnRevision != 0;
    if (const auto* loot = std::get_if<LootCommand>(&payload)) return loot->turnRevision != 0;
    return std::holds_alternative<AttackCommand>(payload)
        || std::holds_alternative<CombatMoveCommand>(payload)
        || std::holds_alternative<CombatItemCommand>(payload)
        || std::holds_alternative<CombatReloadCommand>(payload)
        || std::holds_alternative<CombatFaceCommand>(payload);
}

bool needsInventoryCheckpoint(const AuthoritativeCommandResult& outcome)
{
    if (!outcome.event.has_value()) return false;
    const auto* trade = std::get_if<DirectTradeStateChangedEvent>(
        &outcome.event->payload);
    const auto* skill = std::get_if<SkillUseStartedEvent>(&outcome.event->payload);
    return std::holds_alternative<LootStartedEvent>(outcome.event->payload)
        || std::holds_alternative<NpcBarterStateChangedEvent>(outcome.event->payload)
        || (skill != nullptr && (skill->skill == ExplorationSkill::Sneak || skill->skill == ExplorationSkill::Steal))
        || std::holds_alternative<InventoryTransferredEvent>(outcome.event->payload)
        || std::holds_alternative<EquipmentChangedEvent>(outcome.event->payload)
        || (trade != nullptr && trade->inventoryChanged)
        || std::holds_alternative<CapsDistributedEvent>(
            outcome.event->payload);
}

SessionPhase commandExpectedPhase(const GameCommandPayload& payload)
{
    if (const auto* door = std::get_if<InteractCommand>(&payload)) return door->turnRevision == 0 ? SessionPhase::Exploration : SessionPhase::Combat;
    if (const auto* pickup = std::get_if<PickupCommand>(&payload)) return pickup->turnRevision == 0 ? SessionPhase::Exploration : SessionPhase::Combat;
    if (const auto* loot = std::get_if<LootCommand>(&payload)) return loot->turnRevision == 0 ? SessionPhase::Exploration : SessionPhase::Combat;
    if (const auto* skill = std::get_if<UseSkillCommand>(&payload)) {
        return skill->turnRevision == 0 ? SessionPhase::Exploration : SessionPhase::Combat;
    }
    if (const auto* transfer = std::get_if<InventoryTransferCommand>(&payload)) {
        return transfer->turnRevision == 0 ? SessionPhase::Exploration : SessionPhase::Combat;
    }
    if (const auto* inventory = std::get_if<InventoryActionCommand>(&payload)) {
        return inventory->turnRevision == 0 ? SessionPhase::Exploration : SessionPhase::Combat;
    }
    if (const auto* equipment = std::get_if<EquipmentCommand>(&payload)) {
        return equipment->turnRevision == 0 ? SessionPhase::Exploration : SessionPhase::Combat;
    }
    if (isCheckpointedCombatAction(payload)
        || std::holds_alternative<EndTurnCommand>(payload)) {
        return SessionPhase::Combat;
    }
    if (std::holds_alternative<NpcBarterCommand>(payload)) return SessionPhase::Dialogue;
    if (std::holds_alternative<DialogueVoteCommand>(payload)) {
        return SessionPhase::Dialogue;
    }
    if (const auto* trade = std::get_if<DirectTradeCommand>(&payload)) {
        return trade->action == DirectTradeAction::Begin
            ? SessionPhase::Exploration
            : SessionPhase::Dialogue;
    }
    if (std::holds_alternative<WorldMapRouteCommand>(payload)) {
        return SessionPhase::Transition;
    }
    if (std::holds_alternative<SharedModalCommand>(payload)) {
        return networkWorldPhase();
    }
    return SessionPhase::Exploration;
}

// Dedicated installed weapon acceptance fixture. All mutations below are test
// setup; commands still use the native host executor and guest checkpoints.
static int nativeWeaponResources(Object* actor)
{
    Proto* proto = nullptr;
    if (actor == nullptr || proto_ptr(smokeWeaponPid, &proto) != 0) return -1;
    int total = 0;
    for (int index = 0; index < actor->data.inventory.length; ++index) {
        const auto& entry = actor->data.inventory.items[index];
        int type = item_get_type(entry.item);
        if (proto->item.data.weapon.ammoCapacity == 0) {
            if (entry.item->pid == smokeWeaponPid) total += entry.quantity;
        } else if (type == ITEM_TYPE_WEAPON && item_w_caliber(entry.item) == proto->item.data.weapon.caliber) {
            total += item_w_curr_ammo(entry.item) * entry.quantity;
        } else if (type == ITEM_TYPE_AMMO && item_w_caliber(entry.item) == proto->item.data.weapon.caliber) {
            total += item_w_curr_ammo(entry.item) + item_w_max_ammo(entry.item) * (entry.quantity - 1);
        }
    }
    return total;
}

struct NativeWeaponCommandBefore {
    bool tracked = false;
    int ap = 0, resources = 0, otherAp = 0, otherResources = 0;
    int targetHp = 0, otherHp = 0, cost = 0, spent = 0;
};

static NativeWeaponCommandBefore nativeWeaponBefore(const GameCommand& command)
{
    NativeWeaponCommandBefore before;
    if (!smokeTestEnabled || smokeNativeWeaponFamily.empty()
        || (!std::holds_alternative<AttackCommand>(command.payload)
            && !std::holds_alternative<InventoryActionCommand>(command.payload))) return before;
    Object* actor = networkWorldPlayerActor(command.playerId);
    Object* other = networkWorldPlayerActor(command.playerId == kHostPlayerId ? kGuestPlayerId : kHostPlayerId);
    Object* target = networkWorldFindObject(networkWorldCombatSmokeTarget());
    if (actor == nullptr || other == nullptr || target == nullptr) return before;
    before.tracked = true;
    before.ap = actor->data.critter.combat.ap;
    before.resources = nativeWeaponResources(actor);
    before.otherAp = other->data.critter.combat.ap;
    before.otherResources = nativeWeaponResources(other);
    before.targetHp = critter_get_hits(target);
    before.otherHp = critter_get_hits(other);
    if (const auto* attack = std::get_if<AttackCommand>(&command.payload)) {
        auto* player = playerStateForActor(actor);
        if (player == nullptr) { before.tracked = false; return before; }
        ScopedActingPlayerContext context(*player, actor);
        Object* weapon = inven_right_hand(actor);
        int anim = item_w_anim(actor, attack->hitMode);
        before.cost = item_w_mp_cost(actor, attack->hitMode, attack->hitLocation != HIT_LOCATION_UNCALLED);
        before.spent = anim == ANIM_FIRE_BURST || anim == ANIM_FIRE_CONTINUOUS
            ? std::min(item_w_rounds(weapon), item_w_curr_ammo(weapon)) : 1;
    }
    return before;
}

static void nativeWeaponAfter(const GameCommand& command, const AuthoritativeCommandResult& outcome,
    const NativeWeaponCommandBefore& before)
{
    if (!before.tracked) return;
    Object* actor = networkWorldPlayerActor(command.playerId);
    Object* other = networkWorldPlayerActor(command.playerId == kHostPlayerId ? kGuestPlayerId : kHostPlayerId);
    Object* target = networkWorldFindObject(networkWorldCombatSmokeTarget());
    bool attack = std::holds_alternative<AttackCommand>(command.payload);
    bool passed = outcome.result.status == CommandStatus::Accepted && !outcome.replayed
        && actor != nullptr && other != nullptr && target != nullptr
        && actor->data.critter.combat.ap == before.ap - (attack ? before.cost : 0)
        && nativeWeaponResources(actor) == before.resources - (attack ? before.spent : 0)
        && other->data.critter.combat.ap == before.otherAp
        && nativeWeaponResources(other) == before.otherResources;
    if (passed && attack) {
        ++smokeNativeWeaponAttacksChecked;
        smokeNativeWeaponTargetDamage += before.targetHp - critter_get_hits(target);
        smokeNativeWeaponFriendlyDamage += before.otherHp - critter_get_hits(other);
    } else if (passed) {
        ++smokeNativeWeaponInventoryChecked;
        if (command.playerId == kGuestPlayerId) ++smokeNativeWeaponPeerInventoryChecked;
    }
    smokeNativeWeaponChecksPassed = smokeNativeWeaponChecksPassed && passed;
    std::fprintf(stderr,
        "NATIVE_WEAPON_COMMAND_%s family=%s owner=%s attack=%d phase=%d status=%d reject=%d ap=%d->%d cost=%d resources=%d->%d spent=%d other_ap=%d->%d other_resources=%d->%d target_hp=%d->%d friend_hp=%d->%d\n",
        passed ? "PASS" : "FAIL", smokeNativeWeaponFamily.c_str(), command.playerId == kHostPlayerId ? "host" : "guest",
        attack, static_cast<int>(networkWorldPhase()), static_cast<int>(outcome.result.status), static_cast<int>(outcome.result.rejection),
        before.ap, actor != nullptr ? actor->data.critter.combat.ap : -1, before.cost,
        before.resources, nativeWeaponResources(actor), before.spent, before.otherAp,
        other != nullptr ? other->data.critter.combat.ap : -1, before.otherResources, nativeWeaponResources(other),
        before.targetHp, target != nullptr ? critter_get_hits(target) : -1, before.otherHp, other != nullptr ? critter_get_hits(other) : -1);
}

void observeRosterRewardSmokeEvent(const PartyExperienceAwardedEvent& award)
{
    auto& smoke = rosterRewardSmoke;
    const int expectedAmount = smoke.eventsSeen == 0 ? 1101 : 125;
    const int expectedExperience = smoke.eventsSeen == 0 ? 1101 : 1226;
    std::array<bool, 5> seen {};
    auto hostActor = networkWorldFindEntity(networkWorldPlayerActor(kHostPlayerId));
    bool valid = smoke.eventsSeen < 2 && award.amount == expectedAmount && award.players.size() == 4
        && hostActor.has_value() && award.actorId == *hostActor;
    for (const auto& result : award.players) {
        const unsigned id = result.playerId.value;
        auto actor = networkWorldFindEntity(networkWorldPlayerActor(result.playerId));
        if (id < 1 || id > 4 || seen[id] || !actor.has_value() || result.actorId != *actor
            || result.experience != expectedExperience || result.level != 2 || result.unspentSkillPoints != 15) {
            valid = false;
            continue;
        }
        seen[id] = true;
    }
    smoke.failed = smoke.failed || !valid;
    ++smoke.eventsSeen;
    smoke.eventAmount += award.amount;
    std::fprintf(stderr, "NATIVE_ROSTER_REWARD_EVENT player=%u award=%u amount=%d recipients=%zu resulting_xp=%d valid=%d\n",
        networkRuntimePresentedPlayerId().value, smoke.eventsSeen, award.amount,
        award.players.size(), expectedExperience, valid);
}

void observeRosterSmokeCommand(const GameCommand& command, const AuthoritativeCommandResult& outcome)
{
    if (smokeRosterWorldMapProposer != 0 && rosterWorldMapSmoke.begun) {
        if (const auto* modal = std::get_if<SharedModalCommand>(&command.payload);
            modal != nullptr && modal->kind == SharedModalKind::WorldMap && modal->open) {
            auto& smoke = rosterWorldMapSmoke;
            const unsigned id = command.playerId.value;
            const bool valid = id >= 1 && id <= configuredPlayers
                && outcome.result.status == CommandStatus::Accepted
                && (smoke.approvals & (1u << id)) == 0;
            if (!valid) smoke.failed = true;
            else {
                smoke.approvals |= 1u << id;
                ++smoke.approvalCount;
                if (networkWorldPhase() != (smoke.approvalCount == configuredPlayers
                        ? SessionPhase::Transition : SessionPhase::Exploration)) smoke.failed = true;
                if (smoke.approvalCount == 1 && id != smokeRosterWorldMapProposer) smoke.failed = true;
            }
            std::fprintf(stderr, "NATIVE_ROSTER_WORLDMAP_CONSENT leg=%u player=%u count=%u phase=%d valid=%d authenticated_command=1\n",
                smoke.leg, id, smoke.approvalCount, static_cast<int>(networkWorldPhase()), valid && !smoke.failed);
        }
    }
    if (smokeRosterDialogueProposer != 0) {
        if (const auto* vote = std::get_if<DialogueVoteCommand>(&command.payload)) {
            auto& round = rosterDialogueRound(vote->revision);
            const unsigned id = command.playerId.value;
            if (id < 1 || id > 4 || outcome.result.status != CommandStatus::Accepted
                || (round.acceptedVoters & (1u << id)) != 0)
                rosterDialogueSmoke.failed = true;
            else round.acceptedVoters |= 1u << id;
            std::fprintf(stderr, "NATIVE_ROSTER_DIALOGUE_COMMAND player=%u sequence=%llu revision=%llu vote=%u accepted=%d host_executor=1\n",
                id, static_cast<unsigned long long>(command.sequence.value),
                static_cast<unsigned long long>(vote->revision), vote->option,
                outcome.result.status == CommandStatus::Accepted);
        } else if (const auto* talk = std::get_if<TalkCommand>(&command.payload)) {
            const bool accepted = command.playerId.value == smokeRosterDialogueProposer
                && talk->targetId == rosterDialogueSmoke.target && outcome.result.status == CommandStatus::Accepted;
            if (accepted) ++rosterDialogueSmoke.talksAccepted;
            rosterDialogueSmoke.failed = rosterDialogueSmoke.failed || !accepted;
            std::fprintf(stderr, "NATIVE_ROSTER_DIALOGUE_TALK player=%u accepted=%d target=%u authenticated_command=1\n",
                command.playerId.value, accepted, talk->targetId.value);
        }
    }
    if (smokeRosterEncounter && rosterEncounterSmoke.running
        && (std::holds_alternative<AttackCommand>(command.payload)
            || std::holds_alternative<EndTurnCommand>(command.payload))) {
        const unsigned id = command.playerId.value;
        const bool attack = std::holds_alternative<AttackCommand>(command.payload);
        if (id < 1 || id > 4 || outcome.result.status != CommandStatus::Accepted) {
            rosterEncounterSmoke.failed = true;
        } else {
            ++(attack ? rosterEncounterSmoke.attacks[id] : rosterEncounterSmoke.endTurns[id]);
        }
        Object* actor = networkWorldPlayerActor(command.playerId);
        std::fprintf(stderr, "NATIVE_ROSTER_ENCOUNTER_COMMAND player=%u sequence=%llu attack=%d accepted=%d ap=%d host_executor=1\n",
            id, static_cast<unsigned long long>(command.sequence.value), attack,
            outcome.result.status == CommandStatus::Accepted,
            actor != nullptr ? actor->data.critter.combat.ap : -1);
    }
    if (smokeRosterTrade && configuredPlayers == 4) {
        if (const auto* trade = std::get_if<DirectTradeCommand>(&command.payload)) {
            const auto player = command.playerId.value;
            if (player >= 1 && player <= 4) {
                if (outcome.result.status == CommandStatus::Accepted) ++rosterTradeSmoke.accepted[player];
                else {
                    ++rosterTradeSmoke.rejected[player];
                    rosterTradeSmoke.rejectionActions[player] |= 1u << static_cast<unsigned>(trade->action);
                }
                const bool participant = player == 3 || player == 4;
                if ((outcome.result.status == CommandStatus::Accepted) != participant
                    || (!participant && outcome.result.rejection != CommandRejection::InvalidAction))
                    rosterTradeSmoke.failed = true;
                std::fprintf(stderr, "NATIVE_ROSTER_TRADE_COMMAND player=%u sequence=%llu action=%u accepted=%d rejection=%d host_executor=1\n",
                    player, static_cast<unsigned long long>(command.sequence.value),
                    static_cast<unsigned>(trade->action), outcome.result.status == CommandStatus::Accepted,
                    static_cast<int>(outcome.result.rejection));
            }
        }
    }
    const auto* face = std::get_if<FaceCommand>(&command.payload);
    if (configuredPlayers <= 2 || !smokeTestEnabled || face == nullptr
        || face->rotation != static_cast<int>(command.playerId.value % ROTATION_COUNT)
        || outcome.result.status != CommandStatus::Accepted) return;
    if (std::find(rosterSmokeFacedPlayers.begin(), rosterSmokeFacedPlayers.end(), command.playerId)
        == rosterSmokeFacedPlayers.end()) {
        Object* actor = networkWorldPlayerActor(command.playerId);
        if (actor == nullptr || actor->rotation != face->rotation) return;
        rosterSmokeFacedPlayers.push_back(command.playerId);
        std::fprintf(stderr, "NATIVE_ROSTER_FACING_PASS player=%u sequence=%llu rotation=%d\n",
            command.playerId.value, static_cast<unsigned long long>(command.sequence.value), face->rotation);
    }
}

bool submitHostCommand(GameCommandPayload payload)
{
    // Native movement and interaction animations pump input before the outer
    // command has been remembered. Reject nested input before consuming a
    // sequence, or that gap would make all later host commands stale.
    static bool submissionInFlight = false;
    if (submissionInFlight || launchOptions.mode != NetworkLaunchMode::Host
        || !networkWorldActive() || snapshotCapacityFailed()) {
        return false;
    }
    submissionInFlight = true;
    struct SubmissionScope {
        bool& inFlight;
        ~SubmissionScope() { inFlight = false; }
    } submissionScope { submissionInFlight };
    GameCommand command;
    command.sequence.value = nextHostCommandSequence++;
    command.playerId = kHostPlayerId;
    command.actorId = EntityId { kHostPlayerId.value };
    command.expectedPhase = commandExpectedPhase(payload);
    command.expectedPhaseRevision = networkWorldPhaseRevision();
    command.payload = std::move(payload);

    bool needsCombatCheckpoint = isCheckpointedCombatAction(command.payload);
    auto weaponBefore = nativeWeaponBefore(command);
    AuthoritativeCommandResult outcome = networkWorldProcessCommand(command);
    observeRosterSmokeCommand(command, outcome);
    nativeWeaponAfter(command, outcome, weaponBefore);
    bool accepted = outcome.result.status == CommandStatus::Accepted;
    if (accepted && (std::holds_alternative<EquipmentCommand>(command.payload)
            || std::holds_alternative<InventoryActionCommand>(command.payload)
            || std::holds_alternative<RestCommand>(command.payload))) intface_redraw();
    bool needsStateCheckpoint = needsCombatCheckpoint
        || (accepted && needsInventoryCheckpoint(outcome));
    if (!accepted) {
        debug_printf("Multiplayer host command %llu rejected with reason %d.\n",
            static_cast<unsigned long long>(command.sequence.value),
            static_cast<int>(outcome.result.rejection));
    }
    if (!lobby.publishLocalCommandOutcome(std::move(outcome))) {
        debug_printf("Multiplayer host command outcome could not be published.\n");
        return false;
    }
    if (needsStateCheckpoint && lobby.state() == NetworkLobbyState::Ready) {
        WorldSnapshot state;
        if (!captureRuntimeCheckpoint(lobby.latestAuthoritativeEvent(), state)
            || !lobby.sendAuthoritativeState(state)) {
            debug_printf("Multiplayer combat result checkpoint could not be sent.\n");
            return false;
        }
        nextAuthoritativeState = std::chrono::steady_clock::now()
            + std::chrono::milliseconds(250);
    }
    return accepted;
}

static bool runNativeLethalHazard(Object* victim)
{
    if (victim == nullptr) return false;
    struct OtherPlayerState {
        Object* actor;
        int hp, poison, radiation;
        std::array<int, PRIMARY_STAT_COUNT> bonuses;
    };
    std::vector<OtherPlayerState> others;
    // The transport currently exposes two players. The check itself uses the
    // full captured roster so future peers must retain independent effects.
    WorldSnapshot before;
    if (!networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), before)) return false;
    for (const auto& player : before.actors) {
        Object* actor = networkWorldPlayerActor(player.ownerId);
        if (actor == nullptr || actor == victim) continue;
        OtherPlayerState state { actor, critter_get_hits(actor), critter_get_poison(actor), critter_get_rads(actor), {} };
        for (int stat = 0; stat < PRIMARY_STAT_COUNT; ++stat) state.bonuses[stat] = stat_get_bonus(actor, stat);
        others.push_back(state);
    }
    int eventType;
    if (smokeNativeDefeatHazard == "poison") {
        victim->data.critter.hp = 1;
        if (critter_adjust_poison(victim, 20) != 0) return false;
        eventType = EVENT_TYPE_POISON;
    } else {
        if (critter_adjust_rads(victim, 5000) != 0) return false;
        critter_check_rads(victim);
        eventType = EVENT_TYPE_RADIATION;
    }
    std::vector<QueueEventState> timers;
    if (!queue_capture_state(timers)) return false;
    bool found = false;
    int originalDeadline = 0;
    for (auto& timer : timers) {
        if (timer.owner == victim && timer.eventType == eventType) {
            found = true;
            originalDeadline = timer.time;
            // Shorten only the native hazard's wait in this isolated fixture.
            // Keep its real payload, handler and all other timers unchanged.
            timer.time = game_time() + 1;
        }
    }
    std::stable_sort(timers.begin(), timers.end(), [](const auto& left, const auto& right) { return left.time < right.time; });
    if (!found || !queue_replace_state(timers)) return false;
    set_game_time(game_time() + 1);
    queue_process();
    bool passed = critter_is_dead(victim) && networkWorldPartyDefeated();
    for (const auto& state : others) {
        passed = passed && critter_get_hits(state.actor) == state.hp
            && critter_get_poison(state.actor) == state.poison
            && critter_get_rads(state.actor) == state.radiation;
        for (int stat = 0; stat < PRIMARY_STAT_COUNT; ++stat)
            passed = passed && stat_get_bonus(state.actor, stat) == state.bonuses[stat];
    }
    std::fprintf(stdout, "NATIVE_LETHAL_HAZARD_%s hazard=%s native_deadline=%d other_players_unchanged=%zu\n",
        passed ? "PASS" : "FAIL", smokeNativeDefeatHazard.c_str(), originalDeadline, others.size());
    std::fflush(stdout);
    return passed;
}

static void pumpInitialWorldWaiting()
{
    presentPendingGameChatMessages();
    while (auto command = lobby.takePeerCommand()) {
        const auto streamGeneration = lobby.peerStreamGeneration(command->playerId);
        auto result = networkWorldProcessCommand(*command);
        lobby.sendCommandOutcome(command->playerId, std::move(result), streamGeneration);
    }
    if (!initialWorldCheckpoint.has_value()) return;
    while (auto request = lobby.takePeerRecoveryRequest())
        lobby.sendRecovery(request->playerId, request->lastApplied, *initialWorldCheckpoint);
    const auto now = std::chrono::steady_clock::now();
    if (now >= nextAuthoritativeState) {
        lobby.sendAuthoritativeState(*initialWorldCheckpoint);
        nextAuthoritativeState = now + std::chrono::milliseconds(250);
    }
}

void networkRuntimeBackgroundProcess()
{
    if (snapshotCapacityFailed()) {
        // Keep the capacity failure visible and stop authoritative gameplay.
        reportAgentWorldState();
        return;
    }
    if (networkWorldCombatActionResolving()) {
        // A native attack script can play a movie before its command returns.
        // Pump presentation acknowledgements without re-entering gameplay or
        // publishing an intermediate combat checkpoint.
        if (storyPlaying && lobbyStarted) {
            lobby.poll();
            while (auto completed = lobby.takeStoryPresentationCompleted())
                networkWorldCompleteStory(completed->playerId, completed->revision);
            pumpStableStoryRecovery();
        }
        return;
    }
    if (configuredPlayers > 2 && !rosterGameplayStarted) {
        pollRosterPregame();
        reportAgentWorldState();
        return;
    }
    if (!lobbyStarted) {
        bootstrap.poll();
        reportState();
        if (bootstrap.state() == NetworkBootstrapState::Connected) {
            startLobby();
        }
        reportAgentWorldState();
        return;
    }

    lobby.poll();
    if (launchOptions.mode == NetworkLaunchMode::Join && !networkWorldActive()
        && lobby.terminalCheckpointReceived()) {
        initialHostCanceled = true;
        game_user_wants_to_quit = 2;
        setStatus("MULTIPLAYER START CANCELED BY HOST");
        return;
    }
    pollReconnect();
    if (initialHostWorldWaiting) {
        pumpInitialWorldWaiting();
        reportAgentWorldState();
        return;
    }
    if (lobby.state() == NetworkLobbyState::Disconnected) {
        storyCompletionSent = 0;
        pendingLocalItemDrop.reset();
        pendingLocalExitGrid.reset();
        pendingLocalRestRequest.reset();
        deferredPeerRestCommand.reset();
        networkWorldClearRestProposal();
        if (launchOptions.mode == NetworkLaunchMode::Host) {
            networkWorldCancelPendingWorldMapProposal();
            networkWorldHostTakeOverWorldMapTravel();
        }
    }
    if (networkWorldActive()) {
        if (smokeTestEnabled && smokeNativeDefeatReconnect && !smokeNativeDefeatReconnectRequested
            && launchOptions.mode == NetworkLaunchMode::Join && dialog_active()) {
            if (smokeNativeGuestDialogueAt == std::chrono::steady_clock::time_point {})
                smokeNativeGuestDialogueAt = std::chrono::steady_clock::now();
            if (std::chrono::steady_clock::now() - smokeNativeGuestDialogueAt >= std::chrono::seconds(1)) {
                smokeNativeDefeatReconnectRequested = lobby.disconnectForReconnect();
                if (smokeNativeDefeatReconnectRequested) {
                    nextReconnectAttempt = std::chrono::steady_clock::now() + std::chrono::milliseconds(3500);
                    std::fprintf(stderr, "NATIVE_TERMINAL_RECONNECT_REQUEST before_death=1\n");
                }
            }
        }
        if (smokeTestEnabled && smokeNativeDialogueDefeat.has_value()
            && !smokeNativeDialogueDefeatTriggered && launchOptions.mode == NetworkLaunchMode::Host
            && dialog_active() && networkWorldDialoguePresentation() != nullptr) {
            bool ready = (!smokeNativeBarterDefeat || inven_network_barter_window_is_active())
                && (!smokeNativeBarterQuantityDefeat || win_string_input_is_active());
            if (smokeNativeBarterDefeat && networkWorldNpcBarterState() == nullptr) {
                Object* seller = networkWorldFindObject(networkWorldDialoguePresentation()->targetId);
                Proto* proto = nullptr;
                if (seller != nullptr && proto_ptr(seller->pid, &proto) == 0) {
                    // Enable a seller only inside this isolated terminal-UI fixture.
                    proto->critter.data.flags |= CRITTER_BARTER;
                    networkRuntimeBeginNpcBarter(networkWorldDialoguePresentation()->targetId);
                }
            }
            if (ready && smokeNativeDialogueReadyAt == std::chrono::steady_clock::time_point {})
                smokeNativeDialogueReadyAt = std::chrono::steady_clock::now();
            if (ready && std::chrono::steady_clock::now() - smokeNativeDialogueReadyAt >= std::chrono::seconds(3)) {
                smokeNativeDialogueDefeatTriggered = true;
                Object* victim = networkWorldPlayerActor(*smokeNativeDialogueDefeat);
                if (smokeNativeDefeatMethod == "script")
                    action_dmg(victim->tile, victim->elevation, 999, 999, DAMAGE_TYPE_NORMAL, false, true);
                else critter_adjust_hits(victim, -victim->data.critter.hp);
                if (smokeNativeDefeatMethod == "simultaneous") {
                    Object* other = networkWorldPlayerActor(*smokeNativeDialogueDefeat == kHostPlayerId ? kGuestPlayerId : kHostPlayerId);
                    critter_adjust_hits(other, -other->data.critter.hp);
                }
                std::fprintf(stderr, "NATIVE_DIALOGUE_LETHAL_DAMAGE victim=%s method=%s barter=%d\n",
                    *smokeNativeDialogueDefeat == kHostPlayerId ? "host" : "guest", smokeNativeDefeatMethod.c_str(), smokeNativeBarterDefeat);
            }
        }
        bool inventoryDefeat = smokeNativeInventoryDefeat && !smokeNativeInventoryDefeatTriggered
            && inven_network_inventory_window_is_active();
        bool timerDefeat = smokeNativeTimerDefeat.has_value() && !smokeNativeTimerDefeatTriggered
            && inven_quantity_window_is_active();
        if (smokeTestEnabled && (inventoryDefeat || timerDefeat)
            && launchOptions.mode == NetworkLaunchMode::Host) {
            if ((mouse_get_buttons() & MOUSE_EVENT_LEFT_BUTTON_REPEAT) == 0) {
                smokeNativeInventoryHeldAt = {};
            } else if (smokeNativeInventoryHeldAt == std::chrono::steady_clock::time_point {}) {
                smokeNativeInventoryHeldAt = std::chrono::steady_clock::now();
            } else if (std::chrono::steady_clock::now() - smokeNativeInventoryHeldAt >= std::chrono::milliseconds(500)) {
                if (timerDefeat) smokeNativeTimerDefeatTriggered = true;
                else smokeNativeInventoryDefeatTriggered = true;
                PlayerId victimId = timerDefeat ? *smokeNativeTimerDefeat : kGuestPlayerId;
                Object* victim = networkWorldPlayerActor(victimId);
                critter_adjust_hits(victim, -victim->data.critter.hp);
                std::fprintf(stderr, "NATIVE_%s_LETHAL_DAMAGE mouse_held=1 victim=%s\n",
                    timerDefeat ? "TIMER" : "INVENTORY", victimId == kHostPlayerId ? "host" : "guest");
            }
        }
        // This fixture waits for input in both real automap windows before
        // invoking the native lethal-damage path. It never runs in normal play.
        if (smokeTestEnabled && smokeNativeAutomapDefeatArmed
            && !smokeNativeAutomapDefeatTriggered && launchOptions.mode == NetworkLaunchMode::Host) {
            bool bothScanned = true;
            for (PlayerId id : { kHostPlayerId, kGuestPlayerId }) {
                Object* actor = networkWorldPlayerActor(id);
                Object* sensor = actor != nullptr ? inven_pid_is_carried_ptr(actor, PROTO_ID_MOTION_SENSOR) : nullptr;
                bothScanned &= sensor != nullptr && item_m_curr_charges(sensor) == 1;
            }
            if (smokeNativePipboyDefeat) {
                bool screenOpen = pipboy_is_open()
                    && (!smokeNativePipboyScreensaver || pipboy_screensaver_is_active());
                if (screenOpen && smokeNativePipboyReadyAt == std::chrono::steady_clock::time_point {})
                    smokeNativePipboyReadyAt = std::chrono::steady_clock::now();
                bothScanned = screenOpen && std::chrono::steady_clock::now() - smokeNativePipboyReadyAt >= std::chrono::seconds(3);
            }
            if (bothScanned && lobby.acknowledgedEvent(kGuestPlayerId).value >= lobby.latestAuthoritativeEvent().value) {
                smokeNativeAutomapDefeatTriggered = true;
                Object* victim = networkWorldPlayerActor(*smokeNativeAutomapDefeat);
                if (smokeNativeDefeatHazard.empty()) critter_adjust_hits(victim, -victim->data.critter.hp);
                else smokeNativeDefeatHazardPassed = runNativeLethalHazard(victim);
                std::fprintf(stdout, "NATIVE_%s_LETHAL_DAMAGE victim=%s\n",
                    smokeNativePipboyDefeat ? "PIPBOY" : "AUTOMAP",
                    *smokeNativeAutomapDefeat == kHostPlayerId ? "host" : "guest");
                std::fflush(stdout);
            }
        }
        if (launchOptions.mode == NetworkLaunchMode::Host
            && smokeScenario == SmokeScenario::CombatScriptStatus
            && networkWorldPhase() == SessionPhase::Combat
            && !smokeCombatScriptStatusSeeded
            && networkWorldPrepareCombatScriptStatusSmoke()) {
            WorldSnapshot statusState;
            if (captureRuntimeCheckpoint(
                    lobby.latestAuthoritativeEvent(), statusState)
                && lobby.sendAuthoritativeState(statusState)) {
                smokeCombatScriptStatusSeeded = true;
            }
        }
        if (smokeScenario == SmokeScenario::CombatScriptStatus
            && networkWorldPhase() == SessionPhase::Combat
            && networkWorldCombatScriptStatusObserved()) {
            smokeCombatScriptStatusObserved = true;
        }
        presentPendingGameChatMessages();
        if (launchOptions.mode == NetworkLaunchMode::Host) {
            networkWorldObserveWorldMapDiscoveries();
            for (PlayerId id : networkWorldPlayerIds()) {
                bool connected = id == kHostPlayerId || (configuredPlayers > 2
                    ? lobby.peerConnected(id) : lobby.state() == NetworkLobbyState::Ready);
                networkWorldCombatSetPlayerConnected(id, connected);
                networkWorldDialogueSetConnected(id, connected);
                networkWorldDirectTradeSetConnected(id, connected);
            }
            // A roster host stays Ready when only its guest controller drops.
            if (configuredPlayers > 2) {
                auto controller = networkWorldCombatOwner(networkWorldWorldMapControllerActor());
                if (controller.has_value() && *controller != kHostPlayerId && !lobby.peerConnected(*controller))
                    networkWorldHostTakeOverWorldMapTravel();
            }
            networkWorldCombatTick();
            if (companionCombatRunning && isInCombat()
                && combat_whose_turn() == networkWorldPlayerActor(kHostPlayerId)
                && networkWorldActiveCombatOwner() == kHostPlayerId
                && networkWorldCombatTurnRevision() != companionCombatRevision) {
                Object* companion = partyMemberFindObjFromPid(companionCombatPid);
                if (companion == nullptr) {
                    for (Object* object = obj_find_first(); object != nullptr; object = obj_find_next())
                        if (object->pid == companionCombatPid) { companion = object; break; }
                }
                Object* target = networkWorldFindObject(companionCombatTarget);
                Object* weapon = companion != nullptr ? inven_right_hand(companion) : nullptr;
                bool observed = companion != nullptr && (smokeNativeCompanionHostility
                    ? isPartyMember(companion) && companion->data.critter.combat.team
                        == networkWorldPlayerActor(kGuestPlayerId)->data.critter.combat.team
                        && critter_get_hits(companion) < companionCombatInitialHp
                        && companion->data.critter.combat.whoHitMe == networkWorldPlayerActor(kGuestPlayerId)
                        && weapon != nullptr && item_w_curr_ammo(weapon) < companionCombatInitialAmmo
                        && critter_get_hits(networkWorldPlayerActor(kGuestPlayerId)) < companionCombatInitialGuestHp
                    : weapon != nullptr && item_w_curr_ammo(weapon) < companionCombatInitialAmmo
                        && target != nullptr && critter_get_hits(target) < companionCombatInitialHp);
                std::fprintf(stderr, "NATIVE_COMPANION_COMBAT_TURN turn=%d ammo=%d hp=%d party=%d team=%d observed=%d guest_hp=%d guest_target=%d\n",
                    companionCombatTurns, weapon != nullptr ? item_w_curr_ammo(weapon) : -1,
                    target != nullptr ? critter_get_hits(target) : -1,
                    companion != nullptr && isPartyMember(companion),
                    companion != nullptr ? companion->data.critter.combat.team : -1, observed,
                    critter_get_hits(networkWorldPlayerActor(kGuestPlayerId)),
                    companion != nullptr && companion->data.critter.combat.whoHitMe == networkWorldPlayerActor(kGuestPlayerId));
                if ((observed || companionCombatTurns >= 8)
                    && lobby.acknowledgedEvent(kGuestPlayerId).value >= lobby.latestAuthoritativeEvent().value) {
                    companionCombatObserved = observed;
                    companionCombatRunning = false;
                    combat_over_from_load();
                } else if (!observed) {
                    companionCombatRevision = networkWorldCombatTurnRevision();
                    ++companionCombatTurns;
                    combat_end_turn();
                }
            }
            if (smokeCombatAutoEnd
                && isInCombat()
                && smokeScenario == SmokeScenario::CombatScriptStatus
                && smokeCombatHostTurnCount >= 1
                && combat_whose_turn() == obj_dude
                && networkWorldActiveCombatOwner() == kHostPlayerId
                && networkWorldCombatTurnRevision() != smokeCombatAutoEndRevision
                && lobby.acknowledgedEvent(kGuestPlayerId).value
                    >= lobby.latestAuthoritativeEvent().value) {
                combat_over_from_load();
            }
            if (smokeCombatAutoEnd
                && isInCombat()
                && combat_whose_turn() == obj_dude
                && networkWorldActiveCombatOwner() == kHostPlayerId
                && (smokeScenario != SmokeScenario::CombatScriptStatus
                    || (smokeCombatScriptStatusSeeded
                        && lobby.acknowledgedEvent(kGuestPlayerId).value
                            >= lobby.latestAuthoritativeEvent().value))
                && networkWorldCombatTurnRevision() != smokeCombatAutoEndRevision) {
                smokeCombatAutoEndRevision = networkWorldCombatTurnRevision();
                smokeCombatHostTurnCount++;
                if (smokeWeaponPid != 0 && !smokeHostWeaponAttackAccepted) {
                    Object* actor = networkWorldPlayerActor(kHostPlayerId);
                    EquipmentCommand equipment { networkWorldCombatTurnRevision(), {},
                        networkWorldFindEntity(inven_right_hand(actor)).value_or(EntityId {}), {}, 1 };
                    int before = actor->data.critter.combat.ap;
                    if (smokeInventoryActions) {
                        auto* player = playerStateForActor(actor);
                        bool sneakApplied = player != nullptr
                            && submitHostCommand(UseSkillCommand { EntityId { kHostPlayerId.value }, ExplorationSkill::Sneak, equipment.turnRevision })
                            && (player->build.prototypeFlags & (1 << PC_FLAG_SNEAKING)) != 0
                            && submitHostCommand(UseSkillCommand { EntityId { kHostPlayerId.value }, ExplorationSkill::Sneak, equipment.turnRevision })
                            && (player->build.prototypeFlags & (1 << PC_FLAG_SNEAKING)) == 0
                            && actor->data.critter.combat.ap == before;
                        std::fprintf(stderr, "COMBAT_SNEAK_%s role=host ap=%d expected=%d\n",
                            sneakApplied ? "PASS" : "FAIL", actor->data.critter.combat.ap, before);
                        if (!sneakApplied) return;
                    }
                    EquipmentCommand access = equipment;
                    access.action = EquipmentAction::OpenInventory;
                    bool equipmentApplied = submitHostCommand(access)
                        && actor->data.critter.combat.ap == before - 4
                        && submitHostCommand(equipment)
                        && submitHostCommand(equipment)
                        && actor->data.critter.combat.ap == before - 4;
                    if ((smokeInventoryActions || (!smokeNativeWeaponFamily.empty() && smokeWeaponPid != 25)) && equipmentApplied) {
                        if (smokeInventoryActions) equipmentApplied = networkWorldRunCombatInventoryDropSmokeTest() && equipmentApplied;
                        equipmentApplied = equipmentApplied && submitHostCommand(InventoryActionCommand {
                                equipment.turnRevision, equipment.rightHand, InventoryAction::Unload })
                            && submitHostCommand(InventoryActionCommand {
                                equipment.turnRevision, equipment.rightHand, InventoryAction::Reload })
                            && actor->data.critter.combat.ap == before - 4
                            && inven_right_hand(actor) != nullptr
                            && item_w_curr_ammo(inven_right_hand(actor)) == item_w_max_ammo(inven_right_hand(actor));
                        std::fprintf(stderr, "COMBAT_INVENTORY_ACTION_%s role=host ap=%d expected=%d\n",
                            equipmentApplied ? "PASS" : "FAIL", actor->data.critter.combat.ap, before - 4);
                    }
                    access.action = EquipmentAction::CloseInventory;
                    equipmentApplied = submitHostCommand(access) && equipmentApplied;
                    if (!equipmentApplied) {
                        std::fprintf(stderr, "Host combat equipment AP check failed.\n");
                    } else smokeHostWeaponAttackAccepted = submitHostCommand(AttackCommand {
                        networkWorldCombatSmokeTarget(), smokeAttackHitMode,
                        smokeAttackLocation, networkWorldCombatTurnRevision() });
                    std::fprintf(stderr, "Host weapon attack accepted=%d pid=%d location=%d.\n",
                        smokeHostWeaponAttackAccepted, smokeWeaponPid, smokeAttackLocation);
                }
                combat_end_turn();
            }
            if (smokeScenario == SmokeScenario::CombatReconnect
                && smokeCombatAttackAccepted
                && lobby.state() == NetworkLobbyState::Ready
                && lobby.acknowledgedEvent(kGuestPlayerId).value
                    != smokeCombatLastLoggedAck) {
                smokeCombatLastLoggedAck = lobby.acknowledgedEvent(kGuestPlayerId).value;
                std::fprintf(stderr,
                    "Combat reconnect host checkpoint: guest=%llu attack=%llu latest=%llu phase=%d.\n",
                    static_cast<unsigned long long>(smokeCombatLastLoggedAck),
                    static_cast<unsigned long long>(smokeCombatAttackEventSequence.value),
                    static_cast<unsigned long long>(lobby.latestAuthoritativeEvent().value),
                    static_cast<int>(networkWorldPhase()));
            }
            if (smokeScenario == SmokeScenario::CombatReconnect
                && smokeCombatAttackAccepted
                && isInCombat()
                && lobby.state() == NetworkLobbyState::Ready
                && smokeCombatHostTurnCount >= 2
                && smokeCombatPostReconnectGuestTurnCompleted
                && networkWorldActiveCombatOwner() == kGuestPlayerId
                && lobby.acknowledgedEvent(kGuestPlayerId).value
                    >= smokeCombatAttackEventSequence.value
                && smokeCombatAttackEventSequence.value != 0) {
                combat_over_from_load();
            }
            if (!networkWorldSynchronizeEnginePhase()) {
                debug_printf("Multiplayer session phase could not follow the engine phase.\n");
            }
            if (!pipboy_is_open() && pendingLocalRestRequest.has_value()) {
                std::int32_t minutes = *pendingLocalRestRequest;
                pendingLocalRestRequest.reset();
                submitHostCommand(RestCommand { minutes });
            }
            while (std::optional<GameEvent> event = networkWorldTakeDeferredEvent()) {
                if (smokeRosterRewards) {
                    if (const auto* award = std::get_if<PartyExperienceAwardedEvent>(&event->payload))
                        observeRosterRewardSmokeEvent(*award);
                }
                const auto* closedModal = std::get_if<SharedModalStateChangedEvent>(&event->payload);
                bool initialAttack = smokeGuestCombatStart && std::holds_alternative<AttackStartedEvent>(event->payload);
                bool needsProgressionCheckpoint =
                    std::holds_alternative<AttackStartedEvent>(event->payload)
                    || std::holds_alternative<PartyExperienceAwardedEvent>(event->payload)
                    || std::holds_alternative<LootStartedEvent>(event->payload)
                    || std::holds_alternative<ItemPickupCompletedEvent>(event->payload)
                    || std::holds_alternative<NpcBarterStateChangedEvent>(event->payload)
                    || (closedModal != nullptr && closedModal->kind == SharedModalKind::Dialogue
                        && !closedModal->open);
                if (!lobby.publishDeferredEvent(std::move(*event))) {
                    debug_printf("Multiplayer deferred authoritative event could not be published.\n");
                    break;
                }
                if (needsProgressionCheckpoint
                    && lobby.state() == NetworkLobbyState::Ready) {
                    WorldSnapshot state;
                    if (!captureRuntimeCheckpoint(
                            lobby.latestAuthoritativeEvent(), state)
                        || !lobby.sendAuthoritativeState(state)) {
                        std::fprintf(stderr,
                            "Multiplayer progression checkpoint failed at event=%llu.\n",
                            static_cast<unsigned long long>(lobby.latestAuthoritativeEvent().value));
                        debug_printf("Multiplayer progression checkpoint could not be sent.\n");
                        break;
                    }
                }
                if (initialAttack && smokeCombatExitAfterAttack) {
                    smokeCombatAttackAccepted = true;
                    smokeCombatExitAfterAttack = false;
                    combat_over_from_load();
                }
            }
            if (configuredPlayers > 2) {
                if (!pendingRosterRecoveryRequest.has_value()) pendingRosterRecoveryRequest = lobby.takePeerRecoveryRequest();
                if (pendingRosterRecoveryRequest.has_value()) {
                    WorldSnapshot snapshot;
                    if (captureRuntimeCheckpoint(lobby.latestAuthoritativeEvent(), snapshot)) {
                        if (!lobby.sendRecovery(pendingRosterRecoveryRequest->playerId,
                                pendingRosterRecoveryRequest->lastApplied, snapshot)) {
                            debug_printf("Multiplayer roster recovery response could not be sent.\n");
                        }
                        pendingRosterRecoveryRequest.reset();
                    }
                }
            } else {
            if (!pendingRecoveryRequest.has_value()) {
                pendingRecoveryRequest = lobby.takeRecoveryRequest();
            }
            if (pendingRecoveryRequest.has_value()) {
                WorldSnapshot snapshot;
                bool snapshotReady = captureRuntimeCheckpoint(
                    lobby.latestAuthoritativeEvent(), snapshot);
                if (snapshotReady) {
                    if (!lobby.sendRecovery(*pendingRecoveryRequest, snapshot)) {
                        debug_printf("Multiplayer recovery response could not be sent.\n");
                    }
                    pendingRecoveryRequest.reset();
                }
            }
            }
            if (snapshotCapacityFailed()) return;
            for (;;) {
                std::optional<GameCommand> command;
                std::uint64_t streamGeneration = 0;
                if (deferredPeerRestCommand.has_value()) {
                    auto pending = std::move(*deferredPeerRestCommand);
                    deferredPeerRestCommand.reset();
                    command = std::move(pending.command);
                    streamGeneration = pending.streamGeneration;
                    // This intent has not executed. The replacement stream's
                    // retained resend owns execution after a generation change.
                    if (streamGeneration != lobby.peerStreamGeneration(command->playerId)
                        || (streamGeneration != 0 && !lobby.peerConnected(command->playerId))) continue;
                } else {
                    command = lobby.takePeerCommand();
                    if (!command.has_value()) break;
                    streamGeneration = lobby.peerStreamGeneration(command->playerId);
                }
                if (pipboy_is_open() && std::holds_alternative<RestCommand>(command->payload)) {
                    deferredPeerRestCommand = DeferredPeerRestCommand { std::move(*command), streamGeneration };
                    break;
                }
                auto weaponBefore = nativeWeaponBefore(*command);
                AuthoritativeCommandResult outcome = networkWorldProcessCommand(*command);
                observeRosterSmokeCommand(*command, outcome);
                nativeWeaponAfter(*command, outcome, weaponBefore);
                if (smokeInventoryActions && outcome.result.status == CommandStatus::Accepted
                    && !outcome.replayed && std::holds_alternative<InventoryActionCommand>(command->payload)) {
                    ++smokePeerInventoryActions;
                }
                if (outcome.result.status == CommandStatus::Accepted
                    && (std::holds_alternative<EquipmentCommand>(command->payload)
                        || std::holds_alternative<InventoryActionCommand>(command->payload)
                        || std::holds_alternative<RestCommand>(command->payload))) intface_redraw();
                if (isDialogueSmokeScenario()
                    && std::holds_alternative<DialogueVoteCommand>(command->payload)) {
                    const auto& ballots = networkWorldDialogueBallots();
                    if (ballots.size() == 2 && ballots[0].option.has_value()
                        && ballots[1].option.has_value()
                        && ballots[0].option != ballots[1].option) {
                        smokeDialogueTieObserved = true;
                    }
                }
                if (smokeScenario == SmokeScenario::CombatReconnect
                    && outcome.result.status == CommandStatus::Accepted) {
                    if (std::holds_alternative<AttackCommand>(command->payload)) {
                        smokeCombatAcceptedAttackCount++;
                    } else if (smokeCombatHostReattached
                        && std::holds_alternative<EndTurnCommand>(command->payload)) {
                        smokeCombatPostReconnectGuestTurnCompleted = true;
                    }
                }
                if (smokeScenario == SmokeScenario::CombatItem
                    && outcome.result.status != CommandStatus::Accepted) {
                    Object* actor = networkWorldPlayerActor(kGuestPlayerId);
                    EntityId itemId = networkWorldCombatSmokeItem();
                    std::fprintf(stderr,
                        "Combat item smoke rejected: reason=%d owner=%u turn=%llu item=%u ap=%d.\n",
                        static_cast<int>(outcome.result.rejection),
                        networkWorldActiveCombatOwner().value_or(PlayerId {}).value,
                        static_cast<unsigned long long>(networkWorldCombatTurnRevision()),
                        itemId.value,
                        actor != nullptr ? actor->data.critter.combat.ap : -1);
                }
                bool needsCombatCheckpoint = outcome.result.status == CommandStatus::Accepted
                    && isCheckpointedCombatAction(command->payload);
                bool needsStateCheckpoint = isCheckpointedCombatAction(command->payload)
                    || (outcome.result.status == CommandStatus::Accepted
                        && needsInventoryCheckpoint(outcome));
                bool smokeActionCheckpoint = needsCombatCheckpoint
                    && !std::holds_alternative<InteractCommand>(command->payload)
                    && !std::holds_alternative<PickupCommand>(command->payload)
                    && !std::holds_alternative<LootCommand>(command->payload);
                bool outcomeSent = lobby.sendCommandOutcome(command->playerId, std::move(outcome), streamGeneration);
                if (smokeActionCheckpoint
                    && smokeScenario == SmokeScenario::CombatReconnect) {
                    smokeCombatAttackAccepted = true;
                    smokeCombatAttackEventSequence = lobby.latestAuthoritativeEvent();
                    std::fprintf(stderr,
                        "Combat reconnect attack committed: event=%llu sent=%d.\n",
                        static_cast<unsigned long long>(smokeCombatAttackEventSequence.value),
                        outcomeSent);
                }
                if (!outcomeSent) {
                    debug_printf("Multiplayer command outcome could not be sent.\n");
                    break;
                }
                if (needsStateCheckpoint && lobby.state() == NetworkLobbyState::Ready) {
                    WorldSnapshot state;
                    if (!captureRuntimeCheckpoint(lobby.latestAuthoritativeEvent(), state)
                        || !lobby.sendAuthoritativeState(state)) {
                        debug_printf("Multiplayer combat result checkpoint could not be sent.\n");
                        break;
                    }
                    nextAuthoritativeState = std::chrono::steady_clock::now()
                        + std::chrono::milliseconds(250);
                }
                if (smokeActionCheckpoint && smokeCombatExitAfterAttack) {
                    smokeCombatAttackAccepted = true;
                    smokeCombatExitAfterAttack = false;
                    combat_over_from_load();
                }
            }
            if (snapshotCapacityFailed()) return;
            auto now = std::chrono::steady_clock::now();
            if (lobby.state() == NetworkLobbyState::Ready
                && (nextAuthoritativeState.time_since_epoch().count() == 0 || now >= nextAuthoritativeState)) {
                WorldSnapshot state;
                if (captureRuntimeCheckpoint(lobby.latestAuthoritativeEvent(), state)
                    && !lobby.sendAuthoritativeState(state)) {
                    debug_printf("Multiplayer authoritative state could not be sent.\n");
                }
                nextAuthoritativeState = now + std::chrono::milliseconds(250);
            }
        }
        while (std::optional<WorldSnapshot> snapshot = lobby.takePeerSnapshot()) {
            if (!networkWorldApplySnapshot(*snapshot)) {
                debug_printf("Multiplayer recovery snapshot could not be applied.\n");
                lobby.abortRecovery();
                break;
            }
            pendingLocalItemDrop.reset();
            pendingCombatEffectAcks.clear();
            pendingTheftPresentations.clear();
            pendingLootPresentations.clear();
            if (!lobby.confirmSnapshotApplied(snapshot->lastIncludedEvent)) {
                debug_printf("Multiplayer recovery snapshot boundary could not be confirmed.\n");
                lobby.abortRecovery();
                break;
            }
            replicaWorldReady = true;
            if (snapshot->phase == SessionPhase::Ending
                && !confirmEndingAndDrain(snapshot->phaseRevision)) {
                debug_printf("Multiplayer recovered ending checkpoint could not be confirmed.\n");
                lobby.abortRecovery();
                break;
            }
            if (snapshot->phase == SessionPhase::Ending && snapshot->story.revision != 0
                && snapshot->story.kind == StoryPresentationKind::Finale && !snapshot->story.active) {
                game_user_wants_to_quit = 2;
            }
            if (smokeScenario == SmokeScenario::CombatReconnect
                && smokeCombatAttackObserved
                && snapshot->lastIncludedEvent.value
                    >= smokeCombatAttackEventSequence.value) {
                smokeCombatAttackStateApplied = true;
                if (snapshot->phase == SessionPhase::Exploration) {
                    smokeCombatObservedExit = true;
                    smokeCombatReceivedExplorationState = true;
                }
            }
        }
        Object* localActor = localPlayerActor();
        if (localActor != nullptr && !smokeNativeWorldDiscovery
            && (launchOptions.mode != NetworkLaunchMode::Join || replicaWorldReady)
            && networkWorldPhase() == SessionPhase::Exploration
            && FID_ANIM_TYPE(localActor->fid) == ANIM_STAND
            && localActor->rotation != lastSentLocalRotation
            && (launchOptions.mode == NetworkLaunchMode::Host
                    ? submitHostCommand(FaceCommand { localActor->rotation })
                    : lobby.sendLocalFacing(localActor->rotation, networkWorldPhaseRevision()))) {
            lastSentLocalRotation = localActor->rotation;
        }
        while (std::optional<CommandResult> result = lobby.takeCommandResult()) {
            if (smokeRosterDialogueProposer != 0 && std::find(rosterDialogueSmoke.pendingResults.begin(),
                    rosterDialogueSmoke.pendingResults.end(), result->commandSequence)
                    != rosterDialogueSmoke.pendingResults.end()) {
                if (result->status != CommandStatus::Accepted) rosterDialogueSmoke.failed = true;
                ++rosterDialogueSmoke.resultsReceived;
                std::fprintf(stderr, "NATIVE_ROSTER_DIALOGUE_RESULT player=%u sequence=%llu accepted=%d targeted=1\n",
                    networkRuntimePresentedPlayerId().value,
                    static_cast<unsigned long long>(result->commandSequence.value),
                    result->status == CommandStatus::Accepted);
            }
            if (smokeRosterEncounter && std::find(rosterEncounterSmoke.pendingResults.begin(),
                    rosterEncounterSmoke.pendingResults.end(), result->commandSequence)
                    != rosterEncounterSmoke.pendingResults.end()) {
                if (result->status != CommandStatus::Accepted) rosterEncounterSmoke.failed = true;
                ++rosterEncounterSmoke.resultsReceived;
                std::fprintf(stderr, "NATIVE_ROSTER_ENCOUNTER_RESULT player=%u sequence=%llu accepted=%d targeted=1\n",
                    networkRuntimePresentedPlayerId().value,
                    static_cast<unsigned long long>(result->commandSequence.value),
                    result->status == CommandStatus::Accepted);
            }
            if (smokeRosterTrade) {
                for (auto& pending : rosterTradeSmoke.results) {
                    if (pending.sequence != result->commandSequence) continue;
                    if (pending.received || pending.expected != result->status
                        || (pending.expected == CommandStatus::Rejected
                            && result->rejection != CommandRejection::InvalidAction))
                        rosterTradeSmoke.failed = true;
                    pending.received = true;
                    std::fprintf(stderr, "NATIVE_ROSTER_TRADE_RESULT player=%u sequence=%llu action=%u accepted=%d targeted=1\n",
                        networkRuntimePresentedPlayerId().value,
                        static_cast<unsigned long long>(result->commandSequence.value),
                        static_cast<unsigned>(pending.action), result->status == CommandStatus::Accepted);
                }
            }
            if (pendingScannerActivation.has_value()
                && result->commandSequence.value == pendingScannerActivation->sequence.value)
                pendingScannerActivation->result = *result;
            if (result->status == CommandStatus::Rejected) {
                std::string rejection = "sequence=" + std::to_string(result->commandSequence.value)
                    + " reason=" + std::to_string(static_cast<int>(result->rejection));
                agentJournalWriteText("multiplayer_command_rejected", rejection.c_str());
                debug_printf("Multiplayer command %llu rejected with reason %d.\n",
                    static_cast<unsigned long long>(result->commandSequence.value),
                    static_cast<int>(result->rejection));
                pendingLocalItemDrop.reset();
                pendingLocalExitGrid.reset();
                lastSentCombatEndRevision = 0;
            }
        }
        // A fresh guest must establish the complete saved world before replaying
        // queued events against its temporary lobby actors.
        while (launchOptions.mode != NetworkLaunchMode::Join || replicaWorldReady) {
            std::optional<GameEvent> event = lobby.takePeerEvent();
            if (!event.has_value()) break;
            bool applied = false;
            if (const auto* movement = std::get_if<ActorMovementStartedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerMove(*movement);
            } else if (std::holds_alternative<EquipmentChangedEvent>(event->payload)) {
                // The checkpoint carries item flags, actor appearance and AP.
                applied = true;
            } else if (const auto* facing = std::get_if<ActorFacingChangedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerFacing(*facing);
            } else if (const auto* doorUse = std::get_if<DoorUseStartedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerDoorUse(*doorUse);
            } else if (const auto* pickup = std::get_if<ItemPickupStartedEvent>(&event->payload)) {
                // Ownership comes from the covering checkpoint, including stack merges.
                applied = true;
            } else if (const auto* pickup = std::get_if<ItemPickupCompletedEvent>(&event->payload)) {
                applied = true;
            } else if (const auto* loot = std::get_if<LootStartedEvent>(&event->payload)) {
                // Host approach and container scripts complete before this event.
                // Wait for their checkpoint before validating range or opening UI.
                pendingLootPresentations.emplace_back(event->sequence, *loot);
                applied = true;
            } else if (const auto* skill = std::get_if<SkillUseStartedEvent>(&event->payload)) {
                if (skill->skill == ExplorationSkill::Steal) {
                    // The actor may still be at the pre-approach position.
                    // Open inventory only after the covering host checkpoint.
                    pendingTheftPresentations.emplace_back(event->sequence, *skill);
                    applied = true;
                } else {
                    applied = networkWorldApplyPeerSkillUse(*skill);
                }
                if (smokeInventoryActions && applied && skill->skill == ExplorationSkill::Sneak
                    && networkWorldPhase() == SessionPhase::Combat && skill->actorId == EntityId { kGuestPlayerId.value }) {
                    ++smokeCombatSneakPeerEvents;
                }
            } else if (const auto* itemUse = std::get_if<ItemUseStartedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerItemUse(*itemUse);
            } else if (const auto* elevator = std::get_if<ElevatorTransitionedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerElevator(*elevator);
            } else if (const auto* exitGrid = std::get_if<ExitGridTransitionedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerExitGrid(*exitGrid);
            } else if (const auto* arrival = std::get_if<WorldMapArrivedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerWorldMapArrival(*arrival);
            } else if (const auto* transition = std::get_if<SceneryTransitionedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerSceneryTransition(*transition);
            } else if (const auto* rest = std::get_if<RestStateChangedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerRest(*rest);
            } else if (const auto* modal = std::get_if<SharedModalStateChangedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerSharedModal(*modal);
            } else if (const auto* requested = std::get_if<DialogueRequestedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerDialogueRequested(*requested);
                if (applied && smokeRosterDialogueProposer != 0) ++rosterDialogueSmoke.requestsSeen;
            } else if (const auto* vote = std::get_if<DialogueVoteRecordedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerDialogueVote(*vote);
                if (isDialogueSmokeScenario() && applied) {
                    const auto& ballots = networkWorldDialogueBallots();
                    if (ballots.size() == 2 && ballots[0].option.has_value()
                        && ballots[1].option.has_value()
                        && ballots[0].option != ballots[1].option) {
                        smokeDialogueTieObserved = true;
                    }
                }
            } else if (const auto* presentation = std::get_if<DialoguePresentationEvent>(&event->payload)) {
                applied = networkWorldApplyPeerDialoguePresentation(*presentation);
            } else if (const auto* feedback = std::get_if<PlayerFeedbackEvent>(&event->payload)) {
                applied = networkWorldApplyPeerPlayerFeedback(*feedback);
            } else if (const auto* activity = std::get_if<SharedActivityPublishedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerSharedActivity(*activity);
            } else if (const auto* route = std::get_if<WorldMapRouteSelectedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerWorldMapRoute(*route);
            } else if (const auto* transfer = std::get_if<InventoryTransferredEvent>(&event->payload)) {
                applied = networkWorldApplyInventoryTransfer(*transfer);
            } else if (const auto* distribution = std::get_if<CapsDistributedEvent>(&event->payload)) {
                applied = networkWorldApplyCapsDistribution(*distribution);
            } else if (const auto* barter = std::get_if<NpcBarterStateChangedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerNpcBarter(*barter);
            } else if (const auto* trade = std::get_if<DirectTradeStateChangedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerDirectTrade(*trade);
            } else if (const auto* drop = std::get_if<ItemDroppedEvent>(&event->payload)) {
                applied = networkWorldApplyItemDrop(*drop);
            } else if (const auto* attack = std::get_if<AttackStartedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerAttack(*attack);
                if (applied && smokeRosterEncounter) {
                    for (unsigned id = 1; id <= 4; ++id) {
                        auto actorId = networkWorldFindEntity(networkWorldPlayerActor(PlayerId { id }));
                        if (actorId.has_value() && *actorId == attack->actorId) {
                            ++rosterEncounterSmoke.observedAttacks[id];
                            std::fprintf(stderr, "NATIVE_ROSTER_ENCOUNTER_ATTACK observer=%u player=%u target=%u replicated=1\n",
                                networkRuntimePresentedPlayerId().value, id, attack->targetId.value);
                        }
                    }
                }
                if (applied && (smokeScenario == SmokeScenario::CombatAttack
                        || smokeScenario == SmokeScenario::CombatKill
                        || smokeScenario == SmokeScenario::CombatReconnect)) {
                    smokeCombatAttackObserved = true;
                    smokeCombatAttackEventSequence = event->sequence;
                    if (smokeScenario == SmokeScenario::CombatReconnect
                        && !smokeCombatReconnectRequested) {
                        smokeCombatReconnectRequested = lobby.disconnectForReconnect();
                        if (smokeCombatReconnectRequested) {
                            nextReconnectAttempt = std::chrono::steady_clock::now()
                                + std::chrono::milliseconds(500);
                        }
                    }
                }
            } else if (const auto* action = std::get_if<CombatActionResolvedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerCombatAction(*action);
                if (applied && smokeScenario == SmokeScenario::CombatMove
                    && action->kind == CombatActionKind::Move) {
                    smokeCombatAttackObserved = true;
                    smokeCombatAttackEventSequence = event->sequence;
                }
                if (applied && smokeScenario == SmokeScenario::CombatFace
                    && action->kind == CombatActionKind::Face) {
                    smokeCombatAttackObserved = true;
                    smokeCombatAttackEventSequence = event->sequence;
                }
                if (applied && (smokeScenario == SmokeScenario::CombatItem
                        || smokeScenario == SmokeScenario::CombatItemTarget)
                    && action->kind == CombatActionKind::UseItem) {
                    smokeCombatAttackObserved = true;
                    smokeCombatAttackEventSequence = event->sequence;
                }
                if (applied && smokeScenario == SmokeScenario::CombatReload
                    && action->kind == CombatActionKind::Reload) {
                    smokeCombatAttackObserved = true;
                    smokeCombatAttackEventSequence = event->sequence;
                }
            } else if (const auto* award = std::get_if<PartyExperienceAwardedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerPartyExperience(*award);
                if (applied && smokeRosterRewards) observeRosterRewardSmokeEvent(*award);
            } else if (const auto* start = std::get_if<CombatRequestedEvent>(&event->payload)) {
                applied = networkWorldFindObject(start->actorId) != nullptr;
            } else if (const auto* combat = std::get_if<CombatTurnStateChangedEvent>(&event->payload)) {
                applied = networkWorldApplyPeerCombatTurn(*combat);
                if (applied) {
                    if (smokeScenario == SmokeScenario::CombatTurn
                        || smokeScenario == SmokeScenario::CombatAttack
                        || smokeScenario == SmokeScenario::CombatMove
                        || smokeScenario == SmokeScenario::CombatKill
                        || smokeScenario == SmokeScenario::CombatFace
                        || smokeScenario == SmokeScenario::CombatItem
                        || smokeScenario == SmokeScenario::CombatItemTarget
                        || smokeScenario == SmokeScenario::CombatReload
                        || smokeScenario == SmokeScenario::CombatReconnect
                        || smokeScenario == SmokeScenario::CombatElevation
                        || smokeScenario == SmokeScenario::CombatScriptStatus) {
                        if (combat->phase == SessionPhase::Exploration) {
                            smokeCombatObservedExit = true;
                        } else if (!combat->state.initiative.empty()) {
                            PlayerId owner = combat->state.initiative[combat->state.activeIndex].ownerId;
                            smokeCombatObservedOwners.push_back(owner);
                        }
                    }
                    lastSentCombatEndRevision = 0;
                    if (combat->phase == SessionPhase::Exploration) {
                        char message[] = "Combat ended.";
                        display_print(message);
                    } else if (networkWorldActiveCombatOwner() == localPlayerId()) {
                        char message[] = "Your combat turn. Press Space to end turn.";
                        display_print(message);
                    } else if (networkWorldActiveCombatOwner() == kHostPlayerId) {
                        char message[] = "Host player's combat turn.";
                        display_print(message);
                    } else {
                        char message[] = "Host AI combat turn.";
                        display_print(message);
                    }
                }
            }
            if (!applied) {
                debug_printf("Multiplayer peer event could not be applied.\n");
            } else {
                if (std::holds_alternative<ExitGridTransitionedEvent>(event->payload)) {
                    pendingLocalExitGrid.reset();
                }
                if (const auto* drop = std::get_if<ItemDroppedEvent>(&event->payload)) {
                    continuePendingLocalItemDrop(*drop);
                }
                const auto* closedModal = std::get_if<SharedModalStateChangedEvent>(&event->payload);
                if ((closedModal != nullptr && closedModal->kind == SharedModalKind::Dialogue
                        && !closedModal->open)
                    || std::holds_alternative<InventoryTransferredEvent>(event->payload)
                    || std::holds_alternative<EquipmentChangedEvent>(event->payload)
                    || std::holds_alternative<AttackStartedEvent>(event->payload)
                    || std::holds_alternative<CombatActionResolvedEvent>(event->payload)
                    || std::holds_alternative<PartyExperienceAwardedEvent>(event->payload)
                    || std::holds_alternative<CombatTurnStateChangedEvent>(event->payload)
                    || std::holds_alternative<LootStartedEvent>(event->payload)
                    || std::holds_alternative<ItemPickupStartedEvent>(event->payload)
                    || std::holds_alternative<ItemPickupCompletedEvent>(event->payload)
                    || (std::get_if<DirectTradeStateChangedEvent>(&event->payload) != nullptr
                        && std::get<DirectTradeStateChangedEvent>(event->payload).inventoryChanged)
                    || std::holds_alternative<NpcBarterStateChangedEvent>(event->payload)
                    || (std::get_if<SkillUseStartedEvent>(&event->payload) != nullptr
                        && std::get<SkillUseStartedEvent>(event->payload).skill == ExplorationSkill::Steal)
                    || !pendingCombatEffectAcks.empty()) {
                    pendingCombatEffectAcks.push_back(event->sequence);
                } else if (!lobby.confirmPeerEventApplied(event->sequence)) {
                    debug_printf("Multiplayer peer event boundary could not be confirmed.\n");
                }
            }
        }
        while (std::optional<WorldSnapshot> state = lobby.takeAuthoritativeState()) {
            // The lobby drains ordered events before state packets. A state
            // captured before a map-arrival event must not roll the freshly
            // loaded destination back to its old transition phase.
            if (state->lastIncludedEvent.value < lobby.lastAppliedEvent().value
                || state->phaseRevision < networkWorldPhaseRevision()) {
                continue;
            }
            if (!networkWorldApplyAuthoritativeState(*state)) {
                std::fprintf(stderr,
                    "Multiplayer authoritative state failed at event=%llu phase=%d.\n",
                    static_cast<unsigned long long>(state->lastIncludedEvent.value),
                    static_cast<int>(state->phase));
                debug_printf("Multiplayer authoritative state could not be applied.\n");
            } else {
                const bool firstNativeCheckpoint = !replicaWorldReady;
                replicaWorldReady = true;
                while (!pendingTheftPresentations.empty()
                    && pendingTheftPresentations.front().first.value <= state->lastIncludedEvent.value) {
                    const auto& skill = pendingTheftPresentations.front().second;
                    if (state->phase == SessionPhase::Exploration && !networkWorldApplyPeerSkillUse(skill))
                        debug_printf("Multiplayer checkpointed theft presentation could not be applied.\n");
                    pendingTheftPresentations.pop_front();
                }
                while (!pendingLootPresentations.empty()
                    && pendingLootPresentations.front().first.value <= state->lastIncludedEvent.value) {
                    auto loot = pendingLootPresentations.front().second;
                    pendingLootPresentations.pop_front();
                    if ((state->phase == SessionPhase::Exploration || state->phase == SessionPhase::Combat)
                        && !networkWorldApplyPeerLoot(loot))
                        debug_printf("Multiplayer checkpointed loot presentation could not be applied.\n");
                }
                while (!pendingCombatEffectAcks.empty()
                    && pendingCombatEffectAcks.front().value <= state->lastIncludedEvent.value) {
                    pendingCombatEffectAcks.pop_front();
                }
                // A complete applied checkpoint supersedes every covered event,
                // including replay events rendered obsolete by a map arrival.
                // Keeping the old cursor would strand all later acknowledgements.
                if ((firstNativeCheckpoint || state->lastIncludedEvent.value > lobby.lastAppliedEvent().value)
                    && !lobby.confirmSnapshotApplied(state->lastIncludedEvent)) {
                    debug_printf("Multiplayer authoritative checkpoint boundary could not be confirmed.\n");
                    lobby.abortRecovery();
                    break;
                }
                if (state->phase == SessionPhase::Ending
                    && !confirmEndingAndDrain(state->phaseRevision)) {
                    debug_printf("Multiplayer ending checkpoint could not be confirmed.\n");
                }
                if (state->phase == SessionPhase::Ending && state->story.revision != 0
                    && state->story.kind == StoryPresentationKind::Finale && !state->story.active)
                    game_user_wants_to_quit = 2;
                if ((smokeScenario == SmokeScenario::CombatAttack
                        || smokeScenario == SmokeScenario::CombatMove
                        || smokeScenario == SmokeScenario::CombatKill
                        || smokeScenario == SmokeScenario::CombatFace
                        || smokeScenario == SmokeScenario::CombatItem
                        || smokeScenario == SmokeScenario::CombatItemTarget
                        || smokeScenario == SmokeScenario::CombatReload
                        || smokeScenario == SmokeScenario::CombatReconnect
                        || smokeScenario == SmokeScenario::CombatElevation
                        || smokeScenario == SmokeScenario::CombatScriptStatus)
                    && smokeCombatAttackObserved
                    && state->lastIncludedEvent.value
                        >= smokeCombatAttackEventSequence.value) {
                    smokeCombatAttackStateApplied = true;
                    if (state->phase == SessionPhase::Combat
                        && !smokeCombatActionCheckpointConserved) {
                        Object* actor = networkWorldPlayerActor(kGuestPlayerId);
                        bool apConserved = actor != nullptr && smokeCombatInitialAp >= 2
                            && actor->data.critter.combat.ap
                                == smokeCombatInitialAp - 2;
                        if (smokeScenario == SmokeScenario::CombatItem
                            || smokeScenario == SmokeScenario::CombatItemTarget) {
                            smokeCombatActionCheckpointConserved = apConserved
                                && networkWorldCombatSmokeActorHealed()
                                && networkWorldFindObject(smokeCombatActionItemId) == nullptr;
                        } else if (smokeScenario == SmokeScenario::CombatReload) {
                            smokeCombatActionCheckpointConserved = apConserved
                                && networkWorldCombatSmokeWeaponLoaded()
                                && networkWorldCombatSmokeAmmoUnits()
                                    == smokeCombatInitialAmmoUnits;
                        } else if (smokeScenario == SmokeScenario::CombatFace) {
                            smokeCombatActionCheckpointConserved = actor != nullptr
                                && actor->data.critter.combat.ap == smokeCombatInitialAp
                                && actor->rotation
                                    == (smokeCombatInitialRotation + 1) % ROTATION_COUNT;
                        }
                        if (smokeScenario == SmokeScenario::CombatItem
                            || smokeScenario == SmokeScenario::CombatItemTarget
                            || smokeScenario == SmokeScenario::CombatReload
                            || smokeScenario == SmokeScenario::CombatFace) {
                            std::fprintf(stderr,
                                "Combat action checkpoint: scenario=%s initialAp=%d currentAp=%d itemPresent=%d ammoBefore=%d ammoNow=%d valid=%d.\n",
                                smokeScenarioName(), smokeCombatInitialAp,
                                actor != nullptr ? actor->data.critter.combat.ap : -1,
                                networkWorldFindObject(smokeCombatActionItemId) != nullptr,
                                smokeCombatInitialAmmoUnits,
                                smokeScenario == SmokeScenario::CombatReload
                                    ? networkWorldCombatSmokeAmmoUnits() : -1,
                                smokeCombatActionCheckpointConserved);
                        }
                    }
                }
                if ((smokeScenario == SmokeScenario::CombatTurn
                        || smokeScenario == SmokeScenario::CombatAttack
                        || smokeScenario == SmokeScenario::CombatMove
                        || smokeScenario == SmokeScenario::CombatKill
                        || smokeScenario == SmokeScenario::CombatFace
                        || smokeScenario == SmokeScenario::CombatItem
                        || smokeScenario == SmokeScenario::CombatItemTarget
                        || smokeScenario == SmokeScenario::CombatReload
                        || smokeScenario == SmokeScenario::CombatReconnect
                        || smokeScenario == SmokeScenario::CombatElevation
                        || smokeScenario == SmokeScenario::CombatScriptStatus)
                    && state->phase == SessionPhase::Exploration
                    && smokeCombatObservedExit) {
                    smokeCombatReceivedExplorationState = true;
                }
            }
        }
        if (pendingLocalExitGrid.has_value()
            && networkWorldPhase() == SessionPhase::Exploration
            && networkWorldReadyLocalExitGrid() != pendingLocalExitGrid) {
            pendingLocalExitGrid.reset();
        }
        if (!pendingLocalExitGrid.has_value()) {
            std::optional<EntityId> readyExit = networkWorldReadyLocalExitGrid();
            if (readyExit.has_value()) {
                networkRuntimeSubmitLocalExitGrid(*readyExit);
            }
        }
        presentPartyReadiness();
        if (smokeNativeCompanion.has_value() && networkWorldPhase() == SessionPhase::Dialogue) {
            const auto* presentation = networkWorldDialoguePresentation();
            auto* talker = playerStateForActor(networkWorldPlayerActor(*smokeNativeCompanion));
            auto* other = playerStateForActor(networkWorldPlayerActor(*smokeNativeCompanion == kHostPlayerId ? kGuestPlayerId : kHostPlayerId));
            if (presentation != nullptr && talker != nullptr && other != nullptr) {
                if (!smokeNativeCompanionIntroName) {
                    for (const auto& option : presentation->options) {
                        if (option.find("I'm ") == std::string::npos) continue;
                        bool correct = option.find("I'm " + talker->name + ".") != std::string::npos
                            && option.find(other->name) == std::string::npos;
                        smokeNativeCompanionIntroName = correct;
                        smokeNativeCompanionNameFailed |= !correct;
                        std::fprintf(stderr, "NATIVE_COMPANION_TALKER_NAME_%s role=%s stage=option expected=%s actual=%s\n",
                            correct ? "PASS" : "FAIL", launchOptions.mode == NetworkLaunchMode::Host ? "host" : "guest", talker->name.c_str(), option.c_str());
                        break;
                    }
                }
                if (!smokeNativeCompanionReplyName && (presentation->reply.rfind("So, ", 0) == 0
                        || presentation->reply.rfind("What can I do for you, ", 0) == 0)) {
                    bool correct = presentation->reply.find(talker->name) != std::string::npos
                        && presentation->reply.find(other->name) == std::string::npos;
                    smokeNativeCompanionReplyName = correct;
                    smokeNativeCompanionNameFailed |= !correct;
                    std::fprintf(stderr, "NATIVE_COMPANION_TALKER_NAME_%s role=%s stage=reply expected=%s actual=%s\n",
                        correct ? "PASS" : "FAIL", launchOptions.mode == NetworkLaunchMode::Host ? "host" : "guest", talker->name.c_str(), presentation->reply.c_str());
                }
            }
        }
        if (isDialogueSmokeScenario() && !smokeNativeDialogueDefeat.has_value() && !smokeNativeCompanion.has_value()
            && networkWorldPhase() == SessionPhase::Dialogue) {
            if (const auto* presentation = networkWorldDialoguePresentation();
                presentation != nullptr
                && presentation->revision != smokeDialogueLastVotedRevision) {
                if (smokeScenario == SmokeScenario::DialogueGuest
                    && presentation->actorId == EntityId { kGuestPlayerId.value }) {
                    smokeDialogueGuestPresentationObserved = true;
                }
                std::uint8_t option = launchOptions.mode == NetworkLaunchMode::Host
                    ? 0
                    : static_cast<std::uint8_t>(presentation->options.size() > 1 ? 1 : 0);
                std::uint64_t revision = presentation->revision;
                if (networkRuntimeSubmitDialogueVote(revision, option)) {
                    if (launchOptions.mode == NetworkLaunchMode::Join) {
                        for (const DialogueBallot& ballot : networkWorldDialogueBallots()) {
                            if (ballot.playerId == kHostPlayerId
                                && ballot.option.has_value()
                                && *ballot.option != option) {
                                smokeDialogueTieObserved = true;
                            }
                        }
                    }
                    smokeDialogueLastVotedRevision = revision;
                    smokeDialogueRounds++;
                    std::fprintf(stderr,
                        "Dialogue smoke %s voted revision=%llu option=%u count=%zu.\n",
                        launchOptions.mode == NetworkLaunchMode::Host ? "host" : "guest",
                        static_cast<unsigned long long>(revision), option,
                        presentation->options.size());
                }
            }
            const auto& ballots = networkWorldDialogueBallots();
            if (ballots.size() == 2 && ballots[0].option.has_value()
                && ballots[1].option.has_value()
                && ballots[0].option != ballots[1].option) {
                smokeDialogueTieObserved = true;
            }
        }
    }
    if (smokeRosterEncounter && !tickRosterEncounterSmoke()) {
        rosterEncounterSmoke.failed = true;
        if (launchOptions.mode == NetworkLaunchMode::Host && isInCombat()) combat_over_from_load();
    }
    if (smokeRosterDialogueProposer != 0 && !tickRosterDialogueVoteSmoke()) {
        rosterDialogueSmoke.failed = true;
        if (launchOptions.mode == NetworkLaunchMode::Host && networkWorldPhase() == SessionPhase::Dialogue)
            networkWorldEndDialogue();
    }
    networkRuntimeProcessPartyDefeat();
    reportAgentWorldState();
    reportLobbyStatus();
}

bool startConfiguredRuntime()
{
    smokeRosterHostReleased = false;
    std::uint64_t digest = compatibilityDigest();
    if (digest == 0) {
        setStatus("MULTIPLAYER CONNECTION FAILED: COULD NOT FINGERPRINT GAME DATA");
        return false;
    }

    SessionId sessionId = launchOptions.mode == NetworkLaunchMode::Host ? createSessionId() : SessionId {};
    reconnectTokens.reset(sessionId);
    rosterPregameStarted = rosterGameplayStarted = false;
    rosterSmokeFacedPlayers.clear();
    rosterSmokeReconnectedPlayers.clear();
    rosterTradeSmoke = {};
    rosterRewardSmoke = {};
    rosterEncounterSmoke = {};
    rosterCompanionSmoke = {};
    rosterDialogueSmoke = {};
    if (configuredPlayers > 2 && launchOptions.mode == NetworkLaunchMode::Host) {
        if (!rosterBootstrap.start(launchOptions.port, digest, sessionId, 5000, configuredPlayers)
            || !rosterLobby.startHost(sessionId, configuredPlayers)) {
            setStatus("MULTIPLAYER ROSTER HOST FAILED: COULD NOT LISTEN");
            return false;
        }
        rosterPregameStarted = true;
        launchOptions.port = rosterBootstrap.port();
        std::string status = "MULTIPLAYER HOST: WAITING ON PORT " + std::to_string(rosterBootstrap.port())
            + " PLAYERS " + std::to_string(configuredPlayers);
        if (auto identity = rosterBootstrap.identity()) status += " FINGERPRINT " + formatTransportPeerIdentity(*identity);
        setStatus(status);
    } else {
        if (!bootstrap.start(launchOptions, digest, sessionId, 5000, configuredPlayers)) {
            setStatus(std::string("MULTIPLAYER CONNECTION FAILED: ") + networkBootstrapErrorMessage(bootstrap.error()));
            return false;
        }
        if (launchOptions.mode == NetworkLaunchMode::Host
            && reconnectTokens.install(kGuestPlayerId, bootstrap.reconnectToken()) != ReconnectTokenError::None) {
            setStatus("MULTIPLAYER CONNECTION FAILED: COULD NOT INSTALL RECONNECT CREDENTIAL");
            bootstrap.stop();
            return false;
        }
        reportedState = bootstrap.state();
        if (launchOptions.mode == NetworkLaunchMode::Host) {
            std::string status = "MULTIPLAYER HOST: WAITING ON PORT " + std::to_string(bootstrap.port());
            if (auto identity = bootstrap.localIdentity()) status += " FINGERPRINT " + formatTransportPeerIdentity(*identity);
            setStatus(status);
        } else {
            setStatus("MULTIPLAYER GUEST: CONNECTING TO " + launchOptions.address + ":" + std::to_string(launchOptions.port)
                + (launchOptions.expectedHostIdentity.has_value() ? " WITH VERIFIED FINGERPRINT" : " USING TOFU"));
        }
    }

    if (!backgroundProcessRegistered) {
        add_bk_process(networkRuntimeBackgroundProcess);
        set_input_observer(networkRuntimeProcessPendingStory);
        backgroundProcessRegistered = true;
    }
    set_background_processing_when_inactive(true);
    return true;
}

} // namespace

void networkRuntimeRequestCombatTurnCheckpoint()
{
    if (launchOptions.mode == NetworkLaunchMode::Host
        && networkWorldActive()
        && networkWorldPhase() == SessionPhase::Combat) {
        nextAuthoritativeState = {};
    }
}

bool networkRuntimeConfigure(int argc, char** argv)
{
    smokeRosterHostReleased = false;
    initialHostWorldWaiting = initialSetupAnimationDrain = initialHostCanceled = false;
    initialWorldCheckpoint.reset();
    if (agentStartupProbe.liveProbeActive) engineExecutionProbeEnd();
    agentStartupProbe = {};
#if !FALLOUT_ENABLE_MULTIPLAYER
    launchOptions = {};
    smokeTestEnabled = false;
    for (int index = 1; index < argc; index++) {
        if (argv[index] != nullptr
            && std::strncmp(argv[index], "--multiplayer", 13) == 0) {
            std::fprintf(stderr,
                "Multiplayer support is disabled in this build (FALLOUT_ENABLE_MULTIPLAYER=OFF).\n");
            return false;
        }
    }
    return true;
#else
    configuredPlayers = 2;
    bool playerCountSpecified = false;
    for (int index = 1; index < argc; ++index) {
        std::string argument = argv[index] != nullptr ? argv[index] : "";
        const std::string prefix = "--multiplayer-players=";
        if (argument != "--multiplayer-players" && argument.rfind(prefix, 0) != 0) continue;
        std::string count = argument.rfind(prefix, 0) == 0 ? argument.substr(prefix.size())
            : index + 1 < argc && argv[index + 1] != nullptr ? argv[++index] : "";
        if (playerCountSpecified || count.size() != 1 || count[0] < '2' || count[0] > '4') {
            std::fprintf(stderr, "Invalid multiplayer player count: specify 2, 3 or 4 once.\n");
            return false;
        }
        configuredPlayers = static_cast<std::size_t>(count[0] - '0');
        playerCountSpecified = true;
    }
    NetworkLaunchParseResult result = parseNetworkLaunchOptions(argc, argv);
    if (!result) {
        std::fprintf(stderr, "Invalid multiplayer launch options: %s.\n", networkLaunchParseErrorMessage(result.error));
        return false;
    }
    launchOptions = result.options;
    smokeTestEnabled = false;
    smokeNativeRoster = smokeNativeRosterTravel = smokeNativeRosterRoundTrip = false;
    smokeRosterWorldMapProposer = 0;
    smokeRosterWorldMapTakeover = false;
    rosterWorldMapSmoke = {};
    smokeRosterSave = smokeRosterReconnect = smokeRosterCombat = smokeRosterRest = smokeRosterTrade = false;
    smokeRosterRewards = smokeRosterEncounter = smokeRosterCompanions = smokeRosterLoot = false;
    smokeRosterDialogueProposer = 0;
    smokeRosterSavedSlot = -1;
    smokeScenario = SmokeScenario::Movement;
    smokeNativeInventoryDefeat = smokeNativeInventoryDefeatTriggered = false;
    smokeNativeInventoryHeldAt = {};
    smokeNativeTimerDefeat.reset();
    smokeNativeTimerDefeatTriggered = false;
    smokeNativeDialogueDefeat.reset();
    smokeNativeBarterDefeat = smokeNativeDialogueDefeatTriggered = false;
    smokeNativeDialogueReadyAt = {};
    smokeNativeDefeatMethod = "damage";
    smokeNativeDefeatReconnect = smokeNativeDefeatReconnectRequested = false;
    smokeNativeGuestDialogueAt = {};
    smokeNativePipboyDefeat = smokeNativePipboyScreensaver = false;
    smokeNativePipboyReadyAt = {};
    smokeNativeDefeatHazard.clear();
    smokeNativeDefeatHazardPassed = false;
    smokeNativeAutomapDefeat.reset();
    smokeNativeAutomapDefeatArmed = smokeNativeAutomapDefeatTriggered = false;
    replicaWorldReady = false;
    storyPlaying = storyFailed = false;
    playedStoryRevision = storyCompletionSent = 0;
    smokeNativeBarterQuantityDefeat = false;
    smokeNativeStory = false;
    smokeNativeStoryReconnect = smokeNativeStoryReconnectRequested = smokeNativeStoryMissing = false;
    smokeNativeWorldDiscovery = false;
    smokeNativeSnapshotCapacity = false;
    smokeNativeCompanion.reset();
    smokeNativeCompanionDeath = false;
    smokeNativeCompanionCleanup = false;
    smokeNativeCompanionBattle = smokeNativeCompanionHostility = false;
    smokeNativeCompanionIntroName = smokeNativeCompanionReplyName = smokeNativeCompanionNameFailed = false;
    smokeWeaponPid = 0;
    smokeAttackHitMode = HIT_MODE_PUNCH;
    smokeAttackLocation = HIT_LOCATION_UNCALLED;
    smokeRestMinutes = 10;
    smokeRestInterrupt = false;
    smokeWorldMapState = false;
    smokeWorldMapGuestController = false;
    smokeWorldMapTakeover = false;
    smokeWorldMapTown = false;
    smokeWorldMapEncounter = false;
    smokeWorldMapQueue = false;
    announcedWorldMapProposer.reset();
    announcedWorldMapReadyPlayers.clear();
    announcedLocalIdentity.clear();
    announcedExitGathering.clear();
    for (int index = 1; index < argc; index++) {
        if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-test") == 0) {
            smokeTestEnabled = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-roster") == 0) {
            smokeNativeRoster = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-roster-travel") == 0) {
            smokeNativeRosterTravel = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-roster-roundtrip") == 0) {
            smokeNativeRosterTravel = smokeNativeRosterRoundTrip = true;
        } else if (argv[index] != nullptr && std::strncmp(argv[index], "--multiplayer-smoke-roster-worldmap=", 36) == 0) {
            const std::string player = std::string(argv[index]).substr(36);
            if (player.size() != 1 || player[0] < '1' || player[0] > '4') return false;
            smokeRosterWorldMapProposer = static_cast<unsigned>(player[0] - '0');
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-roster-worldmap-takeover") == 0) {
            smokeRosterWorldMapTakeover = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-roster-save") == 0) {
            smokeRosterSave = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-roster-reconnect") == 0) {
            smokeRosterReconnect = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-roster-combat") == 0) {
            smokeRosterCombat = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-roster-rest") == 0) {
            smokeRosterRest = true;
            smokeScenario = SmokeScenario::Rest;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-roster-trade") == 0) {
            smokeRosterTrade = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-roster-rewards") == 0) {
            smokeRosterRewards = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-roster-encounter") == 0) {
            smokeRosterEncounter = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-roster-companions") == 0) {
            smokeRosterCompanions = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-roster-loot") == 0) {
            smokeRosterLoot = true;
        } else if (argv[index] != nullptr
            && (std::strcmp(argv[index], "--multiplayer-smoke-roster-dialogue=3") == 0
                || std::strcmp(argv[index], "--multiplayer-smoke-roster-dialogue=4") == 0)) {
            smokeRosterDialogueProposer = static_cast<unsigned>(argv[index][std::strlen(argv[index]) - 1] - '0');
        } else if (argv[index] != nullptr && std::strncmp(argv[index], "--multiplayer-smoke-roster-saved-slot=", 38) == 0) {
            const std::string slot = std::string(argv[index]).substr(38);
            if (slot.size() != 1 || slot[0] < '0' || slot[0] > '9') return false;
            smokeRosterSavedSlot = slot[0] - '0';
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-knife-gift") == 0) {
            smokeKnifeGift = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-inventory-actions") == 0) {
            smokeInventoryActions = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-saved-slot") == 0) {
            smokeSavedSlot = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-snapshot-capacity") == 0) {
            smokeNativeSnapshotCapacity = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-world-discovery") == 0) {
            smokeNativeWorldDiscovery = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-container-loot") == 0) {
            smokeNativeContainerLoot = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-container-loot-host") == 0) {
            smokeNativeContainerLoot = true;
            smokeNativeContainerLootHost = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-combat-loot") == 0) {
            smokeNativeCombatLoot = true;
            smokeNativeCombatInventory = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-combat-inventory") == 0) {
            smokeNativeCombatInventory = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-guest-combat-start") == 0) {
            smokeGuestCombatStart = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-guest-combat-attack") == 0) {
            smokeGuestCombatStart = smokeGuestCombatAttack = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-guest-combat-floor") == 0) {
            smokeGuestCombatStart = smokeGuestCombatFloor = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-companion=host") == 0) {
            smokeNativeCompanion = kHostPlayerId;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-companion=guest") == 0) {
            smokeNativeCompanion = kGuestPlayerId;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-companion-death") == 0) {
            smokeNativeCompanionDeath = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-companion-cleanup") == 0) {
            smokeNativeCompanionCleanup = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-companion-battle") == 0) {
            smokeNativeCompanionBattle = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-companion-hostility") == 0) {
            smokeNativeCompanionHostility = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-story-reconnect") == 0) {
            smokeNativeStoryReconnect = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-story-missing") == 0) {
            smokeNativeStoryMissing = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-story") == 0) {
            smokeNativeStory = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-automap") == 0) {
            smokeNativeAutomap = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-automap-defeat=host") == 0) {
            smokeNativeAutomap = true;
            smokeNativeAutomapDefeat = kHostPlayerId;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-automap-defeat=guest") == 0) {
            smokeNativeAutomap = true;
            smokeNativeAutomapDefeat = kGuestPlayerId;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-dialogue-defeat=host") == 0) {
            smokeNativeDialogueDefeat = kHostPlayerId;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-dialogue-defeat=guest") == 0) {
            smokeNativeDialogueDefeat = kGuestPlayerId;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-defeat-reconnect") == 0) {
            smokeNativeDefeatReconnect = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-barter-quantity-defeat") == 0) {
            smokeNativeBarterQuantityDefeat = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-barter-defeat") == 0) {
            smokeNativeBarterDefeat = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-defeat-method=script") == 0) {
            smokeNativeDefeatMethod = "script";
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-defeat-method=simultaneous") == 0) {
            smokeNativeDefeatMethod = "simultaneous";
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-pipboy-defeat") == 0) {
            smokeNativePipboyDefeat = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-pipboy-screensaver") == 0) {
            smokeNativePipboyDefeat = smokeNativePipboyScreensaver = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-hazard=poison") == 0) {
            smokeNativeDefeatHazard = "poison";
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-hazard=radiation") == 0) {
            smokeNativeDefeatHazard = "radiation";
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-explosive-timer") == 0) {
            smokeNativeExplosiveTimer = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-timer-defeat=host") == 0) {
            smokeNativeExplosiveTimer = true;
            smokeNativeTimerDefeat = kHostPlayerId;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-timer-defeat=guest") == 0) {
            smokeNativeExplosiveTimer = true;
            smokeNativeTimerDefeat = kGuestPlayerId;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-character-editor") == 0) {
            smokeNativeCharacterEditor = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-inventory-defeat") == 0) {
            smokeNativeInventory = smokeNativeInventoryDefeat = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-native-inventory") == 0) {
            smokeNativeInventory = true;
        } else if (argv[index] != nullptr && std::strncmp(argv[index], "--multiplayer-smoke-native-dense-map=", 37) == 0) {
            smokeNativeDenseMapName = argv[index] + 37;
            struct DenseMap { const char* name; int map; };
            static constexpr DenseMap maps[] = {
                { "gunrunners", MAP_LAGUNRUN }, { "hub", MAP_HUBDWNTN },
                { "necropolis", MAP_HALLDED }, { "mariposa", MAP_MBSTRG12 },
                { "cathedral", MAP_CHILDRN1 },
            };
            for (const auto& map : maps) {
                if (smokeNativeDenseMapName == map.name) { smokeNativeDenseMap = map.map; break; }
            }
            if (smokeNativeDenseMap < 0) { std::fprintf(stderr, "Unknown native dense map.\n"); return false; }
        } else if (argv[index] != nullptr && std::strncmp(argv[index], "--multiplayer-smoke-native-weapon-family=", 41) == 0) {
            smokeNativeWeaponFamily = argv[index] + 41;
            struct Family { const char* name; int pid; bool secondary; };
            static constexpr Family families[] = {
                { "smg", 9, true }, { "assault", 23, true }, { "minigun", 12, false },
                { "grenade", 25, false }, { "rocket", 13, false }, { "laser", 16, false },
                { "plasma", 24, false }, { "flamer", 11, false },
                { "laser-rifle", 118, false }, { "plasma-rifle", 15, false },
            };
            bool known = false;
            for (const auto& family : families) {
                if (smokeNativeWeaponFamily == family.name) {
                    smokeWeaponPid = family.pid;
                    smokeAttackHitMode = family.secondary ? HIT_MODE_RIGHT_WEAPON_SECONDARY : HIT_MODE_RIGHT_WEAPON_PRIMARY;
                    smokeAttackLocation = HIT_LOCATION_UNCALLED;
                    known = true;
                    break;
                }
            }
            if (!known) { std::fprintf(stderr, "Unknown native weapon family.\n"); return false; }
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-weapon=knife") == 0) {
            smokeWeaponPid = 4;
            smokeAttackHitMode = HIT_MODE_RIGHT_WEAPON_PRIMARY;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-weapon=pistol") == 0) {
            smokeWeaponPid = 8;
            smokeAttackHitMode = HIT_MODE_RIGHT_WEAPON_PRIMARY;
            smokeAttackLocation = HIT_LOCATION_HEAD;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=door") == 0) {
            smokeScenario = SmokeScenario::Door;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=pickup") == 0) {
            smokeScenario = SmokeScenario::Pickup;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=loot") == 0) {
            smokeScenario = SmokeScenario::Loot;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=trade") == 0) {
            smokeScenario = SmokeScenario::DirectTrade;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=transfer") == 0) {
            smokeScenario = SmokeScenario::PlayerTransfer;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=skill") == 0) {
            smokeScenario = SmokeScenario::Skill;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=scenery") == 0) {
            smokeScenario = SmokeScenario::Scenery;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=container") == 0) {
            smokeScenario = SmokeScenario::Container;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=quest") == 0) {
            smokeScenario = SmokeScenario::Quest;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=elevation") == 0) {
            smokeScenario = SmokeScenario::Elevation;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=map-transition") == 0) {
            smokeScenario = SmokeScenario::MapTransition;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=exit-grid") == 0) {
            smokeScenario = SmokeScenario::ExitGrid;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=stairs") == 0) {
            smokeScenario = SmokeScenario::Stairs;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=typed-stairs-independent") == 0) {
            smokeScenario = SmokeScenario::TypedStairsIndependent;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=typed-stairs-cross-map") == 0) {
            smokeScenario = SmokeScenario::TypedStairsCrossMap;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=rest") == 0) {
            smokeScenario = SmokeScenario::Rest;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=combat-turn") == 0) {
            smokeScenario = SmokeScenario::CombatTurn;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=combat-attack") == 0) {
            smokeScenario = SmokeScenario::CombatAttack;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=combat-move") == 0) {
            smokeScenario = SmokeScenario::CombatMove;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=combat-kill") == 0) {
            smokeScenario = SmokeScenario::CombatKill;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=combat-face") == 0) {
            smokeScenario = SmokeScenario::CombatFace;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=combat-item") == 0) {
            smokeScenario = SmokeScenario::CombatItem;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=combat-item-target") == 0) {
            smokeScenario = SmokeScenario::CombatItemTarget;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=combat-reload") == 0) {
            smokeScenario = SmokeScenario::CombatReload;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=combat-reconnect") == 0) {
            smokeScenario = SmokeScenario::CombatReconnect;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=combat-elevation") == 0) {
            smokeScenario = SmokeScenario::CombatElevation;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=combat-script-status") == 0) {
            smokeScenario = SmokeScenario::CombatScriptStatus;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=dialogue") == 0) {
            smokeScenario = SmokeScenario::Dialogue;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=dialogue-guest") == 0) {
            smokeScenario = SmokeScenario::DialogueGuest;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=recovery") == 0) {
            smokeScenario = SmokeScenario::Recovery;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=worldmap-host") == 0) {
            smokeScenario = SmokeScenario::WorldMapTravel;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=worldmap-guest") == 0) {
            smokeScenario = SmokeScenario::WorldMapTravel;
            smokeWorldMapGuestController = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=worldmap-takeover") == 0) {
            smokeScenario = SmokeScenario::WorldMapTravel;
            smokeWorldMapGuestController = true;
            smokeWorldMapTakeover = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=worldmap-town") == 0) {
            smokeScenario = SmokeScenario::WorldMapTravel;
            smokeWorldMapTown = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=worldmap-town-guest") == 0) {
            smokeScenario = SmokeScenario::WorldMapTravel;
            smokeWorldMapTown = true;
            smokeWorldMapGuestController = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=worldmap-encounter") == 0) {
            smokeScenario = SmokeScenario::WorldMapTravel;
            smokeWorldMapEncounter = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-scenario=worldmap-queue") == 0) {
            smokeScenario = SmokeScenario::WorldMapTravel;
            smokeWorldMapQueue = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-rest-interrupt") == 0) {
            smokeRestInterrupt = true;
        } else if (argv[index] != nullptr && std::strcmp(argv[index], "--multiplayer-smoke-worldmap-state") == 0) {
            smokeWorldMapState = true;
        } else if (argv[index] != nullptr
            && std::strncmp(argv[index], "--multiplayer-smoke-rest-minutes=", 33) == 0) {
            char* end = nullptr;
            long minutes = std::strtol(argv[index] + 33, &end, 10);
            if (end == argv[index] + 33 || *end != '\0'
                || minutes < 0 || minutes > 360
                || !isValidRestMinutes(static_cast<int>(minutes))
                || minutes == 0) {
                std::fprintf(stderr, "Invalid --multiplayer-smoke-rest-minutes value.\n");
                return false;
            }
            smokeRestMinutes = static_cast<int>(minutes);
        } else if (argv[index] != nullptr
            && std::strncmp(argv[index], "--multiplayer-smoke-rest-choice=", 32) == 0) {
            const char* choice = argv[index] + 32;
            smokeRestMinutes = std::strcmp(choice, "until_morning") == 0 ? kRestUntilMorning
                : std::strcmp(choice, "until_noon") == 0 ? kRestUntilNoon
                : std::strcmp(choice, "until_evening") == 0 ? kRestUntilEvening
                : std::strcmp(choice, "until_midnight") == 0 ? kRestUntilMidnight
                : std::strcmp(choice, "until_healed") == 0 ? kRestUntilHealed
                : 0;
            if (smokeRestMinutes == 0) {
                std::fprintf(stderr, "Invalid --multiplayer-smoke-rest-choice value.\n");
                return false;
            }
        }
    }
    if (smokeNativeCompanionCleanup && (!smokeTestEnabled || !smokeNativeCompanion.has_value())) {
        std::fprintf(stderr, "Native companion cleanup requires the companion smoke fixture.\n");
        return false;
    }
    if (smokeNativeDenseMap >= 0 && (!smokeTestEnabled || smokeScenario != SmokeScenario::Recovery)) {
        std::fprintf(stderr, "Native dense map requires the recovery smoke fixture.\n");
        return false;
    }
    if (!smokeNativeWeaponFamily.empty() && (!smokeTestEnabled || smokeScenario != SmokeScenario::CombatAttack)) {
        std::fprintf(stderr, "Native weapon family requires the combat-attack smoke fixture.\n");
        return false;
    }
    if (smokeTestEnabled && launchOptions.mode == NetworkLaunchMode::Disabled) {
        std::fprintf(stderr, "--multiplayer-smoke-test requires --multiplayer-host or --multiplayer-join.\n");
        return false;
    }
    if (smokeRestInterrupt && (smokeScenario != SmokeScenario::Rest
            || smokeRestMinutes != kRestUntilMorning)) {
        std::fprintf(stderr, "The rest interruption fixture requires rest until_morning.\n");
        return false;
    }
    if (smokeWorldMapState && smokeScenario != SmokeScenario::Movement) {
        std::fprintf(stderr, "The world-map state fixture requires the movement scenario.\n");
        return false;
    }
    pendingLocalSheet.reset();
    smokeCombatAutoEnd = false;
    smokeCombatAutoEndRevision = 0;
    smokeCombatHostTurnCount = 0;
    smokeCombatAcceptedAttackCount = 0;
    smokeCombatHostReattached = false;
    smokeCombatPostReconnectGuestTurnCompleted = false;
    smokeCombatScriptStatusObserved = false;
    smokeCombatScriptStatusSeeded = false;
    smokeCombatObservedOwners.clear();
    smokeCombatObservedExit = false;
    smokeCombatReceivedExplorationState = false;
    smokeCombatExitAfterAttack = false;
    smokeCombatAttackAccepted = false;
    smokeCombatAttackSent = false;
    smokeCombatAttackObserved = false;
    smokeCombatAttackStateApplied = false;
    smokeCombatActionCheckpointConserved = false;
    smokeCombatInitialAp = -1;
    smokeCombatInitialAmmoUnits = -1;
    smokeCombatInitialRotation = -1;
    smokeCombatActionItemId = {};
    smokeCombatAttackEventSequence = {};
    smokeCombatReconnectRequested = false;
    smokeCombatLastLoggedAck = std::numeric_limits<std::uint64_t>::max();
    pendingRecoveryRequest.reset();
    pendingLocalItemDrop.reset();
    pendingLocalExitGrid.reset();
    pendingLocalRestRequest.reset();
    deferredPeerRestCommand.reset();
    discardReconnectTransport();
    reconnectLastApplied = {};
    nextHostCommandSequence = 1;
    reconnectTokens.invalidateAll();
    nextReconnectAttempt = {};
    nextAuthoritativeState = {};
    nextAgentWorldReport = {};
    runtimeStatus.clear();
    lobbyStarted = false;
    return true;
#endif
}

bool networkRuntimeSmokeTestEnabled()
{
    return smokeTestEnabled;
}

bool networkRuntimeSmokeTestPipboyScreensaver()
{
    return smokeTestEnabled && smokeNativePipboyScreensaver;
}

const char* networkRuntimeSmokeTestMap()
{
    if (smokeRosterCompanions || smokeRosterDialogueProposer != 0) return "ShadyW.map";
    if (smokeScenario == SmokeScenario::TypedStairsIndependent
        || smokeScenario == SmokeScenario::TypedStairsCrossMap) {
        return "ChilDrn2.map";
    }
    if (smokeScenario == SmokeScenario::Quest || smokeScenario == SmokeScenario::Rest
        || smokeScenario == SmokeScenario::Recovery
        || isDialogueSmokeScenario()) {
        return "ShadyW.map";
    }
    if (smokeScenario == SmokeScenario::Elevation) {
        return "Vault13.map";
    }
    if (smokeScenario == SmokeScenario::MapTransition) {
        return "Brohd12.map";
    }
    if (smokeScenario == SmokeScenario::Stairs) {
        return "WatrShd.map";
    }
    return smokeScenario == SmokeScenario::ExitGrid ? "Vault13.map" : "V13Ent.map";
}

static bool runLiveWorldMapTravelSmoke(const SessionId sessionId)
{
    smokeWorldMapPeerCompleted = false;
    const int kStartX = smokeWorldMapQueue ? 1200 : smokeWorldMapTown ? 1072 : 1325;
    const int kStartY = smokeWorldMapQueue ? 1200 : smokeWorldMapTown ? 75 : 325;
    const int kFirstTargetX = kStartX + 3;
    const int kFinalTargetX = kStartX + 4;
    const int expectedMap = smokeWorldMapTown ? MAP_SHADYW
        : smokeWorldMapEncounter || smokeWorldMapQueue ? -1 : MAP_CITY1;
    PlayerId proposer = smokeWorldMapGuestController ? kGuestPlayerId : kHostPlayerId;
    PlayerId local = launchOptions.mode == NetworkLaunchMode::Host ? kHostPlayerId : kGuestPlayerId;
    WorldMapState fixture;
    worldmap_capture_state(fixture);
    fixture.x = kStartX;
    fixture.y = kStartY;
    if (!worldmap_apply_state(fixture)) {
        setStatus("MULTIPLAYER WORLD-MAP SMOKE FAILED: START POSITION");
        return false;
    }
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        game_global_vars[GVAR_VAULT_WATER] = 1;
        game_global_vars[GVAR_VATS_COUNTDOWN] = 0;
        game_global_vars[GVAR_COUNTDOWN_TO_DESTRUCTION] = 0;
    }

    bool proposed = false;
    bool accepted = false;
    bool firstRoute = false;
    bool changedRoute = false;
    bool landed = false;
    bool hostMoved = false;
    bool reconnectRequested = false;
    bool sawDisconnect = false;
    bool reconnectObserved = false;
    bool specialPrepared = false;
    bool specialTriggered = false;
    EventSequence disconnectedAt;
    auto arrivedAt = std::chrono::steady_clock::time_point {};
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(35);
    engineExecutionProbeBegin();
    while (std::chrono::steady_clock::now() < deadline) {
        networkRuntimeBackgroundProcess();
        sawDisconnect = sawDisconnect || lobby.state() == NetworkLobbyState::Disconnected;
        reconnectObserved = reconnectObserved
            || (sawDisconnect && lobby.state() == NetworkLobbyState::Ready);
        WorldMapState position;
        worldmap_capture_state(position);

        if (launchOptions.mode == NetworkLaunchMode::Join
            && (!smokeWorldMapGuestController || smokeWorldMapTakeover)
            && !reconnectRequested
            && networkWorldWorldMapTravelApproved()
            && ((smokeWorldMapEncounter || smokeWorldMapQueue)
                ? networkWorldSelectedWorldMapRoute().has_value()
                : position.x >= kFinalTargetX
                    && networkWorldSelectedWorldMapRoute() == std::make_pair(kFinalTargetX, kStartY))) {
            disconnectedAt = lobby.lastAppliedEvent();
            reconnectRequested = lobby.disconnectForReconnect();
            if (reconnectRequested) {
                nextReconnectAttempt = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            }
        }

        if (local == proposer && !proposed && networkWorldPhase() == SessionPhase::Exploration) {
            proposed = networkRuntimeRequestSharedModal(SharedModalKind::WorldMap, true);
        }
        if (local != proposer && !accepted
            && networkWorldPendingWorldMapProposer() == proposer) {
            accepted = networkRuntimeRequestSharedModal(SharedModalKind::WorldMap, true);
        }
        if (networkWorldWorldMapTravelApproved()) {
            if (local == proposer) {
                if (!firstRoute) {
                    firstRoute = networkRuntimeSubmitLocalWorldMapRoute(kFirstTargetX, kStartY);
                } else if (!changedRoute && position.x > kStartX
                    && !smokeWorldMapEncounter && !smokeWorldMapQueue) {
                    changedRoute = networkRuntimeSubmitLocalWorldMapRoute(kFinalTargetX, kStartY);
                } else if (!smokeWorldMapTakeover && !smokeWorldMapTown
                    && !smokeWorldMapEncounter && !smokeWorldMapQueue
                    && changedRoute && !landed && position.x >= kFinalTargetX
                    && (smokeWorldMapGuestController
                        || lobby.state() == NetworkLobbyState::Disconnected)) {
                    landed = networkRuntimeRequestSharedModal(SharedModalKind::WorldMap, false);
                }
            }
            if (smokeWorldMapTakeover
                && launchOptions.mode == NetworkLaunchMode::Host
                && !landed
                && lobby.state() == NetworkLobbyState::Disconnected
                && networkWorldLocalWorldMapController()
                && networkWorldWorldMapDeparted()
                && position.x >= kFinalTargetX) {
                landed = networkRuntimeRequestSharedModal(SharedModalKind::WorldMap, false);
            }
            if (smokeWorldMapTown
                && launchOptions.mode == NetworkLaunchMode::Host
                && !landed
                && position.x >= kFinalTargetX
                && networkWorldSelectedWorldMapRoute() == std::make_pair(kFinalTargetX, kStartY)
                && (smokeWorldMapGuestController
                    || lobby.state() == NetworkLobbyState::Disconnected)) {
                landed = networkWorldFinishWorldMapTravel(WorldMapArrivalKind::City);
            }
            if (launchOptions.mode == NetworkLaunchMode::Host
                && networkWorldSelectedWorldMapRoute().has_value()) {
                if ((smokeWorldMapEncounter || smokeWorldMapQueue)
                    && lobby.state() != NetworkLobbyState::Disconnected) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    continue;
                }
                if ((smokeWorldMapEncounter || smokeWorldMapQueue) && !specialPrepared) {
                    if (smokeWorldMapEncounter) {
                        auto route = networkWorldSelectedWorldMapRoute();
                        if (!route.has_value()
                            || !worldmap_authoritative_travel_begin(route->first, route->second)) {
                            break;
                        }
                        WorldMapTravelProgress progress;
                        worldmap_capture_travel_progress(progress);
                        progress.miles = progress.dayLength - 1;
                        progress.timeAdder = 0;
                        if (!worldmap_apply_travel_progress(progress)) break;
                        int encounterSeed = 0;
                        for (int seed = 1; seed <= 1024; seed++) {
                            roll_set_seed(seed);
                            int chance = roll_random(1, 6) + roll_random(1, 6) + roll_random(1, 6);
                            if (chance < 9) { encounterSeed = seed; break; }
                        }
                        if (encounterSeed == 0) break;
                        roll_set_seed(encounterSeed);
                    }
                    if (smokeWorldMapQueue) {
                        auto* withdrawal = static_cast<WithdrawalEvent*>(mem_malloc(sizeof(WithdrawalEvent)));
                        if (withdrawal == nullptr) break;
                        *withdrawal = WithdrawalEvent { 0, 0, PERK_BUFFOUT_ADDICTION };
                        if (queue_add(1, obj_dude, withdrawal, EVENT_TYPE_WITHDRAWAL) == -1) {
                            mem_free(withdrawal);
                            break;
                        }
                    }
                    specialPrepared = true;
                }
                WorldMapTravelStepResult step = networkWorldAdvanceWorldMapTravel();
                hostMoved = hostMoved || step.x > kStartX;
                if ((smokeWorldMapEncounter && step.status == WorldMapTravelStepStatus::Encounter)
                    || (smokeWorldMapQueue && step.status == WorldMapTravelStepStatus::QueueInterrupted)) {
                    specialTriggered = true;
                    landed = networkWorldFinishWorldMapTravel(
                        smokeWorldMapEncounter ? WorldMapArrivalKind::Encounter
                                               : WorldMapArrivalKind::Interrupted,
                        step.specialEncounter);
                    if (!landed) break;
                    continue;
                }
                if (step.status != WorldMapTravelStepStatus::Moving
                    && step.status != WorldMapTravelStepStatus::Arrived) {
                    std::fprintf(stderr, "World-map smoke step stopped with status=%d at %d,%d.\n",
                        static_cast<int>(step.status), step.x, step.y);
                    break;
                }
            }
        }

        if (networkWorldPhase() == SessionPhase::Exploration
            && (expectedMap < 0
                ? map_data.field_34 != MAP_V13ENT && map_data.field_34 >= 0
                : map_data.field_34 == expectedMap)
            && (smokeWorldMapEncounter || smokeWorldMapQueue
                ? position.x > kStartX && position.y == kStartY
                : position.x == kFinalTargetX && position.y == kStartY)) {
            if (launchOptions.mode == NetworkLaunchMode::Join
                && ((smokeWorldMapGuestController && !smokeWorldMapTakeover)
                    || smokeWorldMapEncounter || smokeWorldMapQueue)
                && !reconnectRequested) {
                disconnectedAt = lobby.lastAppliedEvent();
                reconnectRequested = lobby.disconnectForReconnect();
                if (reconnectRequested) {
                    nextReconnectAttempt = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
                }
            }
            if (arrivedAt.time_since_epoch().count() == 0) {
                arrivedAt = std::chrono::steady_clock::now();
            }
            if (reconnectObserved
                && (launchOptions.mode != NetworkLaunchMode::Host || smokeWorldMapPeerCompleted)
                && (launchOptions.mode == NetworkLaunchMode::Host
                    || lobby.state() == NetworkLobbyState::Ready)
                && std::chrono::steady_clock::now() - arrivedAt >= std::chrono::milliseconds(
                    launchOptions.mode == NetworkLaunchMode::Host ? 2000 : 3000)) {
                break;
            }
        }
        if (networkRuntimeFailed()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    EngineExecutionProbeCounts counts = engineExecutionProbeEnd();
    WorldSnapshot snapshot;
    SnapshotDigestResult digest;
    WorldMapState finalPosition;
    worldmap_capture_state(finalPosition);
    bool passed = networkWorldPhase() == SessionPhase::Exploration
        && (expectedMap < 0
            ? map_data.field_34 != MAP_V13ENT && map_data.field_34 >= 0
            : map_data.field_34 == expectedMap)
        && (smokeWorldMapEncounter || smokeWorldMapQueue
            ? finalPosition.x > kStartX && finalPosition.y == kStartY
            : finalPosition.x == kFinalTargetX && finalPosition.y == kStartY)
        && arrivedAt.time_since_epoch().count() != 0
        && reconnectObserved
        && (launchOptions.mode == NetworkLaunchMode::Host
            || lobby.state() == NetworkLobbyState::Ready)
        && (local != proposer
            || (proposed && firstRoute
                && ((smokeWorldMapEncounter || smokeWorldMapQueue) ? true : changedRoute)
                && ((smokeWorldMapEncounter || smokeWorldMapQueue)
                    ? (launchOptions.mode == NetworkLaunchMode::Host && specialTriggered && landed)
                    : smokeWorldMapTakeover ? reconnectRequested
                    : smokeWorldMapTown && launchOptions.mode == NetworkLaunchMode::Join
                        ? reconnectRequested
                        : landed)))
        && (local == proposer || accepted)
        && (!smokeWorldMapTakeover || launchOptions.mode != NetworkLaunchMode::Host || landed)
        && (launchOptions.mode != NetworkLaunchMode::Join
            || !reconnectRequested
            || !(!smokeWorldMapGuestController || smokeWorldMapTakeover)
            || lobby.lastAppliedEvent().value > disconnectedAt.value)
        && (launchOptions.mode != NetworkLaunchMode::Host || hostMoved)
        && (launchOptions.mode != NetworkLaunchMode::Join
            || (counts.scriptProcedures == 0 && counts.combatAttacks == 0 && counts.randomDraws == 0))
        && networkWorldCaptureAuthoritativeState(
            launchOptions.mode == NetworkLaunchMode::Host
                ? lobby.latestAuthoritativeEvent()
                : lobby.lastAppliedEvent(), snapshot)
        && (digest = computeSnapshotDigest(snapshot));
    if (!passed) {
        std::fprintf(stderr,
            "World-map smoke state role=%s proposed=%d accepted=%d route=%d changed=%d landed=%d moved=%d phase=%d map=%d pos=%d,%d rules=%u/%u/%u.\n",
            launchOptions.mode == NetworkLaunchMode::Host ? "host" : "guest",
            proposed, accepted, firstRoute, changedRoute, landed, hostMoved,
            static_cast<int>(networkWorldPhase()), map_data.field_34,
            finalPosition.x, finalPosition.y,
            counts.scriptProcedures, counts.combatAttacks, counts.randomDraws);
        setStatus("MULTIPLAYER WORLD-MAP SMOKE FAILED: LIVE TRAVEL");
        return false;
    }
    // Native arrival and the guest's existing stability/authority checks must
    // succeed before either side announces completion. Keep polling until the
    // guest explicitly receives the host proof, instead of racing shutdown.
    std::fprintf(stderr, "WORLD_MAP_NATIVE_ARRIVAL_PROOF role=%s event=%llu map=%d digest=%llu\n",
        launchOptions.mode == NetworkLaunchMode::Host ? "host" : "guest",
        static_cast<unsigned long long>(snapshot.lastIncludedEvent.value), map_data.field_34,
        static_cast<unsigned long long>(digest.digest.overall));
    std::fflush(stderr);
    smokeWorldMapPeerCompleted = false;
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (!lobby.sendChatMessage(host ? "World-map smoke host completion confirmed"
                                   : "World-map smoke native arrival complete")) {
        setStatus("MULTIPLAYER WORLD-MAP SMOKE FAILED: COMPLETION SEND");
        return false;
    }
    const auto completionDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!smokeWorldMapPeerCompleted && std::chrono::steady_clock::now() < completionDeadline) {
        networkRuntimeBackgroundProcess();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!smokeWorldMapPeerCompleted
        || (!host && !lobby.sendChatMessage("World-map smoke host completion received"))) {
        setStatus("MULTIPLAYER WORLD-MAP SMOKE FAILED: COMPLETION ACKNOWLEDGEMENT");
        return false;
    }
    std::fprintf(stderr, "WORLD_MAP_COMPLETION_HANDSHAKE_PASS role=%s native_proof=1 host_marker_received=1\n",
        host ? "host" : "guest");
    std::fprintf(stdout,
        "MULTIPLAYER_SMOKE_TEST_PASS role=%s session=%llu command=%s map=%d world=%d,%d digest=%llu scripts=%u attacks=%u rng=%u\n",
        launchOptions.mode == NetworkLaunchMode::Host ? "host" : "guest",
        static_cast<unsigned long long>(sessionId.value),
        smokeScenarioName(), map_data.field_34,
        finalPosition.x, finalPosition.y,
        static_cast<unsigned long long>(digest.digest.overall),
        counts.scriptProcedures, counts.combatAttacks, counts.randomDraws);
    std::fprintf(stdout,
        "WORLD_MAP_DIGEST role=%s event=%llu phase=%u clock=%d session=%llu actors=%llu critters=%llu doors=%llu scenery=%llu items=%llu globals=%llu mapvars=%llu queue=%llu worldmap=%llu\n",
        launchOptions.mode == NetworkLaunchMode::Host ? "host" : "guest",
        static_cast<unsigned long long>(snapshot.lastIncludedEvent.value),
        snapshot.phaseRevision, snapshot.gameTime,
        static_cast<unsigned long long>(digest.digest.session),
        static_cast<unsigned long long>(digest.digest.actors),
        static_cast<unsigned long long>(digest.digest.critters),
        static_cast<unsigned long long>(digest.digest.doors),
        static_cast<unsigned long long>(digest.digest.scenery),
        static_cast<unsigned long long>(digest.digest.items),
        static_cast<unsigned long long>(digest.digest.globals),
        static_cast<unsigned long long>(digest.digest.mapVariables),
        static_cast<unsigned long long>(digest.digest.timedEvents),
        static_cast<unsigned long long>(digest.digest.worldMap));
    std::fflush(stdout);
    return true;
}

static bool runLiveInventoryActionsSmoke()
{
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    Object* actor = localPlayerActor();
    auto weaponId = networkWorldFindEntity(inven_right_hand(actor));
    if (!weaponId.has_value()) return false;
    auto waitFor = [&](auto predicate) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (std::chrono::steady_clock::now() < deadline) {
            networkRuntimeBackgroundProcess();
            if (predicate()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    auto weapon = [&]() { return networkWorldFindObject(*weaponId); };
    auto equipped = [&]() { return weapon() != nullptr && inven_right_hand(actor) == weapon(); };
    auto rounds = [&]() {
        int total = 0;
        for (int index = 0; index < actor->data.inventory.length; ++index) {
            const auto& entry = actor->data.inventory.items[index];
            if (item_get_type(entry.item) == ITEM_TYPE_WEAPON) total += item_w_curr_ammo(entry.item) * entry.quantity;
            if (item_get_type(entry.item) == ITEM_TYPE_AMMO) total += item_w_curr_ammo(entry.item)
                + item_w_max_ammo(entry.item) * (entry.quantity - 1);
        }
        return total;
    };
    if (host && !networkWorldRunPlayerRulesSmokeTest()) return false;
    auto* localState = localPlayerState();
    if (localState == nullptr) return false;
    for (bool enabled : { true, false }) {
        networkRuntimeHandleLocalSkillUse(actor, SKILL_SNEAK);
        if (!waitFor([&]() { return ((localState->build.prototypeFlags & (1 << PC_FLAG_SNEAKING)) != 0) == enabled; })) return false;
    }
    std::fprintf(stderr, "SNEAK_ACTION_SMOKE_PASS role=%s authority=host\n", host ? "host" : "guest");
    int initialRounds = rounds();
    for (int stage = 0; stage < 4; ++stage) {
        Object* ammo = nullptr;
        if (stage == 3) {
            for (int index = 0; index < actor->data.inventory.length; ++index) {
                Object* candidate = actor->data.inventory.items[index].item;
                if (item_get_type(candidate) == ITEM_TYPE_AMMO && item_w_can_reload(weapon(), candidate)) {
                    ammo = candidate;
                    break;
                }
            }
            if (ammo == nullptr) return false;
        }
        networkRuntimeHandleInventoryAction(weapon(), stage % 2 == 0
            ? InventoryAction::Unload : InventoryAction::Reload, ammo);
        if (!waitFor([&]() { return equipped() && (stage % 2 == 0
                ? item_w_curr_ammo(weapon()) == 0 : item_w_curr_ammo(weapon()) == item_w_max_ammo(weapon())); })
            || rounds() != initialRounds) {
            std::fprintf(stderr, "INVENTORY_ACTION_SMOKE_FAIL stage=%d role=%s rounds=%d expected=%d\n",
                stage, host ? "host" : "guest", rounds(), initialRounds);
            return false;
        }
    }
    Object* drug = inven_pid_is_carried_ptr(actor, PROTO_ID_STIMPACK);
    if (drug == nullptr) return false;
    int initialDrugs = item_count(actor, drug);
    networkRuntimeHandleInventoryAction(drug, InventoryAction::Use);
    if (!waitFor([&]() {
            Object* remaining = inven_pid_is_carried_ptr(actor, PROTO_ID_STIMPACK);
            return remaining != nullptr && item_count(actor, remaining) == initialDrugs - 1;
        })) return false;
    // The host must observe all guest commands before starting combat. Guest
    // presentation never reloads/unloads objects itself.
    if (host && !waitFor([&]() { return smokePeerInventoryActions == 5; })) return false;
    std::fprintf(stderr, "INVENTORY_ACTION_SMOKE_PASS role=%s rounds=%d equipped=1\n", host ? "host" : "guest", initialRounds);
    return true;
}

static bool runNativeSnapshotCapacitySmoke()
{
    bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (!host) {
        bool ready = false;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
        while (std::chrono::steady_clock::now() < deadline) {
            get_input();
            networkRuntimeBackgroundProcess();
            WorldSnapshot native;
            if (!ready && lobby.state() == NetworkLobbyState::Ready
                && networkWorldCaptureSnapshot(lobby.lastAppliedEvent(), native)) {
                ready = true;
                std::fprintf(stdout, "NATIVE_SNAPSHOT_CAPACITY_PEER_READY native_capture=1\n");
                std::fflush(stdout);
            }
            if (ready && (lobby.state() == NetworkLobbyState::Disconnected
                    || (lobby.state() == NetworkLobbyState::Failed
                        && lobby.error() == NetworkLobbyError::ProtocolError))) {
                std::fprintf(stdout, "NATIVE_SNAPSHOT_CAPACITY_PEER_STOPPED_PASS disconnected=%d failed=%d\n",
                    lobby.state() == NetworkLobbyState::Disconnected, lobby.state() == NetworkLobbyState::Failed);
                std::fflush(stdout);
                return true;
            }
            if (networkRuntimeFailed()) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        return false;
    }
    WorldSnapshot before;
    if (!captureRuntimeCheckpoint(lobby.latestAuthoritativeEvent(), before)
        || !SaveMultiplayerGameSlot(1)) return false;
    std::fprintf(stdout, "NATIVE_SNAPSHOT_CAPACITY_BASELINE_SAVE_READY slot=2\n");
    std::fflush(stdout);
    // The driver hashes the completed save before allowing the failure test.
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!std::filesystem::exists("native-capacity-save-checked")
        && std::chrono::steady_clock::now() < deadline) {
        get_input();
        networkRuntimeBackgroundProcess();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (!std::filesystem::exists("native-capacity-save-checked")) return false;
    Object* actor = networkWorldPlayerActor(kHostPlayerId);
    if (actor == nullptr) return false;
    int fid = actor->fid, frame = actor->frame, x = actor->x, y = actor->y;
    bool animation = register_begin(ANIMATION_REQUEST_RESERVED) == 0
        && register_object_animate(actor, ANIM_WALK, 0) == 0 && register_end() == 0
        && anim_busy(actor) == -1;
    WorldSnapshot busy;
    bool busyRetry = animation && !captureRuntimeCheckpoint(lobby.latestAuthoritativeEvent(), busy)
        && !networkRuntimeFailed() && lobby.state() == NetworkLobbyState::Ready
        && networkWorldLastSnapshotCaptureDiagnostic().failure == SnapshotCaptureFailure::BusyObject;
    register_clear(actor);
    obj_change_fid(actor, fid, nullptr);
    obj_set_frame(actor, frame, nullptr);
    obj_offset(actor, x - actor->x, y - actor->y, nullptr);
    WorldSnapshot idle;
    busyRetry = busyRetry && captureRuntimeCheckpoint(lobby.latestAuthoritativeEvent(), idle);
    if (!busyRetry) return false;
    int originalHp = critter_get_hits(actor), originalPoison = actor->data.critter.poison;
    actor->data.critter.poison = 10;
    if (queue_add(0, actor, nullptr, EVENT_TYPE_POISON) != 0) return false;
    queue_process();
    bool timerControl = critter_get_hits(actor) == originalHp - 1 && actor->data.critter.poison == 8;
    queue_remove_this(actor, EVENT_TYPE_POISON);
    critter_adjust_hits(actor, originalHp - critter_get_hits(actor));
    actor->data.critter.poison = 10;
    if (!timerControl || queue_add(0, actor, nullptr, EVENT_TYPE_POISON) != 0) return false;
    Object* npc = nullptr;
    int scriptedSid = -1;
    for (Object* object = obj_find_first(); object != nullptr; object = obj_find_next()) {
        if (scriptedSid == -1 && object->sid >= 0) scriptedSid = object->sid;
        if (npc == nullptr && FID_TYPE(object->fid) == OBJ_TYPE_CRITTER
            && !networkWorldCombatOwner(object).has_value()) npc = object;
    }
    bool npcAnimation = npc != nullptr && register_begin(ANIMATION_REQUEST_RESERVED) == 0
        && register_object_animate(npc, ANIM_WALK, 0) == 0 && register_end() == 0
        && anim_busy(npc) == -1;
    if (!npcAnimation || scriptedSid == -1
        || !captureRuntimeCheckpoint(lobby.latestAuthoritativeEvent(), idle)) return false;
    auto beforeDigest = computeSnapshotDigest(idle);
    int frozenTime = game_time(), frozenHp = critter_get_hits(actor), frozenPoison = actor->data.critter.poison;
    auto boundary = lobby.latestAuthoritativeEvent();
    auto hostSequence = nextHostCommandSequence;
    bool rejected = networkWorldRunVariableCapacitySmoke(captureRuntimeCheckpoint);
    bool failed = rejected && snapshotCapacityFailed() && networkRuntimeFailed()
        && !networkRuntimeConnected();
    std::string status = runtimeStatus;
    bool blocked = !submitHostCommand(FaceCommand { (actor->rotation + 1) % ROTATION_COUNT })
        && nextHostCommandSequence == hostSequence && lobby.latestAuthoritativeEvent() == boundary;
    engineExecutionProbeBegin();
    exec_script_proc(scriptedSid, SCRIPT_PROC_USE);
    bool aiStopped = combat_ai(npc, actor) == nullptr;
    bool attackStopped = combat_attack(actor, networkWorldPlayerActor(kGuestPlayerId),
        HIT_MODE_PUNCH, HIT_LOCATION_TORSO) == -1;
    auto frozenUntil = std::chrono::steady_clock::now() + std::chrono::milliseconds(750);
    while (std::chrono::steady_clock::now() < frozenUntil) {
        queue_process();
        process_bk();
        networkRuntimeBackgroundProcess();
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    auto counts = engineExecutionProbeEnd();
    bool restStopped = networkWorldRunStoppedRestSmoke();
    bool simulationFrozen = restStopped && aiStopped && attackStopped && game_time() == frozenTime
        && critter_get_hits(actor) == frozenHp && actor->data.critter.poison == frozenPoison
        && queue_find(actor, EVENT_TYPE_POISON) && counts.scriptProcedures == 0
        && counts.combatAttacks == 0 && counts.randomDraws == 0;
    bool stableStatus = runtimeStatus == status && status.find("EXCEEDS CAPACITY") != std::string::npos;
    WorldSnapshot stopped;
    auto stoppedDigest = networkWorldCaptureSnapshot(boundary, stopped)
        ? computeSnapshotDigest(stopped) : SnapshotDigestResult { SnapshotError::InvalidMap, {} };
    bool unchangedBeforeSave = stoppedDigest && beforeDigest && stoppedDigest.digest == beforeDigest.digest;
    bool saveRefused = !SaveMultiplayerGameSlot(1);
    WorldSnapshot after;
    auto afterDigest = networkWorldCaptureSnapshot(boundary, after)
        ? computeSnapshotDigest(after) : SnapshotDigestResult { SnapshotError::InvalidMap, {} };
    bool unchanged = unchangedBeforeSave && afterDigest && afterDigest.digest == beforeDigest.digest;
    if (!unchanged) {
        std::fprintf(stderr, "NATIVE_SNAPSHOT_CAPACITY_WORLD_CHANGED before_save=%d post_save_section=%d before=%llu stopped=%llu after=%llu.\n",
            unchangedBeforeSave, static_cast<int>(firstDivergentSection(beforeDigest.digest, afterDigest.digest)),
            static_cast<unsigned long long>(beforeDigest.digest.overall),
            static_cast<unsigned long long>(stoppedDigest.digest.overall),
            static_cast<unsigned long long>(afterDigest.digest.overall));
    }
    int capacityError = static_cast<int>(lobby.error());
    register_clear(npc);
    queue_remove_this(actor, EVENT_TYPE_POISON);
    actor->data.critter.poison = originalPoison;
    bool passed = failed && blocked && stableStatus && saveRefused && unchanged && simulationFrozen;
    networkRuntimeStop();
    bool loadAllowed = passed && networkRuntimeSaveAllowed() && !networkRuntimeSimulationStopped()
        && LoadMultiplayerGameSlot(1) && obj_dude != nullptr;
    bool timerThawed = false;
    if (loadAllowed) {
        int hp = critter_get_hits(obj_dude), poison = obj_dude->data.critter.poison;
        obj_dude->data.critter.poison = 10;
        if (queue_add(0, obj_dude, nullptr, EVENT_TYPE_POISON) == 0) {
            queue_process();
            timerThawed = critter_get_hits(obj_dude) == hp - 1 && obj_dude->data.critter.poison == 8;
        }
        queue_remove_this(obj_dude, EVENT_TYPE_POISON);
        critter_adjust_hits(obj_dude, hp - critter_get_hits(obj_dude));
        obj_dude->data.critter.poison = poison;
    }
    passed = passed && loadAllowed && timerThawed;
    std::fprintf(stdout, "NATIVE_SNAPSHOT_CAPACITY_%s capacity_error=%d busy_retry=%d gameplay_blocked=%d status_stable=%d save_refused=%d world_unchanged=%d timer_control=%d simulation_frozen=%d pending_animation=%d load_allowed=%d timer_thawed=%d rest_stopped=%d\n",
        passed ? "PASS" : "FAIL", capacityError, busyRetry, blocked, stableStatus, saveRefused, unchanged,
        timerControl, simulationFrozen, npcAnimation, loadAllowed, timerThawed, restStopped);
    std::fflush(stdout);
    return passed;
}

static bool runNativeWorldDiscoverySmoke()
{
    bool host = launchOptions.mode == NetworkLaunchMode::Host;
    std::optional<WorldDiscoverySmokeFixture> original;
    if (host) {
        original = networkWorldPrepareWorldDiscoverySmokeTest();
        WorldSnapshot state;
        if (!original.has_value()
            || !networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), state)
            || !lobby.sendAuthoritativeState(state)) return false;
    }
    bool firstApplied = false;
    bool reconnectRequested = false;
    bool sawDisconnect = false;
    bool recovered = false;
    bool secondFacing = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
    engineExecutionProbeBegin();
    while (std::chrono::steady_clock::now() < deadline && !networkRuntimeFailed()) {
        networkRuntimeBackgroundProcess();
        sawDisconnect |= lobby.state() == NetworkLobbyState::Disconnected;
        auto fixture = networkWorldVerifyWorldDiscoverySmokeTest();
        if (!host && !firstApplied && fixture.has_value()) {
            original = fixture;
            firstApplied = networkRuntimeSubmitLocalFacing(1);
            if (!firstApplied) break;
            std::fprintf(stderr,
                "NATIVE_WORLD_DISCOVERY_APPLIED role=guest items=2 resources=3 npc=1 scenery=1 timer_owner=%u timer_time=%d.\n",
                fixture->npcId.value, fixture->timerTime);
        }
        if (!host && firstApplied && !reconnectRequested && lobby.lastAppliedEvent().value >= 1) {
            if (!networkWorldEraseWorldDiscoverySmokeTest() || !lobby.disconnectForReconnect()) break;
            reconnectRequested = true;
            std::fprintf(stderr, "NATIVE_WORLD_DISCOVERY_ERASED_BEFORE_RECONNECT role=guest nested_ids_removed=1 timer_removed=1.\n");
        }
        if (!host && reconnectRequested && fixture.has_value()
            && lobby.state() == NetworkLobbyState::Ready && !lobby.recoveryInProgress()
            && !secondFacing) {
            recovered = original.has_value() && fixture->groundId == original->groundId
                && fixture->childId == original->childId && fixture->npcId == original->npcId
                && fixture->sceneryId == original->sceneryId && fixture->timerTime == original->timerTime;
            if (!recovered || !networkRuntimeSubmitLocalFacing(2)) break;
            secondFacing = true;
            std::fprintf(stderr, "NATIVE_WORLD_DISCOVERY_RECONSTRUCTED role=guest stable_ids=1 resources=3 timer_exact=1.\n");
        }
        if (host && sawDisconnect && lobby.state() == NetworkLobbyState::Ready
            && networkWorldPlayerActor(kGuestPlayerId)->rotation == 2
            && lobby.acknowledgedEvent(kGuestPlayerId).value >= lobby.latestAuthoritativeEvent().value
            && networkWorldPhase() != SessionPhase::Ending) {
            recovered = fixture.has_value() && original.has_value()
                && fixture->timerTime == original->timerTime;
            if (!recovered) break;
            networkRuntimeEndHostSession();
        }
        if (networkWorldPhase() == SessionPhase::Ending && recovered
            && (host ? lobby.acknowledgedEndingPhaseRevision() == networkWorldPhaseRevision()
                     : secondFacing)) {
            WorldSnapshot state;
            if (!networkWorldCaptureAuthoritativeState(host ? lobby.latestAuthoritativeEvent()
                    : lobby.lastAppliedEvent(), state)) break;
            auto digest = computeSnapshotDigest(state);
            auto finalFixture = networkWorldVerifyWorldDiscoverySmokeTest();
            if (!digest || !finalFixture.has_value() || !original.has_value()
                || finalFixture->timerTime != original->timerTime) break;
            EngineExecutionProbeCounts counts = engineExecutionProbeEnd();
            if (!host && (counts.scriptProcedures != 0 || counts.combatAttacks != 0 || counts.randomDraws != 0)) return false;
            std::fprintf(stdout,
                "NATIVE_WORLD_DISCOVERY_TLS_PASS role=%s reconnect=1 native_apply=1 resources=3 timer_exact=1 digest=%llu scripts=%u attacks=%u rng=%u\n",
                host ? "host" : "guest", static_cast<unsigned long long>(digest.digest.overall),
                counts.scriptProcedures, counts.combatAttacks, counts.randomDraws);
            std::fflush(stdout);
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    engineExecutionProbeEnd();
    std::fprintf(stderr, "NATIVE_WORLD_DISCOVERY_TLS_FAIL role=%s first=%d reconnect=%d disconnected=%d recovered=%d phase=%d event=%llu\n",
        host ? "host" : "guest", firstApplied, reconnectRequested, sawDisconnect, recovered,
        static_cast<int>(networkWorldPhase()), static_cast<unsigned long long>(lobby.lastAppliedEvent().value));
    return false;
}

static bool runNativeContainerLootSmoke()
{
    bool host = launchOptions.mode == NetworkLaunchMode::Host;
    PlayerId looterId = smokeNativeContainerLootHost ? kHostPlayerId : kGuestPlayerId;
    std::optional<EntityId> target;
    if (host) {
        target = networkWorldPrepareGroundContainerLootSmokeTest(looterId);
        WorldSnapshot fixture;
        bool captured = target.has_value() && networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), fixture);
        bool sent = captured && lobby.sendAuthoritativeState(fixture);
        if (!sent) {
            std::vector<std::uint8_t> diagnosticPayload;
            std::fprintf(stderr, "NATIVE_CONTAINER_FIXTURE_FAILED target=%u captured=%d error=%d\n", target.has_value() ? target->value : 0, captured,
                captured ? static_cast<int>(encodeSnapshot(fixture, diagnosticPayload)) : -1);
            return false;
        }
    } else {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
        while (std::chrono::steady_clock::now() < deadline && !target.has_value()) {
            networkRuntimeBackgroundProcess();
            target = networkWorldPrepareGroundContainerLootSmokeTest(looterId);
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!target.has_value()) return false;
    }
    Object* looter = networkWorldPlayerActor(looterId);
    Object* container = networkWorldFindObject(*target);
    Object* ammo = inven_pid_is_carried_ptr(container, 30);
    if (ammo == nullptr) {
        std::fprintf(stderr, "NATIVE_CONTAINER_AMMO_MISSING target=%u entries=%d\n", target->value, container->data.inventory.length);
        for (int i = 0; i < container->data.inventory.length; ++i)
            std::fprintf(stderr, "NATIVE_CONTAINER_CONTENT pid=%d quantity=%d\n", container->data.inventory.items[i].item->pid, container->data.inventory.items[i].quantity);
        return false;
    }
    int expected = item_count(container, ammo);
    auto countPid = [](Object* owner, int pid) {
        int total = 0;
        for (int index = 0; index < owner->data.inventory.length; ++index) {
            const auto& entry = owner->data.inventory.items[index];
            if (entry.item->pid == pid) total += entry.quantity;
        }
        return total;
    };
    int before = countPid(looter, 30);
    int beforeKnives = countPid(looter, 4);
    int expectedKnives = countPid(container, 4);
    if (host == smokeNativeContainerLootHost && !networkRuntimeHandleLocalPickup(container)) return false;
    std::fprintf(stderr, "NATIVE_CONTAINER_LOOT_READY role=%s target=%u ammo_before=%d expected=%d\n",
        host ? "host" : "guest", target->value, before, expected);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    bool transferred = false;
    while (std::chrono::steady_clock::now() < deadline) {
        networkRuntimeBackgroundProcess();
        get_input();
        scripts_check_state();
        renderPresent();
        Object* remainingAmmo = inven_pid_is_carried_ptr(container, 30);
        transferred = remainingAmmo == nullptr && countPid(looter, 30) == before + expected
            && countPid(looter, 4) == beforeKnives + expectedKnives
            && container->data.inventory.length == 0 && container->owner == nullptr;
        if (transferred && !inven_loot_window_is_active()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::fprintf(stderr, "NATIVE_CONTAINER_LOOT_%s role=%s looter=%s ammo=%d added=%d knives=%d knife_added=%d container_empty=%d container_ground=%d\n",
        transferred ? "PASS" : "FAIL", host ? "host" : "guest", smokeNativeContainerLootHost ? "host" : "guest",
        countPid(looter, 30), expected, countPid(looter, 4), expectedKnives,
        container->data.inventory.length == 0, container->owner == nullptr);
    if (host && transferred) {
        // Let the native guest window close before moving its actor into the
        // following combat fixture.
        auto settle = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (std::chrono::steady_clock::now() < settle) {
            networkRuntimeBackgroundProcess();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    return transferred;
}

static bool runNativeMapScreenSmoke()
{
    bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (host) {
        WorldSnapshot state;
        if (!networkWorldPrepareAutomapSmoke()
            || !networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), state)
            || !lobby.sendAuthoritativeState(state)) return false;
    }
    auto wait = [&](auto ready) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(40);
        while (std::chrono::steady_clock::now() < deadline) {
            networkRuntimeBackgroundProcess();
            if (ready()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    auto sensor = [&]() { return inven_pid_is_carried_ptr(localPlayerActor(), PROTO_ID_MOTION_SENSOR); };
    if (!wait([&] { return localPlayerActor() != nullptr && sensor() != nullptr && item_m_curr_charges(sensor()) == 2; })) return false;
    smokeNativeAutomapDefeatArmed = smokeNativeAutomapDefeat.has_value();
    for (int stage = 1; stage <= 3; ++stage) {
        std::fprintf(stdout, "NATIVE_AUTOMAP_READY role=%s stage=%d elevation=%d\n", host ? "host" : "guest", stage, localPlayerActor()->elevation);
        std::fflush(stdout);
        if (smokeNativePipboyDefeat) pipboy(PIPBOY_OPEN_INTENT_UNSPECIFIED);
        else automap(true, false);
        if (smokeNativeAutomapDefeat.has_value()) {
            if (game_user_wants_to_quit != 2 || !networkWorldPartyDefeated()
                || (host && (!smokeNativeAutomapDefeatTriggered
                    || (!smokeNativeDefeatHazard.empty() && !smokeNativeDefeatHazardPassed)))) return false;
            if (host) networkRuntimeEndHostSession();
            if (!wait([&] { return networkWorldPhase() == SessionPhase::Ending; })) return false;
            if (smokeNativePipboyDefeat && (pipboy_is_open() || pipboy_screensaver_is_active())) return false;
            const char* command = smokeNativePipboyDefeat
                ? (smokeNativePipboyScreensaver ? "pipboy_screensaver_defeat" : "pipboy_defeat") : "automap_defeat";
            std::fprintf(stdout, "MULTIPLAYER_SMOKE_TEST_PASS role=%s command=%s victim=%s native_window_unwound=1 ending=1\n",
                host ? "host" : "guest", command, *smokeNativeAutomapDefeat == kHostPlayerId ? "host" : "guest");
            std::fflush(stdout);
            return true;
        }
        if (!wait([&] { return sensor() != nullptr && item_m_curr_charges(sensor()) == std::max(0, 2 - stage); })) return false;
        std::fprintf(stdout, "NATIVE_AUTOMAP_STAGE_PASS role=%s stage=%d charges=%d\n", host ? "host" : "guest", stage, item_m_curr_charges(sensor()));
        std::fflush(stdout);
    }
    auto chargesIntact = [&] {
        for (PlayerId id : { kHostPlayerId, kGuestPlayerId }) {
            Object* actor = networkWorldPlayerActor(id);
            Object* item = actor != nullptr ? inven_pid_is_carried_ptr(actor, PROTO_ID_MOTION_SENSOR) : nullptr;
            if (item == nullptr || item_m_curr_charges(item) != 0 || inven_right_hand(actor) != item) return false;
        }
        return true;
    };
    if (!wait(chargesIntact) || (host && !SaveMultiplayerRecoveryGame())) return false;
    if (!host) {
        if (!lobby.disconnectForReconnect()) return false;
        nextReconnectAttempt = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        if (!wait([&] { return lobby.state() == NetworkLobbyState::Ready && replicaWorldReady
            && !lobby.recoveryInProgress() && chargesIntact(); })) return false;
    } else {
        bool sawDisconnect = false;
        if (!wait([&] {
            sawDisconnect = sawDisconnect || lobby.state() == NetworkLobbyState::Disconnected;
            return sawDisconnect && lobby.state() == NetworkLobbyState::Ready && !lobby.recoveryInProgress()
                && chargesIntact() && lobby.acknowledgedEvent(kGuestPlayerId).value >= lobby.latestAuthoritativeEvent().value;
        })) return false;
    }
    auto settle = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < settle) { networkRuntimeBackgroundProcess();
        std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    std::fprintf(stdout, "MULTIPLAYER_SMOKE_TEST_PASS role=%s command=automap repeated_input=1 empty=1 checkpoint=1 reconnect=1\n", host ? "host" : "guest");
    std::fflush(stdout);
    return true;
}

static bool runNativeExplosiveTimerSmoke()
{
    bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (host) {
        WorldSnapshot state;
        if (!networkWorldPrepareExplosiveTimerSmoke()
            || !networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), state)
            || !lobby.sendAuthoritativeState(state)) return false;
    }
    auto wait = [&](auto ready) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(40);
        while (std::chrono::steady_clock::now() < deadline) {
            networkRuntimeBackgroundProcess();
            if (ready()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    auto unarmed = [&]() -> Object* {
        Object* actor = localPlayerActor();
        if (actor == nullptr) return nullptr;
        for (int i = 0; i < actor->data.inventory.length; ++i) {
            auto entry = actor->data.inventory.items[i];
            if (entry.item->pid == PROTO_ID_DYNAMITE_I) return entry.item;
        }
        return nullptr;
    };
    if (!wait([&] { return unarmed() != nullptr && item_count(localPlayerActor(), unarmed()) == 2; })) return false;
    for (const char* stage : { "cancel", "arm" }) {
        std::fprintf(stdout, "NATIVE_EXPLOSIVE_TIMER_READY role=%s stage=%s\n", host ? "host" : "guest", stage);
        std::fflush(stdout);
        if (!networkRuntimeHandleInventoryAction(unarmed(), InventoryAction::Use)) return false;
        if (smokeNativeTimerDefeat.has_value()) {
            if (game_user_wants_to_quit != 2 || inven_quantity_window_is_active()
                || !networkWorldPartyDefeated() || unarmed() == nullptr
                || item_count(localPlayerActor(), unarmed()) != 2
                || (host && !smokeNativeTimerDefeatTriggered)) return false;
            for (PlayerId id : { kHostPlayerId, kGuestPlayerId }) {
                Object* actor = networkWorldPlayerActor(id);
                if (inven_pid_is_carried_ptr(actor, PROTO_ID_DYNAMITE_II) != nullptr) return false;
            }
            if (host) networkRuntimeEndHostSession();
            if (networkWorldPhase() != SessionPhase::Ending) return false;
            std::fprintf(stdout, "MULTIPLAYER_SMOKE_TEST_PASS role=%s command=timer_defeat victim=%s native_window_unwound=1 bombs_unarmed=1 ending=1\n",
                host ? "host" : "guest", *smokeNativeTimerDefeat == kHostPlayerId ? "host" : "guest");
            std::fflush(stdout);
            return true;
        }
        if (std::strcmp(stage, "cancel") == 0) {
            if (unarmed() == nullptr || item_count(localPlayerActor(), unarmed()) != 2) return false;
        } else if (!wait([&] {
            Object* actor = localPlayerActor();
            if (unarmed() == nullptr || item_count(actor, unarmed()) != 1) return false;
            for (int i = 0; i < actor->data.inventory.length; ++i) {
                Object* item = actor->data.inventory.items[i].item;
                if (item->pid == PROTO_ID_DYNAMITE_II && (item->flags & OBJECT_USED) != 0) return true;
            }
            return false;
        })) return false;
        std::fprintf(stdout, "NATIVE_EXPLOSIVE_TIMER_STAGE_PASS role=%s stage=%s\n", host ? "host" : "guest", stage);
        std::fflush(stdout);
    }
    if (!wait([&] {
        for (PlayerId id : std::vector<PlayerId> { kHostPlayerId, kGuestPlayerId }) {
            Object* actor = networkWorldPlayerActor(id);
            bool armed = false;
            for (int i = 0; i < actor->data.inventory.length; ++i)
                armed |= actor->data.inventory.items[i].item->pid == PROTO_ID_DYNAMITE_II;
            if (!armed) return false;
        }
        return true;
    })) return false;
    auto timersIntact = [&] {
        std::vector<QueueEventState> timers;
        if (!queue_capture_state(timers)) return false;
        for (PlayerId id : std::vector<PlayerId> { kHostPlayerId, kGuestPlayerId }) {
            Object* actor = networkWorldPlayerActor(id);
            if (actor == nullptr) return false;
            Object* bomb = nullptr;
            for (int i = 0; i < actor->data.inventory.length; ++i)
                if (actor->data.inventory.items[i].item->pid == PROTO_ID_DYNAMITE_II)
                    bomb = actor->data.inventory.items[i].item;
            if (bomb == nullptr || std::count_if(timers.begin(), timers.end(), [&](const auto& timer) {
                return timer.owner == bomb && (timer.eventType == EVENT_TYPE_PLAYER_EXPLOSION
                    || timer.eventType == EVENT_TYPE_PLAYER_EXPLOSION_FAILURE)
                    && timer.payloadCount == 1 && timer.payload[0] == static_cast<int>(id.value);
            }) != 1) return false;
        }
        return true;
    };
    if (!timersIntact() || (host && !SaveMultiplayerRecoveryGame())) return false;
    if (!host) {
        if (!lobby.disconnectForReconnect()) return false;
        nextReconnectAttempt = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        if (!wait([&] { return lobby.state() == NetworkLobbyState::Ready
            && replicaWorldReady && !lobby.recoveryInProgress() && timersIntact(); })) return false;
    } else {
        bool sawDisconnect = false;
        if (!wait([&] {
            sawDisconnect = sawDisconnect || lobby.state() == NetworkLobbyState::Disconnected;
            return sawDisconnect && lobby.state() == NetworkLobbyState::Ready
                && !lobby.recoveryInProgress() && timersIntact()
                && lobby.acknowledgedEvent(kGuestPlayerId).value >= lobby.latestAuthoritativeEvent().value;
        })) return false;
    }
    std::fprintf(stdout, "NATIVE_EXPLOSIVE_TIMER_RECOVERY_PASS role=%s owner_binding=1 armer_binding=1 no_duplicate_timer=1\n", host ? "host" : "guest");
    std::fflush(stdout);
    auto settle = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < settle) { networkRuntimeBackgroundProcess();
        std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
    std::fprintf(stdout, "MULTIPLAYER_SMOKE_TEST_PASS role=%s command=explosive-timer cancel=1 arm=1 split=1 checkpoint=1 reconnect=1\n", host ? "host" : "guest");
    std::fflush(stdout);
    return true;
}

static bool runNativeCharacterEditorSmoke()
{
    bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (host && !networkWorldPrepareCharacterEditorSmoke()) return false;
    auto wait = [&](auto ready) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (std::chrono::steady_clock::now() < deadline) {
            networkRuntimeBackgroundProcess();
            if (ready()) return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    };
    if (!wait([&] { auto* p = localPlayerState(); return p != nullptr && p->build.level == 3
        && p->build.unspentSkillPoints == 10 && p->build.pendingPerks == 1; })) return false;
    auto original = localPlayerState()->build;
    for (const char* stage : { "cancel", "skills", "perk" }) {
        std::fprintf(stdout, "NATIVE_CHARACTER_EDITOR_READY role=%s stage=%s\n", host ? "host" : "guest", stage);
        std::fflush(stdout);
        int rc = editor_design(false);
        if (std::strcmp(stage, "cancel") == 0) {
            if (rc != 1 || localPlayerState()->build != original) return false;
        } else {
            if (rc != 0 || !wait([&] { const auto& build = localPlayerState()->build;
                return build.unspentSkillPoints == 7 && build.skillPoints[SKILL_SMALL_GUNS] == 3
                    && build.pendingPerks == (std::strcmp(stage, "skills") == 0 ? 1 : 0); })) return false;
        }
        std::fprintf(stdout, "NATIVE_CHARACTER_EDITOR_STAGE_PASS role=%s stage=%s\n", host ? "host" : "guest", stage);
        std::fflush(stdout);
    }
    if (!wait([&] {
        for (PlayerId id : { kHostPlayerId, kGuestPlayerId }) {
            auto* p = playerStateForActor(networkWorldPlayerActor(id));
            if (p == nullptr || p->build.unspentSkillPoints != 7 || p->build.pendingPerks != 0
                || p->build.skillPoints[SKILL_SMALL_GUNS] != 3 || p->build.perkRanks[PERK_AWARENESS] != 1) return false;
        }
        return true;
    })) return false;
    if (host && !SaveMultiplayerRecoveryGame()) return false;
    // Keep polling long enough for the final commit checkpoint to reach the
    // replica before either process exits.
    auto settle = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < settle) {
        networkRuntimeBackgroundProcess();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::fprintf(stdout, "MULTIPLAYER_SMOKE_TEST_PASS role=%s command=character-editor cancel=1 skills=1 perks=1 checkpoint=1\n",
        host ? "host" : "guest");
    std::fflush(stdout);
    return true;
}

static bool prepareNativeWeaponFamily()
{
    Proto* proto = nullptr;
    if (proto_ptr(smokeWeaponPid, &proto) != 0 || proto == nullptr || proto->item.type != ITEM_TYPE_WEAPON) return false;
    const auto& native = proto->item.data.weapon;
    for (PlayerId id : { kHostPlayerId, kGuestPlayerId }) {
        Object* actor = networkWorldPlayerActor(id);
        auto* player = playerStateForActor(actor);
        if (actor == nullptr || player == nullptr) return false;
        // Explicit test setup: keep the real attack/damage engine, but reduce
        // misses and let both humans survive native explosion extras.
        player->build.skillPoints[SKILL_SMALL_GUNS] = 180;
        player->build.skillPoints[SKILL_BIG_GUNS] = 180;
        player->build.skillPoints[SKILL_ENERGY_WEAPONS] = 180;
        player->build.skillPoints[SKILL_THROWING] = 180;
        {
            ScopedActingPlayerContext context(*player, actor);
            if (stat_set_bonus(actor, STAT_MAXIMUM_HIT_POINTS, 1000) != 0
                || stat_set_bonus(actor, STAT_STRENGTH, 5) != 0
                || critter_adjust_hits(actor, 1000) != 0) return false;
        }
        Object* extra = nullptr;
        int extraPid = native.ammoCapacity > 0 ? native.ammoTypePid : smokeWeaponPid;
        Proto* extraProto = nullptr;
        if (proto_ptr(extraPid, &extraProto) != 0 || extraProto == nullptr
            || (native.ammoCapacity > 0 && (extraProto->item.type != ITEM_TYPE_AMMO
                || extraProto->item.data.ammo.caliber != native.caliber))) return false;
        if (obj_pid_new(&extra, extraPid) != 0 || extra == nullptr
            || obj_disconnect(extra, nullptr) == -1 || item_add_force(actor, extra, native.ammoCapacity > 0 ? 1 : 2) != 0) return false;
    }
    WorldSnapshot setup;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), setup)) {
        if (std::chrono::steady_clock::now() >= deadline) {
            std::fprintf(stderr, "NATIVE_WEAPON_SETUP_FAIL family=%s gate=capture\n", smokeNativeWeaponFamily.c_str());
            return false;
        }
        get_input();
        networkRuntimeBackgroundProcess();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!lobby.sendAuthoritativeState(setup)) return false;
    std::fprintf(stderr,
        "NATIVE_WEAPON_SETUP_READY family=%s pid=%d capacity=%d ammo_pid=%d caliber=%d primary_ap=%d secondary_ap=%d rounds=%d damage_type=%d test_skill_points=180 test_hp_bonus=1000\n",
        smokeNativeWeaponFamily.c_str(), smokeWeaponPid, native.ammoCapacity, native.ammoTypePid, native.caliber,
        native.actionPointCost1, native.actionPointCost2, native.rounds, native.damageType);
    return true;
}

static bool runNativeWeaponInventory()
{
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    Object* actor = localPlayerActor();
    auto weaponId = networkWorldFindEntity(inven_right_hand(actor));
    if (!weaponId.has_value()) return false;
    if (smokeWeaponPid == 25) return true; // Thrown grenades have no native magazine.
    int resources = nativeWeaponResources(actor);
    int ap = actor->data.critter.combat.ap;
    engineExecutionProbeBegin();
    bool passed = true;
    for (auto action : { InventoryAction::Unload, InventoryAction::Reload }) {
        if (!networkRuntimeHandleInventoryAction(networkWorldFindObject(*weaponId), action)) { passed = false; break; }
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        bool applied = false;
        while (std::chrono::steady_clock::now() < deadline) {
            networkRuntimeBackgroundProcess();
            Object* weapon = networkWorldFindObject(*weaponId);
            if (weapon != nullptr && item_w_curr_ammo(weapon) == (action == InventoryAction::Unload ? 0 : item_w_max_ammo(weapon))) {
                applied = true; break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        passed = passed && applied && nativeWeaponResources(actor) == resources && actor->data.critter.combat.ap == ap;
        if (!passed) break;
    }
    if (host && passed) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (smokeNativeWeaponPeerInventoryChecked < 2 && std::chrono::steady_clock::now() < deadline) {
            networkRuntimeBackgroundProcess();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        passed = smokeNativeWeaponPeerInventoryChecked == 2;
    }
    auto counts = engineExecutionProbeEnd();
    passed = passed && (host || (counts.scriptProcedures == 0 && counts.combatAttacks == 0 && counts.randomDraws == 0));
    std::fprintf(stderr, "NATIVE_WEAPON_INVENTORY_%s role=%s family=%s resources=%d->%d ap=%d->%d rules=%u/%u/%u\n",
        passed ? "PASS" : "FAIL", host ? "host" : "guest", smokeNativeWeaponFamily.c_str(), resources,
        nativeWeaponResources(actor), ap, actor->data.critter.combat.ap, counts.scriptProcedures, counts.combatAttacks, counts.randomDraws);
    return passed;
}

static bool runLiveCombatTurnSmoke(SessionId sessionId, bool reportPass = true)
{
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (smokeWeaponPid != 0) {
        if (host && !networkWorldPrepareEquipmentSmoke(smokeWeaponPid, smokeNativeInventory)) return false;
        if (host && !smokeNativeWeaponFamily.empty() && !prepareNativeWeaponFamily()) return false;
        if (smokeNativeInventory) {
            auto readyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!host && !replicaWorldReady && std::chrono::steady_clock::now() < readyDeadline) {
                networkRuntimeBackgroundProcess();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (!host && !replicaWorldReady) return false;
            std::fprintf(stderr, "NATIVE_INVENTORY_READY role=%s\n", host ? "host" : "guest");
            handle_inventory();
            if (smokeNativeInventoryDefeat) {
                if (game_user_wants_to_quit != 2 || !networkWorldPartyDefeated()
                    || (host && !smokeNativeInventoryDefeatTriggered)) return false;
                if (host) networkRuntimeEndHostSession();
                if (networkWorldPhase() != SessionPhase::Ending) return false;
                std::fprintf(stdout, "MULTIPLAYER_SMOKE_TEST_PASS role=%s command=inventory_defeat native_window_unwound=1 ending=1\n",
                    host ? "host" : "guest");
                std::fflush(stdout);
                return true;
            }
            Object* equipped = inven_right_hand(localPlayerActor());
            if (equipped == nullptr || equipped->pid != smokeWeaponPid) {
                std::fprintf(stderr, "NATIVE_INVENTORY_FAIL role=%s\n", host ? "host" : "guest");
                return false;
            }
            std::fprintf(stderr, "NATIVE_INVENTORY_PASS role=%s\n", host ? "host" : "guest");
        }
        bool sent = false;
        bool ready = false;
        auto equipDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        while (std::chrono::steady_clock::now() < equipDeadline) {
            networkRuntimeBackgroundProcess();
            Object* actor = localPlayerActor();
            if (actor != nullptr && !sent && (host || replicaWorldReady)) {
                for (int index = 0; index < actor->data.inventory.length; ++index) {
                    Object* item = actor->data.inventory.items[index].item;
                    if (item->pid == smokeWeaponPid) {
                        EquipmentCommand command;
                        command.rightHand = networkWorldFindEntity(item).value_or(EntityId {});
                        for (int other = 0; other < actor->data.inventory.length; ++other) {
                            Object* alternative = actor->data.inventory.items[other].item;
                            if (alternative != item && item_get_type(alternative) == ITEM_TYPE_WEAPON
                                && item_count(actor, alternative) == 1) {
                                command.leftHand = networkWorldFindEntity(alternative).value_or(EntityId {});
                                command.activeHand = 0;
                                break;
                            }
                        }
                        sent = isValid(command.rightHand) && networkRuntimeSubmitEquipment(command);
                        if (!sent) return false;
                        break;
                    }
                }
            }
            Object* hostWeapon = inven_right_hand(networkWorldPlayerActor(kHostPlayerId));
            Object* guestWeapon = inven_right_hand(networkWorldPlayerActor(kGuestPlayerId));
            if (sent && hostWeapon != nullptr && guestWeapon != nullptr
                && hostWeapon->pid == smokeWeaponPid && guestWeapon->pid == smokeWeaponPid) {
                ready = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (!ready) {
            std::fprintf(stderr, "Equipment smoke failed pid=%d sent=%d.\n", smokeWeaponPid, sent);
            return false;
        }
        std::fprintf(stderr, "Equipment smoke equipped both players pid=%d.\n", smokeWeaponPid);
        if (!smokeNativeWeaponFamily.empty() && !runNativeWeaponInventory()) return false;
        if (smokeInventoryActions && !runLiveInventoryActionsSmoke()) return false;
    }
    if (smokeNativeContainerLoot && !runNativeContainerLootSmoke()) return false;
    const bool killScenario = smokeScenario == SmokeScenario::CombatKill;
    const bool reconnectScenario = smokeScenario == SmokeScenario::CombatReconnect;
    const bool attackScenario = smokeScenario == SmokeScenario::CombatAttack
        || killScenario || reconnectScenario;
    const bool moveScenario = smokeScenario == SmokeScenario::CombatMove;
    const bool faceScenario = smokeScenario == SmokeScenario::CombatFace;
    const bool itemScenario = smokeScenario == SmokeScenario::CombatItem
        || smokeScenario == SmokeScenario::CombatItemTarget;
    const bool reloadScenario = smokeScenario == SmokeScenario::CombatReload;
    const bool separatedScenario = smokeScenario == SmokeScenario::CombatElevation;
    const bool scriptStatusScenario = smokeScenario == SmokeScenario::CombatScriptStatus;
    const bool actionScenario = attackScenario || moveScenario || faceScenario
        || itemScenario || reloadScenario;
    const std::uint32_t explorationRevision = networkWorldPhaseRevision();
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(smokeNativeCombatInventory ? 90 : 20);
    std::chrono::steady_clock::time_point explorationSettledAt;
    if (host && (actionScenario || separatedScenario || scriptStatusScenario || smokeGuestCombatStart)) {
        WorldSnapshot placed;
        bool prepared = (!smokeGuestCombatFloor || networkWorldPrepareCombatSeparatedElevationSmoke())
            && (!actionScenario || networkWorldPrepareCombatAttackSmoke(killScenario))
            && (!itemScenario || networkWorldPrepareCombatItemSmoke())
            && (!reloadScenario || networkWorldPrepareCombatReloadSmoke())
            && (!separatedScenario || networkWorldPrepareCombatSeparatedElevationSmoke())
            && (!smokeNativeCombatLoot || networkWorldPrepareCombatLootSmoke().has_value());
        if (prepared && !smokeNativeWeaponFamily.empty()) {
            prepared = networkWorldPrepareHostWeaponAttackSmoke();
            Object* target = networkWorldFindObject(networkWorldCombatSmokeTarget());
            Object* guest = networkWorldPlayerActor(kGuestPlayerId);
            Object* hostActor = networkWorldPlayerActor(kHostPlayerId);
            if (prepared && target != nullptr && guest != nullptr && hostActor != nullptr) {
                // Native damage clamps surviving HP to the prototype maximum.
                // Pad that maximum as explicit fixture setup too.
                if (stat_set_bonus(target, STAT_MAXIMUM_HIT_POINTS, 1000) != 0) return false;
                target->data.critter.hp = stat_level(target, STAT_MAXIMUM_HIT_POINTS);
                int opposite = (tile_dir(target->tile, guest->tile) + 3) % ROTATION_COUNT;
                int tile = tile_num_in_direction(target->tile, opposite, 1);
                prepared = tile >= 0 && obj_blocking_at(hostActor, tile, target->elevation) == nullptr
                    && obj_move_to_tile(hostActor, tile, target->elevation, nullptr) == 0;
                std::fprintf(stderr, "NATIVE_WEAPON_COMBAT_READY family=%s prepared=%d host_tile=%d target_tile=%d guest_tile=%d target_hp=%d\n",
                    smokeNativeWeaponFamily.c_str(), prepared, hostActor->tile, target->tile, guest->tile, critter_get_hits(target));
            } else prepared = false;
        }
        bool captured = prepared && networkWorldCaptureAuthoritativeState(
            lobby.latestAuthoritativeEvent(), placed);
        bool sent = captured && lobby.sendAuthoritativeState(placed);
        if (!sent) {
            std::fprintf(stderr, "Combat smoke setup failed: prepared=%d captured=%d sent=%d snapshot=%d.\n",
                prepared, captured, sent, captured ? static_cast<int>(validateSnapshot(placed)) : -1);
            return false;
        }
        if (smokeWeaponPid != 0 && smokeNativeWeaponFamily.empty() && !networkWorldPrepareHostWeaponAttackSmoke()) return false;
        smokeCombatExitAfterAttack = !reconnectScenario;
    }
    engineExecutionProbeBegin();
    if (host) {
        smokeCombatAutoEnd = true;
        // The attack variant drives the guest's real command through the host
        // combat loop; the turn variant exercises normal encounter exit.
        if (scriptStatusScenario) {
            // Exercise the same queued entry point used by script opcodes.
            scripts_request_combat(nullptr);
            scripts_check_state();
        } else if (!smokeGuestCombatStart) {
            combat(nullptr);
        }
        if (!smokeGuestCombatStart) smokeCombatAutoEnd = false;
    }
    while (std::chrono::steady_clock::now() < deadline) {
        networkRuntimeBackgroundProcess();
        if (host && smokeGuestCombatStart) scripts_check_state();
        if (!host && smokeGuestCombatStart && !smokeGuestCombatStartSent && replicaWorldReady
            && networkWorldPhase() == SessionPhase::Exploration) {
            if (smokeGuestCombatFloor && localPlayerActor()->elevation != 1) continue;
            if (smokeGuestCombatAttack) {
                Object* target = networkWorldFindObject(networkWorldCombatSmokeTarget());
                if (target == nullptr || obj_dist(localPlayerActor(), target) != 1) continue;
                combat_attack_this(target);
                smokeCombatAttackSent = true;
            } else {
                game_handle_input(KEY_LOWERCASE_A, false);
            }
            smokeGuestCombatStartSent = true;
        }
        if (scriptStatusScenario && networkWorldPhase() == SessionPhase::Combat
            && networkWorldCombatScriptStatusObserved()) {
            smokeCombatScriptStatusObserved = true;
        }
        if (!host && reconnectScenario && smokeCombatReconnectRequested
            && lobby.state() == NetworkLobbyState::Ready
            && smokeCombatAttackStateApplied
            && networkWorldActiveCombatOwner() == kGuestPlayerId) {
            networkRuntimeHandleCombatInput(KEY_SPACE);
        }
        if (!host && networkWorldActiveCombatOwner() == kGuestPlayerId) {
            if (actionScenario) {
                Object* readyActor = networkWorldPlayerActor(kGuestPlayerId);
                if (!smokeCombatAttackSent && readyActor != nullptr
                    && readyActor->data.critter.combat.ap > 0) {
                    bool sent = false;
                    Object* guest = networkWorldPlayerActor(kGuestPlayerId);
                    if (guest != nullptr) {
                        smokeCombatInitialAp = guest->data.critter.combat.ap;
                        smokeCombatInitialRotation = guest->rotation;
                        smokeCombatInitialAmmoUnits = reloadScenario
                            ? networkWorldCombatSmokeAmmoUnits() : -1;
                    }
                    if (attackScenario) {
                        if (smokeNativeCombatLoot) {
                            auto lootId = networkWorldPrepareCombatLootSmoke();
                            if (!lootId.has_value()) return false;
                            auto revision = networkWorldCombatTurnRevision();
                            int before = guest->data.critter.combat.ap;
                            Object* container = networkWorldFindObject(*lootId);
                            std::fprintf(stderr, "NATIVE_COMBAT_LOOT_READY role=guest ap=%d target=%u\n", before, lootId->value);
                            networkRuntimeHandleLocalLoot(container);
                            auto until = std::chrono::steady_clock::now() + std::chrono::seconds(45);
                            bool opened = false;
                            bool taken = false;
                            while (std::chrono::steady_clock::now() < until) {
                                networkRuntimeBackgroundProcess();
                                get_input();
                                scripts_check_state();
                                opened = opened || guest->data.critter.combat.ap == before - 3;
                                taken = container->data.inventory.length == 0;
                                if (opened && taken && !inven_loot_window_is_active()) break;
                                renderPresent();
                                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                            }
                            bool passed = opened && taken && !inven_loot_window_is_active()
                                && networkWorldCombatTurnRevision() == revision
                                && guest->data.critter.combat.ap == before - 3;
                            std::fprintf(stderr, "NATIVE_COMBAT_LOOT_%s role=guest ap=%d expected=%d\n",
                                passed ? "PASS" : "FAIL", guest->data.critter.combat.ap, before - 3);
                            if (!passed) return false;
                            smokeCombatInitialAp = guest->data.critter.combat.ap;
                        } else if (smokeNativeCombatInventory) {
                            auto revision = networkWorldCombatTurnRevision();
                            int before = guest->data.critter.combat.ap;
                            std::fprintf(stderr, "NATIVE_COMBAT_INVENTORY_READY role=guest ap=%d\n", before);
                            handle_inventory();
                            bool passed = networkWorldCombatTurnRevision() == revision
                                && guest->data.critter.combat.ap == before - 4;
                            std::fprintf(stderr, "NATIVE_COMBAT_INVENTORY_%s role=guest ap=%d expected=%d\n",
                                passed ? "PASS" : "FAIL", guest->data.critter.combat.ap, before - 4);
                            if (!passed) return false;
                        } else if (smokeWeaponPid != 0) {
                            EquipmentCommand equipment { networkWorldCombatTurnRevision(), {},
                                networkWorldFindEntity(inven_right_hand(guest)).value_or(EntityId {}), {}, 1 };
                            if (smokeInventoryActions
                                && (!lobby.sendLocalSkillUse(EntityId { kGuestPlayerId.value }, ExplorationSkill::Sneak,
                                        networkWorldPhaseRevision(), equipment.turnRevision)
                                    || !lobby.sendLocalSkillUse(EntityId { kGuestPlayerId.value }, ExplorationSkill::Sneak,
                                        networkWorldPhaseRevision(), equipment.turnRevision))) return false;
                            EquipmentCommand access = equipment;
                            access.action = EquipmentAction::OpenInventory;
                            if (!networkRuntimeSubmitEquipment(access)
                                || !networkRuntimeSubmitEquipment(equipment)) return false;
                            if ((smokeInventoryActions || (!smokeNativeWeaponFamily.empty() && smokeWeaponPid != 25))
                                && (!lobby.sendLocalInventoryAction(InventoryActionCommand {
                                        equipment.turnRevision, equipment.rightHand, InventoryAction::Unload }, networkWorldPhaseRevision())
                                    || !lobby.sendLocalInventoryAction(InventoryActionCommand {
                                        equipment.turnRevision, equipment.rightHand, InventoryAction::Reload }, networkWorldPhaseRevision()))) return false;
                            access.action = EquipmentAction::CloseInventory;
                            if (!networkRuntimeSubmitEquipment(access)) return false;
                        }
                        EntityId targetId = networkWorldCombatSmokeTarget();
                        sent = isValid(targetId)
                            && lobby.sendLocalAttack(targetId, smokeAttackHitMode,
                                smokeAttackLocation, networkWorldCombatTurnRevision(),
                                networkWorldPhaseRevision());
                    } else if (moveScenario) {
                        Object* guest = networkWorldPlayerActor(kGuestPlayerId);
                        int destination = networkWorldCombatSmokeMoveTile();
                        sent = guest != nullptr && destination >= 0
                            && lobby.sendLocalCombatMove(destination,
                                guest->elevation, false,
                                networkWorldCombatTurnRevision(),
                                networkWorldPhaseRevision());
                    } else if (faceScenario) {
                        Object* guest = networkWorldPlayerActor(kGuestPlayerId);
                        sent = guest != nullptr
                            && lobby.sendLocalCombatFace(
                                (guest->rotation + 1) % ROTATION_COUNT,
                                networkWorldCombatTurnRevision(),
                                networkWorldPhaseRevision());
                    } else if (itemScenario) {
                        EntityId itemId = networkWorldCombatSmokeItem();
                        smokeCombatActionItemId = itemId;
                        sent = isValid(itemId)
                            && lobby.sendLocalCombatItem(itemId,
                                smokeScenario == SmokeScenario::CombatItemTarget
                                    ? EntityId { kGuestPlayerId.value } : EntityId {},
                                networkWorldCombatTurnRevision(),
                                networkWorldPhaseRevision());
                    } else {
                        EntityId weaponId = networkWorldCombatSmokeWeapon();
                        sent = isValid(weaponId)
                            && lobby.sendLocalCombatReload(weaponId,
                                HIT_MODE_RIGHT_WEAPON_RELOAD,
                                networkWorldCombatTurnRevision(),
                                networkWorldPhaseRevision());
                    }
                    if (sent) {
                        smokeCombatAttackSent = true;
                    }
                }
            } else {
                networkRuntimeHandleCombatInput(KEY_SPACE);
            }
        }
        if (networkWorldPhase() == SessionPhase::Exploration
            && networkWorldPhaseRevision() >= explorationRevision + 2
            && (host || (smokeCombatObservedExit
                    && smokeCombatReceivedExplorationState))) {
            if (!host) {
                if (explorationSettledAt.time_since_epoch().count() == 0) {
                    explorationSettledAt = std::chrono::steady_clock::now()
                        + std::chrono::milliseconds(700);
                }
                if (pendingCombatEffectAcks.empty()
                    && std::chrono::steady_clock::now() >= explorationSettledAt) {
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            // XP/death outcomes can publish an additional event after combat
            // exits. Keep the host alive until this participant confirms the
            // final full-state checkpoint, including that trailing award.
            networkRuntimeBackgroundProcess();
            auto settleUntil = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (std::chrono::steady_clock::now() < settleUntil
                && lobby.acknowledgedEvent(kGuestPlayerId).value
                    < lobby.latestAuthoritativeEvent().value) {
                networkRuntimeBackgroundProcess();
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            if (lobby.acknowledgedEvent(kGuestPlayerId).value
                < lobby.latestAuthoritativeEvent().value) {
                std::fprintf(stderr,
                    "Combat smoke final checkpoint unacknowledged: guest=%llu host=%llu.\n",
                    static_cast<unsigned long long>(lobby.acknowledgedEvent(kGuestPlayerId).value),
                    static_cast<unsigned long long>(lobby.latestAuthoritativeEvent().value));
            }
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    EngineExecutionProbeCounts counts = engineExecutionProbeEnd();
    WorldSnapshot snapshot;
    SnapshotDigestResult digest;
    std::string observedOwners;
    for (PlayerId owner : smokeCombatObservedOwners) {
        if (!observedOwners.empty()) {
            observedOwners += ',';
        }
        observedOwners += std::to_string(owner.value);
    }
    smokeCombatAutoEnd = false;
    bool sawOrderedTurns = host
        ? (smokeGuestCombatStart && smokeGuestCombatAttack ? smokeCombatAttackAccepted
            : scriptStatusScenario ? smokeCombatHostTurnCount >= 1
            : reconnectScenario
                ? smokeCombatAttackAccepted
                    && smokeCombatAttackEventSequence.value != 0
                    && lobby.acknowledgedEvent(kGuestPlayerId).value
                        >= smokeCombatAttackEventSequence.value
                : smokeCombatAutoEndRevision != 0)
        : smokeGuestCombatStart && smokeGuestCombatAttack
            ? !smokeCombatObservedOwners.empty() && smokeCombatObservedOwners.front() == kGuestPlayerId
            : smokeGuestCombatFloor
            ? !smokeCombatObservedOwners.empty()
                && std::find(smokeCombatObservedOwners.begin(), smokeCombatObservedOwners.end(), kGuestPlayerId) != smokeCombatObservedOwners.end()
                && std::find(smokeCombatObservedOwners.begin(), smokeCombatObservedOwners.end(), kHostPlayerId) == smokeCombatObservedOwners.end()
            : scriptStatusScenario
            ? !smokeCombatObservedOwners.empty()
                && smokeCombatObservedOwners.front() == kHostPlayerId
            : separatedScenario
            ? !smokeCombatObservedOwners.empty()
                && smokeCombatObservedOwners.front() == kHostPlayerId
                && std::find(smokeCombatObservedOwners.begin(),
                       smokeCombatObservedOwners.end(), kGuestPlayerId)
                    == smokeCombatObservedOwners.end()
            // A checkpoint can include the first turn before the guest
            // observes its event. Later rounds also use native initiative.
            // Require both owners, not a fixed order of observed events.
            : std::find(smokeCombatObservedOwners.begin(),
                  smokeCombatObservedOwners.end(), kHostPlayerId)
                    != smokeCombatObservedOwners.end()
                && std::find(smokeCombatObservedOwners.begin(),
                       smokeCombatObservedOwners.end(), kGuestPlayerId)
                    != smokeCombatObservedOwners.end();
    if (!smokeNativeWeaponFamily.empty()) {
        bool familyPassed = !host || (smokeNativeWeaponChecksPassed && smokeNativeWeaponAttacksChecked == 2
            && smokeNativeWeaponInventoryChecked == (smokeWeaponPid == 25 ? 0 : 8)
            && smokeNativeWeaponTargetDamage > 0
            && ((smokeWeaponPid != 25 && smokeWeaponPid != 13) || smokeNativeWeaponFriendlyDamage > 0));
        std::fprintf(stderr, "NATIVE_WEAPON_RESULT_%s role=%s family=%s checked_attacks=%d checked_inventory=%d target_damage=%d friendly_damage=%d host_resources=%d guest_resources=%d host_hp=%d guest_hp=%d\n",
            familyPassed ? "PASS" : "FAIL", host ? "host" : "guest", smokeNativeWeaponFamily.c_str(),
            smokeNativeWeaponAttacksChecked, smokeNativeWeaponInventoryChecked, smokeNativeWeaponTargetDamage, smokeNativeWeaponFriendlyDamage,
            nativeWeaponResources(networkWorldPlayerActor(kHostPlayerId)), nativeWeaponResources(networkWorldPlayerActor(kGuestPlayerId)),
            critter_get_hits(networkWorldPlayerActor(kHostPlayerId)), critter_get_hits(networkWorldPlayerActor(kGuestPlayerId)));
        if (!familyPassed) return false;
    }
    bool passed = sawOrderedTurns
        && (!smokeInventoryActions || (localPlayerState() != nullptr
            && (localPlayerState()->build.prototypeFlags & (1 << PC_FLAG_SNEAKING)) == 0
            && (host || smokeCombatSneakPeerEvents == 2)))
        && (!actionScenario
            || (host ? smokeCombatAttackAccepted
                           && (attackScenario ? (reconnectScenario
                                                  ? smokeCombatAcceptedAttackCount == 1
                                                      && counts.combatAttacks >= 1
                                                  : counts.combatAttacks == (smokeWeaponPid != 0 ? 2u : 1u))
                                              : counts.combatAttacks == 0)
                     : smokeCombatAttackSent && smokeCombatAttackObserved
                         && smokeCombatAttackStateApplied
                         && pendingCombatEffectAcks.empty()))
        && (smokeWeaponPid == 0 || !host || smokeHostWeaponAttackAccepted)
        && (!killScenario || networkWorldCombatSmokeTargetDead())
        && (!itemScenario || networkWorldCombatSmokeActorHealed())
        && (!reloadScenario || networkWorldCombatSmokeWeaponLoaded())
        && (!(itemScenario || reloadScenario || faceScenario)
            || (host || smokeCombatActionCheckpointConserved))
        && (!reconnectScenario || (smokeCombatReconnectRequested
                && (host ? lobby.state() == NetworkLobbyState::Ready
                         : smokeCombatAttackStateApplied)
                && (host ? smokeCombatHostReattached
                        && smokeCombatHostTurnCount >= 2
                        && smokeCombatPostReconnectGuestTurnCompleted
                      : smokeCombatObservedOwners.size() >= 4)))
        && (!smokeGuestCombatFloor || (networkWorldPlayerActor(kGuestPlayerId) != nullptr
                && networkWorldPlayerActor(kGuestPlayerId)->elevation == 1
                && networkWorldPlayerActor(kHostPlayerId)->elevation == 0))
        && (!separatedScenario
            || (networkWorldPlayerActor(kGuestPlayerId) != nullptr
                && networkWorldPlayerActor(kGuestPlayerId)->elevation == 1))
        && (!scriptStatusScenario || smokeCombatScriptStatusObserved)
        && networkWorldPhase() == SessionPhase::Exploration
        && networkWorldPhaseRevision() >= explorationRevision + 2
        && (host || (smokeCombatObservedExit
                && smokeCombatReceivedExplorationState
                && counts.scriptProcedures == 0
                && counts.combatAttacks == 0
                && counts.randomDraws == 0))
        && networkWorldCaptureAuthoritativeState(
            host ? lobby.latestAuthoritativeEvent() : lobby.lastAppliedEvent(), snapshot)
        && (digest = computeSnapshotDigest(snapshot));
    if (smokeInventoryActions && !host) {
        std::fprintf(stderr, "COMBAT_SNEAK_%s role=guest cues=%d\n",
            smokeCombatSneakPeerEvents == 2 && localPlayerState() != nullptr
                && (localPlayerState()->build.prototypeFlags & (1 << PC_FLAG_SNEAKING)) == 0 ? "PASS" : "FAIL",
            smokeCombatSneakPeerEvents);
    }
    if (!passed) {
        if (itemScenario || reloadScenario || faceScenario) {
            Object* actor = networkWorldPlayerActor(kGuestPlayerId);
            std::fprintf(stderr,
                "Combat action conservation: initialAp=%d currentAp=%d itemPresent=%d ammoBefore=%d ammoNow=%d rotationBefore=%d rotationNow=%d checked=%d.\n",
                smokeCombatInitialAp,
                actor != nullptr ? actor->data.critter.combat.ap : -1,
                networkWorldFindObject(smokeCombatActionItemId) != nullptr,
                smokeCombatInitialAmmoUnits,
                reloadScenario ? networkWorldCombatSmokeAmmoUnits() : -1,
                smokeCombatInitialRotation,
                actor != nullptr ? actor->rotation : -1,
                smokeCombatActionCheckpointConserved);
        }
        std::fprintf(stderr,
            "Combat smoke failed role=%s phase=%d revision=%u turns=%zu owners=%s end=%d state=%d status=%d auto=%llu rules=%u/%u/%u action=%d/%d/%d/%d pending=%zu dead=%d applied=%llu.\n",
            host ? "host" : "guest", static_cast<int>(networkWorldPhase()),
            networkWorldPhaseRevision(), smokeCombatObservedOwners.size(),
            observedOwners.c_str(),
            smokeCombatObservedExit, smokeCombatReceivedExplorationState,
            smokeCombatScriptStatusObserved,
            static_cast<unsigned long long>(smokeCombatAutoEndRevision),
            counts.scriptProcedures, counts.combatAttacks, counts.randomDraws,
            smokeCombatAttackAccepted, smokeCombatAttackSent,
            smokeCombatAttackObserved, smokeCombatAttackStateApplied,
            pendingCombatEffectAcks.size(), networkWorldCombatSmokeTargetDead(),
            static_cast<unsigned long long>(lobby.lastAppliedEvent().value));
        setStatus("MULTIPLAYER COMBAT SMOKE FAILED: TURN OWNERSHIP");
        return false;
    }
    if (reportPass) {
        std::fprintf(stdout,
            "MULTIPLAYER_SMOKE_TEST_PASS role=%s session=%llu command=%s phase=%u event=%llu owners=%s digest=%llu scripts=%u attacks=%u rng=%u\n",
            host ? "host" : "guest",
            static_cast<unsigned long long>(sessionId.value),
            smokeScenarioName(),
            snapshot.phaseRevision,
            static_cast<unsigned long long>(snapshot.lastIncludedEvent.value),
            host ? "host-authoritative" : observedOwners.c_str(),
            static_cast<unsigned long long>(digest.digest.overall),
            counts.scriptProcedures, counts.combatAttacks, counts.randomDraws);
        std::fflush(stdout);
    }
    return true;
}

static bool runLiveDialogueSmoke(const SessionId sessionId)
{
    bool host = launchOptions.mode == NetworkLaunchMode::Host;
    bool guestProposer = smokeScenario == SmokeScenario::DialogueGuest;
    smokeDialogueLastVotedRevision = 0;
    smokeDialogueRounds = 0;
    smokeDialogueTieObserved = false;
    smokeDialogueTalkerStatsObserved = false;
    smokeDialogueSkillCheckExecuted = false;
    smokeDialogueGuestPresentationObserved = false;
    smokeDialogueStatWinnerObserved = false;
    engineExecutionProbeBegin();
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(75);
    if (host) {
        std::vector<EntityId> targets = networkWorldDialogueSmokeTargets();
        std::fprintf(stderr, "Dialogue smoke found %zu scripted NPC candidates.\n",
            targets.size());
        for (std::size_t index = 0; index < targets.size()
                && index < (guestProposer ? 1u : 8u)
                && std::chrono::steady_clock::now() < deadline
                && smokeDialogueRounds < 2; index++) {
            EntityId targetId = targets[index];
            Object* target = networkWorldFindObject(targetId);
            std::fprintf(stderr, "Dialogue smoke trying target=%u name=%s.\n",
                targetId.value, target != nullptr ? object_name(target) : "missing");
            if (!networkWorldMovePartyNearDialogueTarget(targetId)) {
                std::fprintf(stderr, "Dialogue smoke could not position party at target=%u.\n",
                    targetId.value);
                continue;
            }
            WorldSnapshot fixture;
            bool captured = networkWorldCaptureAuthoritativeState(
                lobby.latestAuthoritativeEvent(), fixture);
            bool sent = captured && lobby.sendAuthoritativeState(fixture);
            if (!sent) {
                std::fprintf(stderr,
                    "Dialogue smoke fixture target=%u captured=%d sent=%d phase=%d.\n",
                    targetId.value, captured, sent,
                    static_cast<int>(networkWorldPhase()));
                continue;
            }
            for (int attempt = 0; attempt < 200; attempt++) {
                networkRuntimeBackgroundProcess();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            bool submitted = false;
            if (guestProposer) {
                while (std::chrono::steady_clock::now() < deadline
                    && networkWorldPhase() == SessionPhase::Exploration) {
                    networkRuntimeBackgroundProcess();
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
                }
                submitted = networkWorldPhase() == SessionPhase::Dialogue;
            } else {
                submitted = networkRuntimeSubmitLocalTalk(targetId);
            }
            std::fprintf(stderr,
                "Dialogue smoke target=%u submitted=%d phase=%d hostTile=%d guestTile=%d.\n",
                targetId.value, submitted, static_cast<int>(networkWorldPhase()),
                networkWorldPlayerActor(kHostPlayerId)->tile,
                networkWorldPlayerActor(kGuestPlayerId)->tile);
            if (submitted) {
                networkRuntimeProcessPendingTalk();
            }
            if (smokeNativeDialogueDefeat.has_value() && smokeNativeDialogueDefeatTriggered) {
                if (game_user_wants_to_quit != 2 || !networkWorldPartyDefeated() || dialog_active()
                    || inven_network_barter_window_is_active()) return false;
                networkRuntimeEndHostSession();
                std::fprintf(stdout, "MULTIPLAYER_SMOKE_TEST_PASS role=host command=dialogue_defeat barter=%d ending=1\n", smokeNativeBarterDefeat);
                std::fflush(stdout);
                return true;
            }
            for (int attempt = 0; attempt < 20; attempt++) {
                networkRuntimeBackgroundProcess();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        Object* actor = networkWorldPlayerActor(kHostPlayerId);
        PlayerCharacterState* player = playerStateForActor(actor);
        if (actor != nullptr && player != nullptr) {
            ScopedActingPlayerContext acting(*player, actor);
            game_set_global_var(GVAR_RESCUE_TANDI,
                std::max(1, game_get_global_var(GVAR_RESCUE_TANDI) + 1));
        }
    } else if (guestProposer) {
        bool submitted = false;
        while (std::chrono::steady_clock::now() < deadline && !submitted) {
            networkRuntimeBackgroundProcess();
            std::vector<EntityId> targets = networkWorldDialogueSmokeTargets();
            Object* actor = networkWorldPlayerActor(kGuestPlayerId);
            if (networkWorldPhase() == SessionPhase::Exploration
                && actor != nullptr && !targets.empty()) {
                Object* target = networkWorldFindObject(targets.front());
                if (target != nullptr && obj_dist(actor, target) <= 2) {
                    submitted = networkRuntimeSubmitLocalTalk(targets.front());
                    std::fprintf(stderr,
                        "Dialogue smoke guest talk submitted=%d target=%u.\n",
                        submitted, targets.front().value);
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    bool sawQuest = false;
    int questEntries = 0;
    while (std::chrono::steady_clock::now() < deadline) {
        networkRuntimeBackgroundProcess();
        if (!host && networkWorldPhase() == SessionPhase::Dialogue
            && networkWorldDialoguePresentation() != nullptr) {
            gdialog_multiplayer_guest_process();
        }
        if (!host && smokeNativeDialogueDefeat.has_value() && networkWorldPhase() == SessionPhase::Ending) {
            if (game_user_wants_to_quit != 2 || !networkWorldPartyDefeated() || dialog_active()
                || inven_network_barter_window_is_active()) return false;
            std::fprintf(stdout, "MULTIPLAYER_SMOKE_TEST_PASS role=guest command=dialogue_defeat barter=%d ending=1\n", smokeNativeBarterDefeat);
            std::fflush(stdout);
            return true;
        }
        questEntries = 0;
        for (const SharedActivityEntry& entry : networkWorldSharedActivity()) {
            if (entry.kind == SharedActivityKind::Quest
                && entry.subject == pipboy_quest_message_id_for_global(GVAR_RESCUE_TANDI)
                && entry.sourceId == kHostPlayerId) {
                sawQuest = true;
                questEntries++;
            }
        }
        if (sawQuest && smokeDialogueRounds >= 2
            && networkWorldPhase() == SessionPhase::Exploration
            && (host
                ? lobby.acknowledgedEvent(kGuestPlayerId).value
                    >= lobby.latestAuthoritativeEvent().value
                : lobby.lastAppliedEvent().value
                    >= lobby.latestAuthoritativeEvent().value)) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    bool activityReplayValid = true;
    if (!host && questEntries == 1) {
        std::vector<SharedActivityEntry> entries = networkWorldSharedActivity();
        auto found = std::find_if(entries.begin(), entries.end(),
            [](const SharedActivityEntry& entry) {
                return entry.kind == SharedActivityKind::Quest
                    && entry.subject == pipboy_quest_message_id_for_global(GVAR_RESCUE_TANDI)
                    && entry.sourceId == kHostPlayerId;
            });
        if (found == entries.end()) {
            activityReplayValid = false;
        } else {
            SharedActivityPublishedEvent duplicate {
                EntityId { kHostPlayerId.value }, *found };
            activityReplayValid = networkWorldApplyPeerSharedActivity(duplicate)
                && networkWorldSharedActivity().size() == entries.size();
            duplicate.entry.text += "!";
            activityReplayValid = activityReplayValid
                && !networkWorldApplyPeerSharedActivity(duplicate)
                && networkWorldSharedActivity().size() == entries.size();
        }
    }
    EngineExecutionProbeCounts counts = engineExecutionProbeEnd();
    WorldSnapshot snapshot;
    bool passed = activityReplayValid && sawQuest && questEntries == 1
        && smokeDialogueRounds >= 2
        && smokeDialogueTieObserved
        && networkWorldPhase() == SessionPhase::Exploration
        && networkWorldCaptureAuthoritativeState(
            host ? lobby.latestAuthoritativeEvent() : lobby.lastAppliedEvent(), snapshot)
        && (!guestProposer
            || (smokeDialogueGuestPresentationObserved
                && (!host || (smokeDialogueTalkerStatsObserved
                    && smokeDialogueSkillCheckExecuted
                    && smokeDialogueStatWinnerObserved))))
        && (host ? counts.scriptProcedures > 0
                && (guestProposer || counts.randomDraws > 0)
                 : counts.scriptProcedures == 0 && counts.randomDraws == 0);
    std::fprintf(stderr,
        "Dialogue smoke result role=%s rounds=%d tie=%d quest=%d stats=%d skill=%d stat_winner=%d phase=%d scripts=%u event=%llu.\n",
        host ? "host" : "guest", smokeDialogueRounds,
        smokeDialogueTieObserved, sawQuest, smokeDialogueTalkerStatsObserved,
        smokeDialogueSkillCheckExecuted, smokeDialogueStatWinnerObserved,
        static_cast<int>(networkWorldPhase()), counts.scriptProcedures,
        static_cast<unsigned long long>(host ? lobby.latestAuthoritativeEvent().value
                                             : lobby.lastAppliedEvent().value));
    if (!passed) {
        setStatus("MULTIPLAYER DIALOGUE SMOKE FAILED: BRANCH OR QUEST REPLICATION");
        return false;
    }
    smokeScenario = SmokeScenario::CombatScriptStatus;
    bool combatPassed = runLiveCombatTurnSmoke(sessionId, false);
    smokeScenario = guestProposer ? SmokeScenario::DialogueGuest : SmokeScenario::Dialogue;
    if (!combatPassed) {
        setStatus("MULTIPLAYER DIALOGUE SMOKE FAILED: COMBAT TRANSITION");
        return false;
    }
    std::fprintf(stdout,
        "MULTIPLAYER_SMOKE_TEST_PASS role=%s session=%llu command=%s rounds=%d tie=1 quest=shared combat=transitioned scripts=%u\n",
        host ? "host" : "guest",
        static_cast<unsigned long long>(sessionId.value),
        smokeScenarioName(), smokeDialogueRounds, counts.scriptProcedures);
    std::fflush(stdout);
    return true;
}

static bool runLiveDirectTradeSmoke(SessionId sessionId)
{
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (host && !networkWorldPreparePlayerTransferSmokeTest().has_value()) return false;
    const int tradePid = smokeKnifeGift ? 4 : PROTO_ID_STIMPACK;
    const int initialHostItems = smokeKnifeGift ? 1 : 3;
    const int initialGuestItems = initialHostItems;
    const int finalRevision = smokeKnifeGift ? 2 : 3;
    auto quantity = [tradePid](Object* actor) {
        int total = 0;
        if (actor == nullptr) return total;
        for (int i = 0; i < actor->data.inventory.length; i++) {
            const InventoryItem& entry = actor->data.inventory.items[i];
            if (entry.item->pid == tradePid) total += entry.quantity;
        }
        return total;
    };
    Object* hostActor = networkWorldPlayerActor(kHostPlayerId);
    Object* guestActor = networkWorldPlayerActor(kGuestPlayerId);
    // Both offers deliberately use identical partial stacks. Applying one leg
    // must not merge away the registered item promised by the other leg.
    for (Object* actor : { hostActor, guestActor }) {
        if (!host) break;
        for (int i = actor->data.inventory.length - 1; i >= 0; i--) {
            InventoryItem entry = actor->data.inventory.items[i];
            if (entry.item->pid == tradePid) {
                if (item_remove_mult(actor, entry.item, entry.quantity) != 0) return false;
                obj_erase_object(entry.item, nullptr);
            }
        }
        Object* item = nullptr;
        if (obj_pid_new(&item, tradePid) == -1
            || obj_disconnect(item, nullptr) == -1
            || item_add_force(actor, item, initialHostItems) != 0
            || !networkWorldEnsureItemRegistered(item).has_value()) return false;
    }
    const auto initialRevision = networkWorldPhaseRevision();
    bool offered = smokeKnifeGift && host;
    bool confirmed = false;
    bool began = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (std::chrono::steady_clock::now() < deadline) {
        networkRuntimeBackgroundProcess();
        if (networkRuntimeFailed()) break;
        hostActor = networkWorldPlayerActor(kHostPlayerId);
        guestActor = networkWorldPlayerActor(kGuestPlayerId);
        if (hostActor == nullptr || guestActor == nullptr) break;
        if (host && !began) {
            began = networkRuntimeBeginDirectTrade(EntityId { kGuestPlayerId.value });
            if (!began) break;
        }
        auto trade = networkWorldDirectTradeState();
        if (trade.has_value()) {
            if (trade->revision > static_cast<unsigned>(finalRevision)) break; // Commit invalidation is a failure.
            if (!offered && trade->revision == (host || smokeKnifeGift ? 1u : 2u)
                && quantity(hostActor) == initialHostItems && quantity(guestActor) == initialGuestItems
                && item_caps_total(guestActor) == 7) {
                Object* actor = host ? hostActor : guestActor;
                DirectTradeCommand command;
                command.action = DirectTradeAction::SetOffer;
                command.tradeId = trade->tradeId;
                command.revision = trade->revision;
                command.offer.caps = host || smokeKnifeGift ? 0 : 3;
                for (int i = 0; i < actor->data.inventory.length; i++) {
                    Object* item = actor->data.inventory.items[i].item;
                    if (item->pid == tradePid) {
                        command.offer.items.push_back({
                            networkWorldFindEntity(item).value_or(EntityId {}),
                            host || smokeKnifeGift ? 1u : 2u });
                        break;
                    }
                }
                if (!networkRuntimeSubmitDirectTrade(command)) break;
                offered = true;
            } else if (!confirmed && trade->revision == static_cast<unsigned>(finalRevision)
                && (host || trade->participants[0].confirmedRevision == static_cast<unsigned>(finalRevision))) {
                if (!networkRuntimeSubmitDirectTrade(DirectTradeCommand {
                        DirectTradeAction::Confirm, trade->tradeId,
                        trade->revision, {}, {}, {} })) break;
                confirmed = true;
            }
        }
        if (confirmed && networkWorldPhase() == SessionPhase::Exploration
            && networkWorldPhaseRevision() == initialRevision + 2
            && item_caps_total(hostActor) == (smokeKnifeGift ? 0 : 3)
            && item_caps_total(guestActor) == (smokeKnifeGift ? 7 : 4)
            && quantity(hostActor) == initialHostItems + 1
            && quantity(guestActor) == initialGuestItems - 1
            && (!host || lobby.acknowledgedEvent(kGuestPlayerId).value
                >= lobby.latestAuthoritativeEvent().value)) {
            WorldSnapshot snapshot;
            if (!networkWorldCaptureAuthoritativeState(host
                    ? lobby.latestAuthoritativeEvent() : lobby.lastAppliedEvent(), snapshot)) break;
            auto digest = computeSnapshotDigest(snapshot);
            if (!digest) break;
            std::fprintf(stdout,
                "MULTIPLAYER_SMOKE_TEST_PASS role=%s session=%llu command=trade caps=7 items=%d digest=%llu\n",
                host ? "host" : "guest", static_cast<unsigned long long>(sessionId.value),
                initialHostItems + initialGuestItems,
                static_cast<unsigned long long>(digest.digest.overall));
            std::fflush(stdout);
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::fprintf(stderr, "Trade failure role=%s offered=%d confirmed=%d phase=%d revision=%llu initial=%llu caps=%d,%d items=%d,%d expected=%d,%d\n",
        host ? "host" : "guest", offered, confirmed, static_cast<int>(networkWorldPhase()),
        static_cast<unsigned long long>(networkWorldPhaseRevision()),
        static_cast<unsigned long long>(initialRevision), item_caps_total(hostActor), item_caps_total(guestActor),
        quantity(hostActor), quantity(guestActor), initialHostItems + 1, initialGuestItems - 1);
    setStatus("MULTIPLAYER TRADE SMOKE FAILED: TRANSACTION OR CONSERVATION");
    return false;
}

static bool runLiveRecoverySmoke(const CharacterCreationSheet& sheet, SessionId originalSessionId);

static bool runNativeCompanionCombat(int pid)
{
    bool host = launchOptions.mode == NetworkLaunchMode::Host;
    Object* companion = partyMemberFindObjFromPid(pid);
    if (companion == nullptr || inven_right_hand(companion) == nullptr) {
        std::fprintf(stderr, "NATIVE_COMPANION_COMBAT_SETUP_FAILED role=%s step=gear companion=%d inventory=%d\n",
            host ? "host" : "guest", companion != nullptr,
            companion != nullptr ? companion->data.inventory.length : -1);
        return false;
    }
    EntityId targetId;
    int initialAmmo = item_w_curr_ammo(inven_right_hand(companion));
    int initialGuestHp = 0;
    int initialCompanionHp = critter_get_hits(companion);
    if (host) {
        WorldSnapshot before;
        auto idleDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while ((anim_busy(networkWorldPlayerActor(kHostPlayerId)) || anim_busy(networkWorldPlayerActor(kGuestPlayerId)))
            && std::chrono::steady_clock::now() < idleDeadline) {
            get_input();
            networkRuntimeBackgroundProcess();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (!networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), before)) {
            std::fprintf(stderr, "NATIVE_COMPANION_COMBAT_SETUP_FAILED role=host step=capture host_busy=%d guest_busy=%d\n",
                anim_busy(networkWorldPlayerActor(kHostPlayerId)), anim_busy(networkWorldPlayerActor(kGuestPlayerId)));
            return false;
        }
        if (smokeNativeCompanionHostility) {
            auto id = networkWorldFindEntity(companion);
            if (!id.has_value()) return false;
            targetId = *id;
        }
        else {
            for (const auto& critter : before.critters) {
                Object* candidate = networkWorldFindObject(critter.entityId);
                if (candidate != nullptr && critter.hitPoints > 0
                    && std::strstr(object_name(candidate), "scorpion") != nullptr) {
                    targetId = critter.entityId;
                    break;
                }
            }
        }
        Object* target = networkWorldFindObject(targetId);
        if (target == nullptr || !networkWorldMovePartyNearDialogueTarget(targetId)
            || (!smokeNativeCompanionHostility && partyMemberSyncPosition() != 0)) {
            std::fprintf(stderr, "NATIVE_COMPANION_COMBAT_SETUP_FAILED role=host step=placement target=%d tile=%d\n",
                target != nullptr, target != nullptr ? target->tile : -1);
            return false;
        }
        if (smokeNativeCompanionHostility) {
            Object* guest = networkWorldPlayerActor(kGuestPlayerId);
            // Pad health only in this bounded fixture so native Ian retaliation
            // cannot end the session before a missed punch can be retried.
            if (stat_set_bonus(guest, STAT_MAXIMUM_HIT_POINTS, 300) != 0
                || critter_adjust_hits(guest, 300) != 0) return false;
        }
        companionCombatPid = pid;
        companionCombatTarget = targetId;
        companionCombatInitialAmmo = initialAmmo;
        companionCombatInitialHp = critter_get_hits(target);
        companionCombatInitialGuestHp = critter_get_hits(networkWorldPlayerActor(kGuestPlayerId));
        companionCombatTurns = 0;
        companionCombatRevision = 0;
        companionCombatObserved = false;
        companionCombatRunning = true;
        WorldSnapshot fixture;
        if (!networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), fixture)
            || !lobby.sendAuthoritativeState(fixture)) {
            std::fprintf(stderr, "NATIVE_COMPANION_COMBAT_SETUP_FAILED role=host step=publish host_busy=%d guest_busy=%d\n",
                anim_busy(networkWorldPlayerActor(kHostPlayerId)), anim_busy(networkWorldPlayerActor(kGuestPlayerId)));
            return false;
        }
        std::fprintf(stderr, "NATIVE_COMPANION_COMBAT_READY mode=%s target=%s target_id=%u target_hp=%d ammo=%d\n",
            smokeNativeCompanionHostility ? "hostility" : "battle", object_name(target), targetId.value,
            critter_get_hits(target), initialAmmo);
    }
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(75);
    bool started = false;
    bool sawCombat = false;
    std::uint64_t endedTurn = 0;
    auto approachAt = std::chrono::steady_clock::time_point {};
    while (std::chrono::steady_clock::now() < deadline && !networkRuntimeFailed()) {
        get_input();
        networkRuntimeBackgroundProcess();
        if (!host && !started && networkWorldPhase() == SessionPhase::Exploration
            && (!smokeNativeCompanionHostility || critter_get_hits(networkWorldPlayerActor(kGuestPlayerId)) >= 300)) {
            Object* target = smokeNativeCompanionHostility ? companion : nullptr;
            if (target == nullptr) {
                WorldSnapshot state;
                if (!networkWorldCaptureAuthoritativeState(lobby.lastAppliedEvent(), state)) return false;
                for (const auto& critter : state.critters) {
                    Object* candidate = networkWorldFindObject(critter.entityId);
                    if (candidate != nullptr && critter.hitPoints > 0
                        && std::strstr(object_name(candidate), "scorpion") != nullptr
                        && obj_dist(networkWorldPlayerActor(kGuestPlayerId), candidate) <= 2) {
                        target = candidate;
                        break;
                    }
                }
            }
            Object* guest = networkWorldPlayerActor(kGuestPlayerId);
            if (target != nullptr && obj_dist(guest, target) == 1) {
                // Use the real guest first attack to engage the installed NPC.
                started = true;
                initialGuestHp = critter_get_hits(guest);
                combat_attack_this(target);
            } else if (target != nullptr && std::chrono::steady_clock::now() >= approachAt) {
                // A carried companion may occupy the only adjacent open tile
                // on arrival. Approach through the normal movement command.
                for (int rotation = 0; rotation < ROTATION_COUNT; ++rotation) {
                    int tile = tile_num_in_direction(target->tile, rotation, 1);
                    if (tile >= 0 && obj_blocking_at(guest, tile, target->elevation) == nullptr
                        && networkRuntimeSubmitLocalMove(tile, target->elevation, false)) break;
                }
                approachAt = std::chrono::steady_clock::now() + std::chrono::seconds(1);
            }
        }
        if (host) scripts_check_state();
        if (networkWorldPhase() == SessionPhase::Combat) {
            sawCombat = true;
            if (!host && networkWorldActiveCombatOwner() == kGuestPlayerId
                && networkWorldCombatTurnRevision() != endedTurn) {
                endedTurn = networkWorldCombatTurnRevision();
                if (smokeNativeCompanionHostility && isPartyMember(companion)) {
                    auto id = networkWorldFindEntity(companion);
                    if (!id.has_value() || !networkRuntimeSubmitCombatAttack(*id, HIT_MODE_PUNCH, HIT_LOCATION_UNCALLED)) return false;
                }
                networkRuntimeHandleCombatInput(KEY_SPACE);
            }
        }
        if ((host || sawCombat)
            && networkWorldPhase() == SessionPhase::Exploration
            && (host ? !companionCombatRunning : inven_right_hand(companion) != nullptr
                && item_w_curr_ammo(inven_right_hand(companion)) < initialAmmo
                && (!smokeNativeCompanionHostility || (critter_get_hits(companion) < initialCompanionHp
                    && critter_get_hits(networkWorldPlayerActor(kGuestPlayerId)) < initialGuestHp)))) break;
        renderPresent();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    companionCombatRunning = false;
    bool peerObserved = sawCombat && (smokeNativeCompanionHostility
        ? isPartyMember(companion) && companion->data.critter.combat.team
            == networkWorldPlayerActor(kGuestPlayerId)->data.critter.combat.team
            && inven_right_hand(companion) != nullptr
            && item_w_curr_ammo(inven_right_hand(companion)) < initialAmmo
            && critter_get_hits(networkWorldPlayerActor(kGuestPlayerId)) < initialGuestHp
            && critter_get_hits(companion) < initialCompanionHp
        : inven_right_hand(companion) != nullptr
            && item_w_curr_ammo(inven_right_hand(companion)) < initialAmmo);
    if (networkWorldPhase() != SessionPhase::Exploration
        || !(host ? companionCombatObserved : peerObserved)) {
        std::fprintf(stderr, "NATIVE_COMPANION_COMBAT_FAILED role=%s mode=%s phase=%d turns=%d observed=%d\n",
            host ? "host" : "guest", smokeNativeCompanionHostility ? "hostility" : "battle",
            static_cast<int>(networkWorldPhase()), companionCombatTurns, companionCombatObserved);
        return false;
    }
    if (host) {
        WorldSnapshot state;
        if (!networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), state)
            || !lobby.sendAuthoritativeState(state)) return false;
        EventSequence exit = state.lastIncludedEvent;
        auto acknowledgedAt = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (lobby.acknowledgedEvent(kGuestPlayerId).value < exit.value
            && std::chrono::steady_clock::now() < acknowledgedAt) {
            get_input();
            networkRuntimeBackgroundProcess();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (lobby.acknowledgedEvent(kGuestPlayerId).value < exit.value) return false;
        // Let the replica leave this combat fixture before recovery publishes
        // Ending; its loop must observe the intervening Exploration boundary.
        auto settledAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        while (std::chrono::steady_clock::now() < settledAt) {
            get_input();
            networkRuntimeBackgroundProcess();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }
    std::fprintf(stderr, "NATIVE_COMPANION_COMBAT_PASS role=%s mode=%s native_ai=1 bounded_fixture=1 ammo_before=%d ammo_after=%d hp=%d party=%d team=%d\n",
        host ? "host" : "guest", smokeNativeCompanionHostility ? "hostility" : "battle", initialAmmo,
        item_w_curr_ammo(inven_right_hand(companion)), critter_get_hits(companion), isPartyMember(companion),
        companion->data.critter.combat.team);
    return true;
}

static bool runNativeCompanionTravel(int pid)
{
    bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (host) {
        Object* guest = networkWorldPlayerActor(kGuestPlayerId);
        int tile = guest->tile;
        int elevation = guest->elevation;
        if (obj_move_to_tile(guest, tile, (elevation + 1) % ELEVATION_COUNT, nullptr) != 0) return false;
        {
            ScopedLocalPlayerBinding binding(guest);
            if (partyMemberSyncPosition() != 0) return false;
        }
        Object* companion = partyMemberFindObjFromPid(pid);
        bool followsHost = companion != nullptr && companion->elevation == networkWorldPlayerActor(kHostPlayerId)->elevation;
        if (obj_move_to_tile(guest, tile, elevation, nullptr) != 0 || !followsHost) return false;
        std::fprintf(stderr, "NATIVE_COMPANION_FLOOR_PASS shared_leader=host guest_floor_independent=1\n");
    }
    for (int map : { smokeNativeCompanionBattle ? MAP_CAVES : MAP_JUNKENT, MAP_SHADYW }) {
        bool approved = false;
        bool arrived = false;
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(25);
        while (std::chrono::steady_clock::now() < deadline && !networkRuntimeFailed()) {
            get_input();
            networkRuntimeBackgroundProcess();
            if (!approved && networkWorldPhase() == SessionPhase::Exploration) {
                if (host || networkWorldPendingWorldMapProposer().has_value())
                    approved = networkRuntimeRequestSharedModal(SharedModalKind::WorldMap, true);
            }
            if (host && !arrived && networkWorldPhase() == SessionPhase::Transition) {
                arrived = networkWorldFinishWorldMapTravel(WorldMapArrivalKind::City, 0, map);
                if (!arrived) return false;
            }
            if (map_data.field_34 == map && networkWorldPhase() == SessionPhase::Exploration
                && (host ? arrived : approved)) break;
            renderPresent();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        Object* companion = partyMemberFindObjFromPid(pid);
        if (map_data.field_34 != map || companion == nullptr || !isPartyMember(companion)) return false;
        if (host) {
            networkRuntimeBackgroundProcess();
            EventSequence arrival = lobby.latestAuthoritativeEvent();
            auto appliedAt = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (lobby.acknowledgedEvent(kGuestPlayerId).value < arrival.value
                && std::chrono::steady_clock::now() < appliedAt) {
                get_input();
                networkRuntimeBackgroundProcess();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            if (lobby.acknowledgedEvent(kGuestPlayerId).value < arrival.value) return false;
        }
        std::fprintf(stderr, "NATIVE_COMPANION_TRAVEL_PASS role=%s map=%d native_party_preserved=1\n", host ? "host" : "guest", map);
        if (map == MAP_CAVES && !runNativeCompanionCombat(pid)) return false;
    }
    return true;
}

static bool reportNativeCompanionReplicaAuthority(const char* stage)
{
    auto counts = engineExecutionProbeEnd();
    bool passed = counts.scriptProcedures == 0 && counts.combatAttacks == 0 && counts.randomDraws == 0;
    std::fprintf(stderr, "NATIVE_COMPANION_CLEANUP_AUTHORITY_%s role=guest stage=%s script=%u combat=%u random=%u\n",
        passed ? "PASS" : "FAIL", stage, counts.scriptProcedures, counts.combatAttacks, counts.randomDraws);
    return passed;
}

static bool runNativeCompanionSmoke()
{
    EntityId ianId;
    for (EntityId id : networkWorldDialogueSmokeTargets()) {
        Object* npc = networkWorldFindObject(id);
        if (npc != nullptr && std::strcmp(object_name(npc), "Ian") == 0) { ianId = id; break; }
    }
    Object* ian = networkWorldFindObject(ianId);
    if (ian == nullptr || isPartyMember(ian)) return false;
    if (partyMemberAdd(networkWorldPlayerActor(kHostPlayerId)) != -1
        || partyMemberAdd(networkWorldPlayerActor(kGuestPlayerId)) != -1) return false;
    bool host = launchOptions.mode == NetworkLaunchMode::Host;
    PlayerId local = host ? kHostPlayerId : kGuestPlayerId;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
    if (host) {
        if (!networkWorldMovePartyNearDialogueTarget(ianId)) return false;
        item_caps_adjust(networkWorldPlayerActor(*smokeNativeCompanion), 200);
        WorldSnapshot fixture;
        if (!networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), fixture)
            || !lobby.sendAuthoritativeState(fixture)) return false;
    }
    if (smokeNativeCompanionCleanup && !host) engineExecutionProbeBegin();
    bool submitted = false;
    int stage = 0;
    bool configuredWeapon = false;
    bool completedConversation = false;
    int equippedPid = -1;
    int savedPid = ian->pid;
    CharacterCreationSheet originalSheet = *lobby.localSheet();
    SessionId originalSession = bootstrap.sessionId();
    while (std::chrono::steady_clock::now() < deadline && !networkRuntimeFailed()) {
        get_input();
        networkRuntimeBackgroundProcess();
        if (!submitted && local == *smokeNativeCompanion
            && networkWorldPhase() == SessionPhase::Exploration
            && obj_dist(networkWorldPlayerActor(local), ian) <= 2) {
            submitted = networkRuntimeSubmitLocalTalk(ianId);
        }
        completedConversation = (host && networkRuntimeProcessPendingTalk()) || completedConversation;
        if (!host) gdialog_multiplayer_guest_process();
        if (host && completedConversation && networkWorldPhase() == SessionPhase::Exploration) {
            // Leave a real exploration boundary between native conversations.
            // Otherwise the driver can start another talk before the replica
            // returns from its parent window and observes dismissal/recruitment.
            auto settledAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            while (std::chrono::steady_clock::now() < settledAt) {
                get_input();
                networkRuntimeBackgroundProcess();
                renderPresent();
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        }
        if (networkWorldPhase() == SessionPhase::Exploration) {
            if ((stage == 0 || stage == 2) && isPartyMember(ian)) {
                ++stage;
                submitted = false;
                completedConversation = false;
                std::fprintf(stderr, "NATIVE_COMPANION_RECRUITED role=%s stage=%d pid=%d id=%d sid=%d humans_excluded=1\n",
                    host ? "host" : "guest", stage, ian->pid, ian->id, ian->sid);
            } else if (host && stage == 1 && isPartyMember(ian) && !configuredWeapon
                && completedConversation) {
                Object* weapon = inven_right_hand(ian);
                if (weapon == nullptr) {
                    // The dialogue requests drawing on the next battle, rather
                    // than drawing immediately. Prepare native gear separately
                    // for the travel/save fixture, using his existing inventory.
                    auto idleDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                    while (anim_busy(ian) && std::chrono::steady_clock::now() < idleDeadline) {
                        get_input();
                        networkRuntimeBackgroundProcess();
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                    if (anim_busy(ian)) return false;
                    weapon = ai_search_inven(ian, 0);
                    int result = weapon != nullptr ? inven_wield(ian, weapon, HAND_RIGHT) : -1;
                    if (result != 0) {
                        std::fprintf(stderr, "NATIVE_COMPANION_GEAR_FAILED weapon_pid=%d fid=%d busy=%d equipped=%d result=%d\n",
                            weapon != nullptr ? weapon->pid : -1, ian->fid, anim_busy(ian),
                            weapon != nullptr && inven_right_hand(ian) == weapon, result);
                        return false;
                    }
                }
                configuredWeapon = true;
                completedConversation = false;
                equippedPid = weapon->pid;
                submitted = false;
                std::fprintf(stderr, "NATIVE_COMPANION_EQUIPMENT_PASS role=host native_dialogue=1 native_gear_fixture=1 weapon_pid=%d\n", equippedPid);
            } else if (!host && stage == 1 && isPartyMember(ian) && !configuredWeapon
                && inven_right_hand(ian) != nullptr) {
                configuredWeapon = true;
                equippedPid = inven_right_hand(ian)->pid;
                submitted = false;
            } else if (stage == 1 && !isPartyMember(ian)) {
                ++stage;
                submitted = false;
                std::fprintf(stderr, "NATIVE_COMPANION_DISMISSED role=%s native_dialogue=1\n", host ? "host" : "guest");
                completedConversation = false;
            }
            if (stage == 3) break;
        }
        if (!host && networkWorldPhase() == SessionPhase::Ending) break;
        renderPresent();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (stage != 3 || !isPartyMember(ian) || smokeNativeCompanionNameFailed
        || !smokeNativeCompanionIntroName || !smokeNativeCompanionReplyName) {
        std::fprintf(stderr, "NATIVE_COMPANION_TALKER_NAME_RESULT_FAIL role=%s intro=%d reply=%d failed=%d stage=%d\n",
            host ? "host" : "guest", smokeNativeCompanionIntroName, smokeNativeCompanionReplyName, smokeNativeCompanionNameFailed, stage);
        return false;
    }
    if (smokeNativeCompanionCleanup) {
        // Recruitment can return while a player's native approach animation
        // is settling. Require an actual idle checkpoint before the fixture.
        auto readyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        bool ready = false;
        do {
            get_input();
            networkRuntimeBackgroundProcess();
            WorldSnapshot settled;
            EventSequence boundary = host ? lobby.latestAuthoritativeEvent() : lobby.lastAppliedEvent();
            ready = networkWorldCaptureAuthoritativeState(boundary, settled);
            if (ready) break;
            const auto& diagnostic = networkWorldLastSnapshotCaptureDiagnostic();
            if (diagnostic.failure != SnapshotCaptureFailure::BusyObject) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        } while (std::chrono::steady_clock::now() < readyDeadline && !networkRuntimeFailed());
        if (!ready) {
            const auto& diagnostic = networkWorldLastSnapshotCaptureDiagnostic();
            std::fprintf(stderr, "NATIVE_COMPANION_CLEANUP_FAIL sid_mode=preflight gate=idle_checkpoint reason=%d section=%s entity=%u\n",
                static_cast<int>(diagnostic.failure), diagnostic.section, diagnostic.entityId.value);
            return false;
        }
        std::fprintf(stderr, "NATIVE_COMPANION_CLEANUP_READY role=%s map=%d event=%llu native_capture=1\n",
            host ? "host" : "guest", map_data.field_34,
            static_cast<unsigned long long>((host ? lobby.latestAuthoritativeEvent() : lobby.lastAppliedEvent()).value));
        if (host && !networkWorldRunCompanionCleanupSmoke(ian)) return false;
    }
    if (!runNativeCompanionTravel(savedPid)) return false;
    ian = partyMemberFindObjFromPid(savedPid);
    if (smokeNativeCompanionHostility && !runNativeCompanionCombat(savedPid)) return false;
    Object* weapon = ian != nullptr ? inven_right_hand(ian) : nullptr;
    if (weapon == nullptr || (host && weapon->pid != equippedPid)) return false;
    equippedPid = weapon->pid;
    int companionCaps = item_caps_total(ian);
    int weaponQuantity = inven_pid_quantity_carried(ian, equippedPid);
    if (smokeNativeCompanionDeath) {
        if (host) critter_kill(ian, ANIM_FALL_BACK, true);
        auto deathDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
        bool observed = false;
        while (std::chrono::steady_clock::now() < deathDeadline && !networkRuntimeFailed()) {
            get_input();
            networkRuntimeBackgroundProcess();
            if (host) {
                WorldSnapshot state;
                if (networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), state))
                    observed = lobby.sendAuthoritativeState(state);
            } else observed = critter_is_dead(ian) && !isPartyMember(ian);
            if (observed) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (!observed || !critter_is_dead(ian) || isPartyMember(ian)
            || networkWorldPartyDefeated() || item_caps_total(ian) != companionCaps
            || inven_pid_quantity_carried(ian, equippedPid) != weaponQuantity) return false;
        std::fprintf(stderr, "NATIVE_COMPANION_DEATH_PASS role=%s humans_alive=1 corpse_resources_preserved=1\n", host ? "host" : "guest");
    }
    int companionHp = critter_get_hits(ian);
    int companionTeam = ian->data.critter.combat.team;
    Object* carriedWeapon = inven_pid_is_carried_ptr(ian, equippedPid);
    if (carriedWeapon == nullptr) return false;
    int companionAmmo = item_w_curr_ammo(carriedWeapon);
    if (!runLiveRecoverySmoke(originalSheet, originalSession)) return false;
    Object* recovered = partyMemberFindObjFromPid(savedPid);
    if (smokeNativeCompanionDeath) {
        for (Object* object = obj_find_first(); object != nullptr; object = obj_find_next())
            if (object->pid == savedPid && critter_is_dead(object)) { recovered = object; break; }
    }
    bool correctMembership = recovered != nullptr && (smokeNativeCompanionDeath
        ? critter_is_dead(recovered) && !isPartyMember(recovered) : isPartyMember(recovered));
    if (!correctMembership || recovered->pid != savedPid
        || (!smokeNativeCompanionDeath && (inven_right_hand(recovered) == nullptr
            || inven_right_hand(recovered)->pid != equippedPid))
        || inven_pid_quantity_carried(recovered, equippedPid) != weaponQuantity
        || item_caps_total(recovered) != companionCaps
        || critter_get_hits(recovered) != companionHp
        || recovered->data.critter.combat.team != companionTeam
        || inven_pid_is_carried_ptr(recovered, equippedPid) == nullptr
        || item_w_curr_ammo(inven_pid_is_carried_ptr(recovered, equippedPid)) != companionAmmo) {
        setStatus("MULTIPLAYER COMPANION RECOVERY FAILED: NATIVE MEMBERSHIP");
        return false;
    }
    if (smokeNativeCompanionCleanup) {
        Script* script = nullptr;
        bool hasOwnedScript = scr_ptr(recovered->sid, &script) == 0 && script->owner == recovered;
        bool validScriptState = host ? hasOwnedScript : recovered->sid == -1 || hasOwnedScript;
        if (smokeNativeCompanionDeath || !validScriptState) {
            std::fprintf(stderr, "NATIVE_COMPANION_CLEANUP_FAIL sid_mode=recovery gate=script_state role=%s sid=%d owned=%d\n",
                host ? "host" : "guest", recovered->sid, hasOwnedScript);
            return false;
        }
        if (!host) {
            if (!reportNativeCompanionReplicaAuthority("recovered_session")) return false;
        }
        std::fprintf(stderr, "NATIVE_COMPANION_CLEANUP_RECOVERY_PASS role=%s native_membership=1 script_owner=%d replica_script_absent=%d resources_exact=1 disk_load=1 reconnect=1\n",
            host ? "host" : "guest", hasOwnedScript, !host && recovered->sid == -1);
    }
    std::fprintf(stderr, "NATIVE_COMPANION_RECOVERY role=%s disk_load=1 reconnect=1 pid=%d id=%d sid=%d corpse=%d hp=%d team=%d ammo=%d caps=%d party=%d\n",
        host ? "host" : "guest", recovered->pid, recovered->id, recovered->sid, smokeNativeCompanionDeath,
        companionHp, companionTeam, companionAmmo, companionCaps, isPartyMember(recovered));
    std::fprintf(stdout, "MULTIPLAYER_SMOKE_TEST_PASS role=%s scenario=native-companion recruited=Ian native_membership=%d corpse=%d talker=%s\n",
        host ? "host" : "guest", !smokeNativeCompanionDeath, smokeNativeCompanionDeath,
        *smokeNativeCompanion == kHostPlayerId ? "host" : "guest");
    std::fflush(stdout);
    return true;
}

static bool runNativeStorySmoke()
{
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        register_begin(0);
        register_object_animate(networkWorldPlayerActor(kHostPlayerId), ANIM_STAND, -1);
        register_end();
        gmovie_play(MOVIE_VEXPLD, GAME_MOVIE_FADE_IN | GAME_MOVIE_FADE_OUT | GAME_MOVIE_PAUSE_MUSIC);
        gmovie_play(MOVIE_CATHEXP, GAME_MOVIE_FADE_IN | GAME_MOVIE_FADE_OUT | GAME_MOVIE_PAUSE_MUSIC);
        endgame_slideshow();
        std::fprintf(stderr, "NATIVE_STORY_PRE_FINALE active=%d revision=%llu quit=%d\n", networkWorldStory().active, static_cast<unsigned long long>(networkWorldStory().revision), game_user_wants_to_quit);
        endgame_movie();
        if (storyFailed || networkWorldStory().active || networkWorldStory().completed.size() != 2) return false;
        networkRuntimeEndHostSession();
    } else {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(35);
        while (std::chrono::steady_clock::now() < deadline && !networkRuntimeFailed()) {
            get_input();
            networkRuntimeProcessPendingStory();
            if (networkWorldPhase() == SessionPhase::Ending) break;
            renderPresent();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (playedStoryRevision != 4 || networkWorldPhase() != SessionPhase::Ending) return false;
    }
    std::fprintf(stdout, "MULTIPLAYER_SMOKE_TEST_PASS role=%s scenario=native-story revision=%llu actual_movies=2 settlement_slides=1 departure_credits=1\n",
        launchOptions.mode == NetworkLaunchMode::Host ? "host" : "guest",
        static_cast<unsigned long long>(networkWorldStory().revision));
    std::fflush(stdout);
    return true;
}

static bool reportNativeDenseSnapshot(const WorldSnapshot& snapshot, const char* stage)
{
    std::vector<std::uint8_t> bytes;
    auto error = encodeSnapshot(snapshot, bytes);
    auto digest = computeSnapshotDigest(snapshot);
    bool passed = error == SnapshotError::None && digest
        && snapshot.mapId == smokeNativeDenseMap && snapshot.actors.size() == 2;
    std::fprintf(stderr,
        "NATIVE_DENSE_SNAPSHOT_%s role=%s name=%s stage=%s map=%d phase=%d actors=%zu critters=%zu doors=%zu scenery=%zu items=%zu globals=%zu map_globals=%zu map_locals=%zu timers=%zu bytes=%zu encode_error=%d digest=%llu\n",
        passed ? "PASS" : "FAIL", launchOptions.mode == NetworkLaunchMode::Host ? "host" : "guest",
        smokeNativeDenseMapName.c_str(), stage, snapshot.mapId, static_cast<int>(snapshot.phase),
        snapshot.actors.size(), snapshot.critters.size(), snapshot.doors.size(), snapshot.scenery.size(), snapshot.items.size(),
        snapshot.gameGlobalVariables.size(), snapshot.mapGlobalVariables.size(), snapshot.mapLocalVariables.size(), snapshot.timedEvents.size(),
        bytes.size(), static_cast<int>(error), static_cast<unsigned long long>(digest.digest.overall));
    return passed;
}

static bool runNativeDenseMapArrival()
{
    bool host = launchOptions.mode == NetworkLaunchMode::Host;
    bool approved = false;
    bool arrived = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    while (std::chrono::steady_clock::now() < deadline && !networkRuntimeFailed()) {
        get_input();
        networkRuntimeBackgroundProcess();
        if (!approved && networkWorldPhase() == SessionPhase::Exploration
            && (host || networkWorldPendingWorldMapProposer().has_value())) {
            approved = networkRuntimeRequestSharedModal(SharedModalKind::WorldMap, true);
        }
        if (host && !arrived && networkWorldPhase() == SessionPhase::Transition) {
            // Dedicated test setup: select the installed map after both humans
            // approve departure. This does not complete its quests or routes.
            arrived = networkWorldFinishWorldMapTravel(WorldMapArrivalKind::City, 0, smokeNativeDenseMap);
            if (!arrived) break;
        }
        if (map_data.field_34 == smokeNativeDenseMap && networkWorldPhase() == SessionPhase::Exploration
            && (host ? arrived : approved)) break;
        renderPresent();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (map_data.field_34 != smokeNativeDenseMap || networkWorldPhase() != SessionPhase::Exploration) {
        std::fprintf(stderr, "NATIVE_DENSE_ARRIVAL_FAIL role=%s expected_map=%d actual_map=%d phase=%d approved=%d arrived=%d\n",
            host ? "host" : "guest", smokeNativeDenseMap, map_data.field_34, static_cast<int>(networkWorldPhase()), approved, arrived);
        return false;
    }
    WorldSnapshot native;
    auto captureDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!networkWorldCaptureAuthoritativeState(host ? lobby.latestAuthoritativeEvent() : lobby.lastAppliedEvent(), native)) {
        if (std::chrono::steady_clock::now() >= captureDeadline) {
            std::fprintf(stderr, "NATIVE_DENSE_ARRIVAL_FAIL role=%s gate=capture map=%d host_busy=%d guest_busy=%d\n",
                host ? "host" : "guest", smokeNativeDenseMap, anim_busy(networkWorldPlayerActor(kHostPlayerId)), anim_busy(networkWorldPlayerActor(kGuestPlayerId)));
            return false;
        }
        get_input();
        networkRuntimeBackgroundProcess();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (!reportNativeDenseSnapshot(native, "arrival")) return false;
    if (host) {
        // Preserve an unmodified native arrival in this isolated profile before
        // the standard recovery fixture adds its status/timer assertions.
        if (!SaveMultiplayerGameSlot(1) || !lobby.sendAuthoritativeState(native)) {
            std::fprintf(stderr, "NATIVE_DENSE_ARRIVAL_FAIL role=host gate=baseline_save_or_publish\n");
            return false;
        }
        std::fprintf(stderr, "NATIVE_DENSE_BASELINE_SAVE_PASS map=%d slot=2 isolated_profile=1\n", smokeNativeDenseMap);
        // The isolated driver writes this witness only after the guest has
        // captured and validated the actual native arrival on this map.
        auto readyDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        bool peerNativeReady = false;
        while (!peerNativeReady && std::chrono::steady_clock::now() < readyDeadline) {
            FILE* ready = std::fopen("dense-peer-native-ready", "rb");
            if (ready != nullptr) {
                int witnessedMap = -1;
                peerNativeReady = std::fscanf(ready, "%d", &witnessedMap) == 1
                    && witnessedMap == smokeNativeDenseMap;
                std::fclose(ready);
            }
            get_input();
            networkRuntimeBackgroundProcess();
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        if (!peerNativeReady) {
            std::fprintf(stderr, "NATIVE_DENSE_ARRIVAL_FAIL role=host gate=peer_native_ready map=%d\n", smokeNativeDenseMap);
            return false;
        }
        std::fprintf(stderr, "NATIVE_DENSE_PEER_NATIVE_READY_PASS map=%d driver_guest_capture_witness=1\n", smokeNativeDenseMap);
    }
    return true;
}

static bool runLiveRecoverySmoke(const CharacterCreationSheet& sheet,
    SessionId originalSessionId)
{
    if (!networkWorldPrepareRecoverySmokeTest()) {
        setStatus("MULTIPLAYER RECOVERY SMOKE FAILED: FIXTURE");
        return false;
    }

    auto endingDeadline = std::chrono::steady_clock::now()
        + std::chrono::seconds(15);
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        bool saved = smokeSavedSlot ? SaveMultiplayerGameSlot(0) : SaveMultiplayerRecoveryGame();
        bool activeLoadBlocked = !LoadMultiplayerGameSlot(0);
        if (!saved || !activeLoadBlocked || (!smokeSavedSlot && !MultiplayerRecoverySaveExists())) {
            setStatus("MULTIPLAYER RECOVERY SMOKE FAILED: HIDDEN SAVE");
            return false;
        }
        networkRuntimeEndHostSession();
    }
    while (std::chrono::steady_clock::now() < endingDeadline
        && networkWorldPhase() != SessionPhase::Ending) {
        networkRuntimeBackgroundProcess();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (networkWorldPhase() != SessionPhase::Ending) {
        setStatus("MULTIPLAYER RECOVERY SMOKE FAILED: SESSION END");
        return false;
    }
    // Give the peer time to consume the explicit Ending checkpoint before the
    // old TLS session is closed.
    auto closeAt = std::chrono::steady_clock::now()
        + std::chrono::milliseconds(500);
    while (std::chrono::steady_clock::now() < closeAt) {
        networkRuntimeBackgroundProcess();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (smokeNativeCompanionCleanup && launchOptions.mode == NetworkLaunchMode::Join
        && !reportNativeCompanionReplicaAuthority("initial_session")) return false;
    networkRuntimeStop();

    if (launchOptions.mode == NetworkLaunchMode::Join) {
        if (smokeNativeCompanion.has_value()) partyMemberClear();
        char baselineMap[] = "V13Ent.map";
        if (map_load(baselineMap) == -1) {
            setStatus("MULTIPLAYER RECOVERY SMOKE FAILED: GUEST BASELINE MAP");
            return false;
        }
    }
    // Rehashing the recovery patch tree can delay the host listener. Retry
    // only this fresh-session fixture bootstrap, within a fixed deadline.
    auto restartDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    bool restarted = networkRuntimeStart();
    while (!restarted && launchOptions.mode == NetworkLaunchMode::Join
        && std::chrono::steady_clock::now() < restartDeadline) {
        networkRuntimeStop();
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        restarted = networkRuntimeStart();
    }
    if (!restarted) {
        setStatus("MULTIPLAYER RECOVERY SMOKE FAILED: SESSION RESTART");
        return false;
    }

    bool submitted = false;
    bool recoveryLoaded = false;
    if (smokeSavedSlot && launchOptions.mode == NetworkLaunchMode::Host) {
        const char* sidecarPath = "SAVEGAME\\SLOT01\\MULTI.DAT";
        DB_FILE* stream = db_fopen(sidecarPath, "rb");
        long size = stream != nullptr ? db_filelength(stream) : -1;
        std::vector<std::uint8_t> bytes;
        bool read = size > 0 && static_cast<std::size_t>(size) <= kMultiplayerSaveMaximumSize;
        if (read) {
            bytes.resize(static_cast<std::size_t>(size));
            read = db_fread(bytes.data(), 1, bytes.size(), stream) == bytes.size();
        }
        if (stream != nullptr) db_fclose(stream);
        if (!read) return false;
        auto writeSidecar = [&](const std::vector<std::uint8_t>& contents) {
            DB_FILE* output = db_fopen(sidecarPath, "wb");
            if (output == nullptr) return false;
            bool written = db_fwrite(contents.data(), 1, contents.size(), output) == contents.size();
            return db_fclose(output) == 0 && written;
        };
        Object* originalActor = obj_dude;
        CritterObjectData originalState = obj_dude->data.critter;
        int originalTile = obj_dude->tile;
        int originalTime = game_time();
        auto corrupt = bytes;
        corrupt[0] ^= 0xFF;
        bool rejected = writeSidecar(corrupt) && !LoadMultiplayerGameSlot(0);
        bool restored = writeSidecar(bytes);
        if (!rejected || !restored || obj_dude != originalActor
            || obj_dude->tile != originalTile || game_time() != originalTime
            || std::memcmp(&obj_dude->data.critter, &originalState, sizeof(originalState)) != 0) {
            setStatus("MULTIPLAYER SAVED SLOT SMOKE FAILED: CORRUPT PREFLIGHT MUTATED WORLD");
            return false;
        }
        std::fprintf(stdout, "MULTIPLAYER_SAVED_SLOT_PREFLIGHT_PASS active_reload_blocked=1 corrupt_metadata_blocked=1 native_state_preserved=1\n");
        std::fflush(stdout);
        recoveryLoaded = LoadMultiplayerGameSlot(0)
            && networkRuntimePrepareLoadedSaveLobby();
        if (!recoveryLoaded) return false;
        // This is the same path as main-menu Load, before the guest has chosen
        // a lobby character. startLobby submits the staged placeholder later.
        submitted = true;
    }
    bool entered = false;
    bool restoredStateVerified = false;
    bool reconnectStarted = false;
    bool sawRecoveryDisconnect = false;
    bool knockoutReconnectVerified = false;
    auto verifiedAt = std::chrono::steady_clock::time_point {};
    auto deadline = std::chrono::steady_clock::now()
        + std::chrono::seconds(45);
    while (std::chrono::steady_clock::now() < deadline) {
        networkRuntimeBackgroundProcess();
        if (lobbyStarted && !submitted
            && lobby.state() == NetworkLobbyState::Waiting) {
            pendingLocalSheet = sheet;
            if (lobby.submitLocalSheet(sheet) != CharacterLobbyError::None) {
                break;
            }
            submitted = true;
            reportLobbyStatus();
        }
        if (lobbyStarted && lobby.state() == NetworkLobbyState::Ready) {
            if (!lobby.startRequested()) {
                if (launchOptions.mode == NetworkLaunchMode::Host
                    && !networkRuntimeRequestStart()) {
                    break;
                }
            } else if (!entered) {
                if (launchOptions.mode == NetworkLaunchMode::Host
                    && !recoveryLoaded) {
                    recoveryLoaded = smokeSavedSlot ? LoadMultiplayerGameSlot(0) : LoadMultiplayerRecoveryGame();
                    if (!recoveryLoaded) break;
                }
                entered = networkRuntimeEnterWorld();
                if (!entered) break;
                // The explicit single-player baseline map load above happens
                // between sessions. Measure the resumed active replica.
                if (smokeNativeCompanionCleanup && launchOptions.mode == NetworkLaunchMode::Join)
                    engineExecutionProbeBegin();
            }
        }

        if (entered && !restoredStateVerified && networkWorldVerifyRecoverySmokeTest()
            && map_data.field_34 == (smokeNativeDenseMap >= 0 ? smokeNativeDenseMap : MAP_SHADYW)) {
            restoredStateVerified = true;
            verifiedAt = std::chrono::steady_clock::now();
        }
        if (entered && restoredStateVerified && !knockoutReconnectVerified) {
            if (launchOptions.mode == NetworkLaunchMode::Join && !reconnectStarted) {
                if (!lobby.disconnectForReconnect()) break;
                reconnectStarted = true;
                nextReconnectAttempt = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            }
            sawRecoveryDisconnect |= lobby.state() == NetworkLobbyState::Disconnected;
            bool reconnected = launchOptions.mode == NetworkLaunchMode::Host
                ? sawRecoveryDisconnect : reconnectStarted;
            if (reconnected && lobby.state() == NetworkLobbyState::Ready && !lobby.recoveryInProgress()
                && (launchOptions.mode == NetworkLaunchMode::Host || replicaWorldReady)
                && networkWorldVerifyRecoverySmokeTest()) {
                knockoutReconnectVerified = true;
                verifiedAt = std::chrono::steady_clock::now();
                std::fprintf(stdout, "KNOCKOUT_RECOVERY_PASS role=%s disk_load=1 reconnect=1 still_incapacitated=1 timer_exact=1\n",
                    launchOptions.mode == NetworkLaunchMode::Host ? "host" : "guest");
                std::fflush(stdout);
            }
        }
        if (entered && restoredStateVerified && knockoutReconnectVerified) {
            // Compare the same applied checkpoint, rather than letting the
            // guest exit before the resumed host's facing event is published.
            // Ending freezes that boundary and supplies a native apply ack.
            if (launchOptions.mode == NetworkLaunchMode::Host
                && networkWorldPhase() != SessionPhase::Ending
                && std::chrono::steady_clock::now() - verifiedAt >= std::chrono::seconds(2)) {
                networkRuntimeEndHostSession();
            }
            if (networkWorldPhase() == SessionPhase::Ending
                && (launchOptions.mode == NetworkLaunchMode::Join
                    || lobby.acknowledgedEndingPhaseRevision() == networkWorldPhaseRevision())) {
                WorldSnapshot snapshot;
                SnapshotDigestResult digest;
                bool captured = networkWorldCaptureAuthoritativeState(
                    launchOptions.mode == NetworkLaunchMode::Host
                        ? lobby.latestAuthoritativeEvent()
                        : lobby.lastAppliedEvent(), snapshot);
                if (!captured || !(digest = computeSnapshotDigest(snapshot))) {
                    break;
                }
                if (smokeNativeDenseMap >= 0 && !reportNativeDenseSnapshot(snapshot, "recovered")) return false;
                std::fprintf(stderr,
                    "RECOVERY_SECTION_DIGEST event=%llu phase=%d revision=%u time=%d session=%llu actors=%llu critters=%llu doors=%llu scenery=%llu items=%llu globals=%llu mapvars=%llu timers=%llu worldmap=%llu\n",
                    static_cast<unsigned long long>(snapshot.lastIncludedEvent.value),
                    static_cast<int>(snapshot.phase), snapshot.phaseRevision, snapshot.gameTime,
                    static_cast<unsigned long long>(digest.digest.session),
                    static_cast<unsigned long long>(digest.digest.actors),
                    static_cast<unsigned long long>(digest.digest.critters),
                    static_cast<unsigned long long>(digest.digest.doors),
                    static_cast<unsigned long long>(digest.digest.scenery),
                    static_cast<unsigned long long>(digest.digest.items),
                    static_cast<unsigned long long>(digest.digest.globals),
                    static_cast<unsigned long long>(digest.digest.mapVariables),
                    static_cast<unsigned long long>(digest.digest.timedEvents),
                    static_cast<unsigned long long>(digest.digest.worldMap));
                std::vector<std::uint8_t> encodedSnapshot;
                if (encodeSnapshot(snapshot, encodedSnapshot) == SnapshotError::None) {
                    FILE* diagnostic = std::fopen("recovery-smoke-snapshot.bin", "wb");
                    if (diagnostic != nullptr) {
                        std::fwrite(encodedSnapshot.data(), 1, encodedSnapshot.size(), diagnostic);
                        std::fclose(diagnostic);
                    }
                }
                std::fprintf(stdout,
                    "MULTIPLAYER_RECOVERY_SMOKE_PASS role=%s old_session=%llu new_session=%llu map=%d saved_slot=%d host_hp=17 host_poison=7 host_radiation=11 host_crippled=1 caps=7 activity=1 digest=%llu\n",
                    launchOptions.mode == NetworkLaunchMode::Host ? "host" : "guest",
                    static_cast<unsigned long long>(originalSessionId.value),
                    static_cast<unsigned long long>(bootstrap.sessionId().value),
                    map_data.field_34,
                    smokeSavedSlot,
                    static_cast<unsigned long long>(digest.digest.overall));
                std::fflush(stdout);
                return true;
            }
        }
        if (networkRuntimeFailed()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    setStatus("MULTIPLAYER RECOVERY SMOKE FAILED: RESUME");
    return false;
}

static std::uint64_t rosterInventoryFingerprint(Object* actor)
{
    std::uint64_t digest = kFnvOffsetBasis;
    auto visit = [&](auto&& self, Object* holder) -> bool {
        hashUInt64(digest, holder->data.inventory.length);
        for (int index = 0; index < holder->data.inventory.length; ++index) {
            const auto& entry = holder->data.inventory.items[index];
            ItemDescriptor descriptor;
            if (!networkWorldDescribeItem(entry.item, descriptor)) return false;
            hashUInt64(digest, static_cast<std::uint64_t>(entry.quantity));
            hashUInt64(digest, static_cast<std::uint64_t>(descriptor.pid));
            hashUInt64(digest, static_cast<std::uint64_t>(descriptor.extendedFlags));
            hashUInt64(digest, static_cast<std::uint64_t>(descriptor.data0));
            hashUInt64(digest, static_cast<std::uint64_t>(descriptor.data1));
            if (!self(self, entry.item)) return false;
        }
        return true;
    };
    return actor != nullptr && visit(visit, actor) ? digest : 0;
}

static bool readRosterSmokeSave(MultiplayerSaveSidecar& sidecar)
{
    DB_FILE* stream = db_fopen("SAVEGAME\\SLOT01\\MULTI.DAT", "rb");
    if (stream == nullptr) return false;
    const int length = db_filelength(stream);
    if (length <= 0 || static_cast<std::size_t>(length) > kMultiplayerSaveMaximumSize) {
        db_fclose(stream);
        return false;
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(length));
    const bool read = db_fread(bytes.data(), 1, bytes.size(), stream) == bytes.size();
    db_fclose(stream);
    auto decoded = decodeMultiplayerSave(bytes);
    if (!read || !decoded || validateNativeMultiplayerSave(decoded.sidecar, configuredPlayers) != MultiplayerSaveError::None) return false;
    sidecar = std::move(decoded.sidecar);
    return true;
}

static bool reportRosterSmokeSavedState(const char* stage)
{
    std::vector<QueueEventState> timers;
    if (!queue_capture_state(timers)) return false;
    for (PlayerId id : networkWorldPlayerIds()) {
        if (id == kHostPlayerId) continue;
        Object* actor = networkWorldPlayerActor(id);
        int deadline = 0;
        int matchingTimers = 0;
        for (const auto& timer : timers) {
            if (timer.owner == actor && timer.eventType == EVENT_TYPE_POISON) {
                deadline = timer.time;
                ++matchingTimers;
            }
        }
        auto fingerprint = rosterInventoryFingerprint(actor);
        if (actor == nullptr || fingerprint == 0 || matchingTimers != 1 || deadline <= game_time()) return false;
        std::fprintf(stderr, "NATIVE_ROSTER_SAVED_STATE stage=%s player=%u inventory=%llu hp=%d poison=%d radiation=%d timer=%d\n",
            stage, id.value, static_cast<unsigned long long>(fingerprint), critter_get_hits(actor),
            actor->data.critter.poison, actor->data.critter.radiation, deadline);
    }
    return true;
}

static int rosterTradeItemQuantity(Object* actor)
{
    int quantity = 0;
    if (actor != nullptr) {
        for (int index = 0; index < actor->data.inventory.length; ++index) {
            const auto& entry = actor->data.inventory.items[index];
            if (entry.item->pid == PROTO_ID_STIMPACK) quantity += entry.quantity;
        }
    }
    return quantity;
}

static bool submitRosterTradeSmoke(const DirectTradeCommand& command, CommandStatus expected)
{
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (!host) rosterTradeSmoke.results.push_back({ lobby.nextLocalCommandSequence(), command.action, expected });
    const bool accepted = networkRuntimeSubmitDirectTrade(command);
    if ((!host && !accepted) || (host && accepted != (expected == CommandStatus::Accepted))) {
        rosterTradeSmoke.failed = true;
        return false;
    }
    return true;
}

static bool tickRosterTradeSmoke(bool hostMayPrepare)
{
    auto& smoke = rosterTradeSmoke;
    if (smoke.failed || smoke.completed) return !smoke.failed;
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    const auto local = networkRuntimePresentedPlayerId();
    Object* first = networkWorldPlayerActor(PlayerId { 3 });
    Object* second = networkWorldPlayerActor(PlayerId { 4 });
    if (first == nullptr || second == nullptr) return true;
    if (smoke.observerInventories[0] == 0) {
        for (unsigned index = 0; index < 2; ++index) {
            Object* observer = networkWorldPlayerActor(PlayerId { index + 1 });
            smoke.observerInventories[index] = rosterInventoryFingerprint(observer);
            smoke.observerCaps[index] = item_caps_total(observer);
        }
    }
    if (host && hostMayPrepare && !smoke.prepared) {
        if (anim_busy(first) != 0 || anim_busy(second) != 0) return true;
        if (obj_dist(first, second) != 1) {
            int adjacent = -1;
            for (int rotation = 0; rotation < ROTATION_COUNT; ++rotation) {
                int candidate = tile_num_in_direction(first->tile, rotation, 1);
                if (hexGridTileIsValid(candidate)
                    && obj_blocking_at(second, candidate, first->elevation) == nullptr) {
                    adjacent = candidate;
                    break;
                }
            }
            if (adjacent == -1 || obj_move_to_tile(second, adjacent, first->elevation, nullptr) == -1) return false;
        }
        for (Object* actor : { first, second }) {
            InventoryItem* stack = nullptr;
            for (int index = 0; index < actor->data.inventory.length; ++index) {
                auto& entry = actor->data.inventory.items[index];
                if (entry.item->pid != PROTO_ID_STIMPACK) continue;
                if (stack != nullptr) return false;
                stack = &entry;
            }
            Object* item = stack != nullptr ? stack->item : nullptr;
            if (stack != nullptr) stack->quantity = 3;
            else if (obj_pid_new(&item, PROTO_ID_STIMPACK) == -1
                || obj_disconnect(item, nullptr) == -1 || item_add_force(actor, item, 3) != 0) return false;
            if (!networkWorldEnsureItemRegistered(item).has_value()
                || item_caps_adjust(actor, 10 - item_caps_total(actor)) != 0) return false;
        }
        smoke.prepared = true;
    }
    if (host && smoke.prepared && !smoke.published) {
        WorldSnapshot prepared;
        if (!captureRuntimeCheckpoint(lobby.latestAuthoritativeEvent(), prepared)) return true;
        if (!lobby.sendAuthoritativeState(prepared)) return false;
        smoke.published = true;
        std::fprintf(stderr, "NATIVE_ROSTER_TRADE_PREPARED players=4 first=3 second=4 caps=20 items=6 adjacent=1\n");
    }
    auto trade = networkWorldDirectTradeState();
    if (!host && local == PlayerId { 3 } && !smoke.began && !trade.has_value()
        && networkWorldPhase() == SessionPhase::Exploration && item_caps_total(first) == 10
        && item_caps_total(second) == 10 && rosterTradeItemQuantity(first) == 3
        && rosterTradeItemQuantity(second) == 3 && obj_dist(first, second) == 1) {
        auto target = networkWorldFindEntity(second);
        if (!target.has_value()) return false;
        DirectTradeCommand begin;
        begin.action = DirectTradeAction::Begin;
        begin.tradeId = nextDirectTradeId++;
        begin.otherPlayerId = PlayerId { 4 };
        begin.otherActorId = *target;
        if (!submitRosterTradeSmoke(begin, CommandStatus::Accepted)) return false;
        smoke.began = true;
    }
    if (trade.has_value() && trade->status == DirectTradeStatus::Negotiating) {
        if (trade->participants[0].playerId != PlayerId { 3 }
            || trade->participants[1].playerId != PlayerId { 4 }) return false;
        if (local.value <= 2 && !smoke.observerSubmitted && trade->revision == 1) {
            for (auto action : { DirectTradeAction::SetOffer, DirectTradeAction::Confirm, DirectTradeAction::Cancel }) {
                DirectTradeCommand foreign;
                foreign.action = action;
                foreign.tradeId = trade->tradeId;
                foreign.revision = trade->revision;
                if (!submitRosterTradeSmoke(foreign, CommandStatus::Rejected)) return false;
            }
            smoke.observerSubmitted = true;
        }
        if (!host && local == PlayerId { 2 } && smoke.observerSubmitted && !smoke.observerReported
            && smoke.results.size() == 3
            && std::all_of(smoke.results.begin(), smoke.results.end(), [](const auto& result) { return result.received; })) {
            if (!lobby.sendChatMessage("Trade observers are ready")) return false;
            smoke.observerReported = true;
        }
        const unsigned foreignActions = (1u << static_cast<unsigned>(DirectTradeAction::SetOffer))
            | (1u << static_cast<unsigned>(DirectTradeAction::Confirm))
            | (1u << static_cast<unsigned>(DirectTradeAction::Cancel));
        if (host && smoke.observersReady && !smoke.offersAllowed) {
            if (trade->revision != 1 || smoke.rejected[1] != 3 || smoke.rejected[2] != 3
                || smoke.rejectionActions[1] != foreignActions || smoke.rejectionActions[2] != foreignActions
                || trade->participants[0].confirmedRevision.has_value() || trade->participants[1].confirmedRevision.has_value()
                || !trade->participants[0].offer.items.empty() || !trade->participants[1].offer.items.empty()
                || trade->participants[0].offer.caps != 0 || trade->participants[1].offer.caps != 0) return false;
            if (!lobby.sendChatMessage("Trade offers may proceed")) return false;
            smoke.offersAllowed = true;
            std::fprintf(stderr, "NATIVE_ROSTER_TRADE_OBSERVERS_PASS players=1,2 rejections=6 revision_held=1 offers_held=1 confirmations_held=1\n");
        }
        if (!host && local.value >= 3 && !smoke.offered
            && ((local.value == 3 && smoke.offersAllowed && trade->revision == 1)
                || (local.value == 4 && trade->revision == 2))) {
            Object* actor = local.value == 3 ? first : second;
            DirectTradeCommand offer;
            offer.action = DirectTradeAction::SetOffer;
            offer.tradeId = trade->tradeId;
            offer.revision = trade->revision;
            offer.offer.caps = local.value == 3 ? 2 : 5;
            for (int index = 0; index < actor->data.inventory.length; ++index) {
                Object* item = actor->data.inventory.items[index].item;
                if (item->pid == PROTO_ID_STIMPACK) {
                    auto registered = networkWorldFindEntity(item);
                    if (!registered.has_value()) return false;
                    offer.offer.items.push_back({ *registered, local.value == 3 ? 1u : 2u });
                    break;
                }
            }
            if (offer.offer.items.empty() || !submitRosterTradeSmoke(offer, CommandStatus::Accepted)) return false;
            smoke.offered = true;
        }
        if (!host && local.value >= 3 && smoke.offered && !smoke.confirmed && trade->revision == 3
            && (local.value == 3 || trade->participants[0].confirmedRevision == 3)) {
            DirectTradeCommand confirm;
            confirm.action = DirectTradeAction::Confirm;
            confirm.tradeId = trade->tradeId;
            confirm.revision = trade->revision;
            if (!submitRosterTradeSmoke(confirm, CommandStatus::Accepted)) return false;
            smoke.confirmed = true;
        }
    }
    if (networkWorldPhase() == SessionPhase::Exploration && item_caps_total(first) == 13
        && item_caps_total(second) == 7 && rosterTradeItemQuantity(first) == 4 && rosterTradeItemQuantity(second) == 2) {
        for (unsigned index = 0; index < 2; ++index) {
            Object* observer = networkWorldPlayerActor(PlayerId { index + 1 });
            if (rosterInventoryFingerprint(observer) != smoke.observerInventories[index]
                || item_caps_total(observer) != smoke.observerCaps[index]) return false;
        }
        if (host) {
            if (smoke.accepted[3] != 3 || smoke.accepted[4] != 2
                || smoke.accepted[1] != 0 || smoke.accepted[2] != 0
                || smoke.rejected[1] != 3 || smoke.rejected[2] != 3) return false;
            for (unsigned id = 2; id <= 4; ++id)
                if (lobby.acknowledgedEvent(PlayerId { id }).value < lobby.latestAuthoritativeEvent().value) return true;
        } else {
            const std::size_t expected = local.value == 4 ? 2 : 3;
            if (smoke.results.size() != expected
                || !std::all_of(smoke.results.begin(), smoke.results.end(), [](const auto& result) { return result.received; })) return true;
        }
        smoke.completed = true;
        std::fprintf(stderr, "NATIVE_ROSTER_TRADE_PASS player=%u first=3 second=4 caps3=13 caps4=7 items3=4 items4=2 caps_conserved=20 items_conserved=6 observers_unchanged=1 targeted_results=%zu authenticated_streams=1 native_executor=1\n",
            local.value, smoke.results.size());
    }
    return !smoke.failed;
}

static bool tickRosterRewardSmoke(bool hostMayAward)
{
    auto& smoke = rosterRewardSmoke;
    if (smoke.failed || smoke.completed) return !smoke.failed;
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (!host && (lobby.state() != NetworkLobbyState::Ready || lobby.recoveryInProgress() || !replicaWorldReady)) return true;
    const auto local = networkRuntimePresentedPlayerId();
    if (!smoke.baselineCaptured) {
        for (unsigned id = 1; id <= 4; ++id) {
            Object* actor = networkWorldPlayerActor(PlayerId { id });
            auto* player = playerStateForActor(actor);
            if (player == nullptr) return true;
            if (player->build.experience != 0 || player->build.level != 1
                || player->build.unspentSkillPoints != 0 || stat_get_base(actor, STAT_INTELLIGENCE) != 5)
                return false;
            smoke.initialHitPointBonus[id] = player->build.bonusStats[STAT_MAXIMUM_HIT_POINTS];
        }
        smoke.baselineCaptured = true;
    }
    if (!host && !smoke.replicaChecked) {
        std::vector<CharacterBuild> previous;
        for (unsigned id = 1; id <= 4; ++id)
            previous.push_back(playerStateForActor(networkWorldPlayerActor(PlayerId { id }))->build);
        if (stat_pc_add_party_experience(999999) != 0) return false;
        for (unsigned id = 1; id <= 4; ++id)
            if (playerStateForActor(networkWorldPlayerActor(PlayerId { id }))->build != previous[id - 1]) return false;
        if (!lobby.sendChatMessage("Party reward replicas are ready")) return false;
        smoke.replicaChecked = true;
        std::fprintf(stderr, "NATIVE_ROSTER_REWARD_REPLICA_PASS player=%u attempted=999999 all_builds_unchanged=1 party_entry_point=1\n", local.value);
    }
    bool peersApplied = true;
    if (host) {
        for (unsigned id = 2; id <= 4; ++id)
            peersApplied = peersApplied && lobby.acknowledgedEvent(PlayerId { id }).value >= lobby.latestAuthoritativeEvent().value;
        const bool replicasReady = smoke.replicasReady[2] && smoke.replicasReady[3] && smoke.replicasReady[4];
        if (hostMayAward && replicasReady && smoke.awardsIssued == 0) {
            if (stat_pc_add_party_experience(1101) != 0) return false;
            smoke.awardsIssued = 1;
            return true;
        }
        if (hostMayAward && smoke.awardsIssued == 1 && smoke.eventsSeen == 1 && peersApplied) {
            for (unsigned id = 1; id <= 4; ++id) {
                const auto& build = playerStateForActor(networkWorldPlayerActor(PlayerId { id }))->build;
                if (build.experience != 1101 || build.level != 2 || build.unspentSkillPoints != 15) return false;
            }
            if (stat_pc_add_party_experience(125) != 0) return false;
            smoke.awardsIssued = 2;
            return true;
        }
    }
    if (smoke.eventsSeen != 2 || smoke.eventAmount != 1226 || (host && !peersApplied)) return !smoke.failed;
    for (unsigned id = 1; id <= 4; ++id) {
        Object* actor = networkWorldPlayerActor(PlayerId { id });
        auto* player = playerStateForActor(actor);
        const auto& build = player->build;
        // The event attributes the host's award; the following complete state
        // carries the native level-up results, without running those rules twice.
        if (build.experience != 1226) return true;
        ScopedActingPlayerContext acting(*player, actor);
        if (build.level != 2 || build.processedLevel != 2 || build.unspentSkillPoints != 15
            || build.pendingPerks != 0
            || build.bonusStats[STAT_MAXIMUM_HIT_POINTS] != smoke.initialHitPointBonus[id] + 4
            || stat_pc_get(PC_STAT_EXPERIENCE) != 1226 || stat_pc_get(PC_STAT_LEVEL) != 2
            || stat_pc_get(PC_STAT_UNSPENT_SKILL_POINTS) != 15) return false;
        std::fprintf(stderr, "NATIVE_ROSTER_REWARD_BUILD observer=%u player=%u xp=1226 level=2 skill_points=15 hp_bonus_delta=4 native_context=1\n", local.value, id);
    }
    smoke.completed = true;
    std::fprintf(stderr, "NATIVE_ROSTER_REWARD_PASS player=%u players=4 awards=2 amount_each=1226 party_xp_total=4904 native_level=2 skill_points=15 full_reward_policy=1 replicated_events=2 guest_award_ignored=%d\n",
        local.value, !host && smoke.replicaChecked);
    return !smoke.failed;
}

static bool tickRosterDialogueVoteSmoke()
{
    auto& smoke = rosterDialogueSmoke;
    if (smoke.failed || smoke.completed || !networkWorldActive()) return !smoke.failed;
    const auto* presentation = networkWorldDialoguePresentation();
    if (networkWorldPhase() != SessionPhase::Dialogue || presentation == nullptr || !dialog_active()) return true;
    auto talkerId = networkWorldFindEntity(networkWorldPlayerActor(PlayerId { smokeRosterDialogueProposer }));
    if (!talkerId.has_value() || presentation->actorId != *talkerId || presentation->targetId != smoke.target
        || presentation->options.empty()) return false;
    if (presentation->revision == smoke.lastVotedRevision) return true;
    if (smoke.votesSubmitted >= 10) return false;
    const auto local = networkRuntimePresentedPlayerId();
    if (!smoke.nativeUi) {
        smoke.nativeUi = true;
        std::fprintf(stderr, "NATIVE_ROSTER_DIALOGUE_UI player=%u proposer=%u native_window=1\n", local.value, smokeRosterDialogueProposer);
    }
    const auto* talker = playerStateForActor(networkWorldPlayerActor(PlayerId { smokeRosterDialogueProposer }));
    if (talker == nullptr) return false;
    if (presentation->options.size() == 1 && local.value != 4
        && smoke.continuationObservedRevision != presentation->revision) return true;
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        std::fprintf(stderr, "NATIVE_ROSTER_DIALOGUE_REPLY revision=%llu text=%s\n",
            static_cast<unsigned long long>(presentation->revision), presentation->reply.c_str());
        for (std::size_t index = 0; index < presentation->options.size(); ++index)
            std::fprintf(stderr, "NATIVE_ROSTER_DIALOGUE_OPTION revision=%llu index=%zu text=%s\n",
                static_cast<unsigned long long>(presentation->revision), index, presentation->options[index].c_str());
    }
    auto correctName = [&](const std::string& text) {
        if (text.find(talker->name) == std::string::npos) return false;
        for (unsigned id = 1; id <= 4; ++id) {
            if (id == smokeRosterDialogueProposer) continue;
            auto* other = playerStateForActor(networkWorldPlayerActor(PlayerId { id }));
            if (other == nullptr || text.find(other->name) != std::string::npos) return false;
        }
        return true;
    };
    std::uint8_t desired = static_cast<std::uint8_t>(presentation->options.size() - 1);
    bool intro = false;
    const bool needsIntroduction = !smoke.introName;
    for (std::size_t index = 0; index < presentation->options.size(); ++index) {
        if (presentation->options[index].find("I'm Roster Player ") == std::string::npos) continue;
        if (!correctName(presentation->options[index])) return false;
        smoke.introName = true;
        if (needsIntroduction) {
            intro = true;
            desired = static_cast<std::uint8_t>(index);
        }
        break;
    }
    if (presentation->reply.rfind("So, ", 0) == 0 || presentation->reply.rfind("What can I do for you, ", 0) == 0) {
        if (!correctName(presentation->reply)) return false;
        smoke.replyName = true;
    }
    if (!intro) {
        for (const char* phrase : { "nothing", "thanks", "goodbye", "bye", "never mind", "sorry to hear", "what do you do" }) {
            bool found = false;
            for (std::size_t index = 0; index < presentation->options.size(); ++index) {
                std::string option = presentation->options[index];
                std::transform(option.begin(), option.end(), option.begin(), [](unsigned char ch) { return std::tolower(ch); });
                if (option.find(phrase) == std::string::npos) continue;
                desired = static_cast<std::uint8_t>(index);
                found = true;
                break;
            }
            if (found) break;
        }
    }
    auto& round = rosterDialogueRound(presentation->revision);
    round.desired = desired;
    round.continuation = presentation->options.size() == 1;
    // A single native [More] choice settles at three votes. Player 4 observes
    // it without racing a fourth command against the resolved presentation.
    smoke.lastVotedRevision = presentation->revision;
    if (round.continuation && local.value == 4) {
        smoke.continuationObservedRevision = presentation->revision;
        return lobby.sendChatMessage("Roster dialogue continuation " + std::to_string(presentation->revision));
    }
    if (launchOptions.mode == NetworkLaunchMode::Host)
        std::fprintf(stderr, "NATIVE_ROSTER_DIALOGUE_BRANCH revision=%llu intro_name=%d reply_name=%d desired=%u text=%s\n",
            static_cast<unsigned long long>(presentation->revision), smoke.introName, smoke.replyName,
            desired, presentation->options[desired].c_str());
    const auto option = local.value >= 3 ? desired
        : static_cast<std::uint8_t>((desired + 1) % presentation->options.size());
    const auto revision = presentation->revision;
    smoke.lastVotedRevision = revision;
    if (launchOptions.mode == NetworkLaunchMode::Join) smoke.pendingResults.push_back(lobby.nextLocalCommandSequence());
    if (!networkRuntimeSubmitDialogueVote(revision, option)) return false;
    ++smoke.votesSubmitted;
    std::fprintf(stderr, "NATIVE_ROSTER_DIALOGUE_VOTE player=%u proposer=%u revision=%llu option=%u desired=%u native_ui=1 authenticated_command=1\n",
        local.value, smokeRosterDialogueProposer, static_cast<unsigned long long>(revision), option, desired);
    return true;
}

static bool tickRosterDialogueSmoke(bool hostMayPrepare)
{
    auto& smoke = rosterDialogueSmoke;
    if (smoke.failed || smoke.completed) return !smoke.failed;
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (!host && (lobby.state() != NetworkLobbyState::Ready || lobby.recoveryInProgress() || !replicaWorldReady)) return true;
    if (!isValid(smoke.target)) {
        for (EntityId id : networkWorldDialogueSmokeTargets()) {
            Object* candidate = networkWorldFindObject(id);
            if (candidate != nullptr && std::strcmp(object_name(candidate), "Ian") == 0) { smoke.target = id; break; }
        }
        if (!isValid(smoke.target)) return false;
    }
    if (host && hostMayPrepare && !smoke.prepared) {
        if (networkWorldPhase() != SessionPhase::Exploration || !networkWorldMovePartyNearDialogueTarget(smoke.target)) return false;
        smoke.prepared = true;
    }
    if (host && smoke.prepared && !smoke.published) {
        WorldSnapshot prepared;
        if (!captureRuntimeCheckpoint(lobby.latestAuthoritativeEvent(), prepared)) return true;
        if (!lobby.sendAuthoritativeState(prepared) || !lobby.sendChatMessage("Roster dialogue may begin")) return false;
        smoke.published = true;
    }
    const auto local = networkRuntimePresentedPlayerId();
    if (!host && local.value == smokeRosterDialogueProposer && smoke.mayBegin && smoke.talksSubmitted < 2
        && networkWorldPhase() == SessionPhase::Exploration) {
        Object* actor = networkWorldPlayerActor(local);
        Object* target = networkWorldFindObject(smoke.target);
        if (actor == nullptr || target == nullptr || obj_dist(actor, target) > 2) return true;
        smoke.pendingResults.push_back(lobby.nextLocalCommandSequence());
        if (!networkRuntimeSubmitLocalTalk(smoke.target)) return false;
        ++smoke.talksSubmitted;
        smoke.mayBegin = false;
    }
    if (host && smoke.published && smoke.conversationsCompleted < 2
        && networkWorldPhase() == SessionPhase::Dialogue && networkRuntimeProcessPendingTalk())
        ++smoke.conversationsCompleted;
    if (host && smoke.conversationsCompleted == 1 && !smoke.reopenSent) {
        if (!lobby.sendChatMessage("Roster dialogue may begin")) return false;
        smoke.reopenSent = true;
    }
    if (!host && networkWorldPhase() == SessionPhase::Dialogue && networkWorldDialoguePresentation() != nullptr)
        gdialog_multiplayer_guest_process();
    if (smoke.failed) return false;
    if (networkWorldPhase() != SessionPhase::Exploration || dialog_active() || !smoke.nativeUi
        || !smoke.introName || !smoke.replyName || smoke.votesSubmitted < 2) return true;
    if (host) {
        if (smoke.talksAccepted != 2 || smoke.conversationsCompleted != 2 || smoke.rounds.size() != smoke.votesSubmitted
            || !std::all_of(smoke.rounds.begin(), smoke.rounds.end(), [](const auto& round) {
                   return round.resolved && round.acceptedVoters == (round.continuation
                       ? kRosterDialogueAllVoters & ~(1u << 4) : kRosterDialogueAllVoters);
               })) return false;
    } else if (smoke.requestsSeen != 2
        || smoke.resultsReceived != smoke.votesSubmitted + (local.value == smokeRosterDialogueProposer ? 2u : 0u)) return true;
    if (!host && !lobby.sendChatMessage("Roster dialogue replicas are complete")) return false;
    smoke.completed = true;
    std::fprintf(stderr, "NATIVE_ROSTER_DIALOGUE_PASS player=%u players=4 proposer=%u rounds=%zu votes=%u conversations=2 native_ui=1 intro_name=1 reply_name=1 targeted_results=%u native_resolver=%d competitive_all_four=%d\n",
        local.value, smokeRosterDialogueProposer, smoke.rounds.size(), smoke.votesSubmitted, smoke.resultsReceived, host, host);
    return true;
}

static bool tickRosterCompanionSmoke(bool hostMayPrepare)
{
    auto& smoke = rosterCompanionSmoke;
    if (smoke.completed) return true;
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (!host && (lobby.state() != NetworkLobbyState::Ready || lobby.recoveryInProgress() || !replicaWorldReady)) return true;
    if (!smoke.baselineCaptured) {
        if (getPartyMemberCount() > 1) return false;
        for (unsigned id = 1; id <= 4; ++id) {
            Object* actor = networkWorldPlayerActor(PlayerId { id });
            if (actor == nullptr) return true;
            smoke.humanIds[id] = actor->id;
            smoke.humanScripts[id] = actor->sid;
        }
        // Restore the native empty-party case before first membership arrives.
        // This exercises the fallback that previously selected player 2 on
        // every replica, including replicas assigned players 3 and 4.
        DB_FILE* stream = db_fopen("roster-empty-party.dat", "wb");
        bool written = stream != nullptr && db_fwriteInt(stream, 0) == 0 && db_fwriteInt(stream, 20000) == 0;
        if (stream != nullptr && db_fclose(stream) != 0) written = false;
        if (!written) return false;
        stream = db_fopen("roster-empty-party.dat", "rb");
        bool loaded = stream != nullptr && partyMemberLoad(stream) == 0;
        if (stream != nullptr && db_fclose(stream) != 0) loaded = false;
        if (!loaded || getPartyMemberCount() != 0) return false;
        smoke.baselineCaptured = true;
    }
    Object* companion = nullptr;
    for (EntityId id : networkWorldDialogueSmokeTargets()) {
        Object* candidate = networkWorldFindObject(id);
        if (candidate != nullptr && std::strcmp(object_name(candidate), "Ian") == 0) {
            companion = candidate;
            break;
        }
    }
    if (companion == nullptr) return false;
    if (host && hostMayPrepare && !smoke.prepared) {
        if (networkWorldPhase() != SessionPhase::Exploration || isPartyMember(companion)
            || partyMemberAdd(companion) != 0) return false;
        smoke.prepared = true;
    }
    if (host && smoke.prepared && !smoke.published) {
        WorldSnapshot snapshot;
        if (!captureRuntimeCheckpoint(lobby.latestAuthoritativeEvent(), snapshot)) return true;
        if (!lobby.sendAuthoritativeState(snapshot)) return false;
        smoke.published = true;
    }
    if (!isPartyMember(companion) || (host && !smoke.published)) return true;
    if (getPartyMemberCount() != 2 || partyMemberFindObjFromPid(obj_dude->pid) != obj_dude) return false;
    for (unsigned id = 1; id <= 4; ++id) {
        Object* actor = networkWorldPlayerActor(PlayerId { id });
        if (actor == nullptr || actor->id != smoke.humanIds[id] || actor->sid != smoke.humanScripts[id]) return false;
        if (actor->sid != -1) {
            Script* script = nullptr;
            if (scr_ptr(actor->sid, &script) != 0 || script == nullptr
                || script->owner != actor || script->scr_oid != actor->id) return false;
        }
    }
    if (!host && !lobby.sendChatMessage("Roster companion replicas are complete")) return false;
    smoke.completed = true;
    std::fprintf(stderr, "NATIVE_ROSTER_COMPANION_PASS player=%u players=4 first_companion=1 empty_native_party_load=1 native_local_leader=1 human_ids_preserved=1 human_scripts_preserved=1 replica_membership=%d\n",
        networkRuntimePresentedPlayerId().value, !host);
    return true;
}

static bool tickRosterEncounterSmoke()
{
    auto& smoke = rosterEncounterSmoke;
    if (smoke.failed || smoke.completed || smoke.submitting || !networkWorldActive()) return !smoke.failed;
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    if (host && !smoke.running) return true;
    if (host && std::chrono::steady_clock::now() >= smoke.deadline) {
        std::fprintf(stderr, "NATIVE_ROSTER_ENCOUNTER_FAIL gate=native_loop_deadline\n");
        return false;
    }
    if (networkWorldPhase() == SessionPhase::Combat) {
        smoke.sawCombat = true;
        if (host) {
            Object* nativeTurn = combat_whose_turn();
            if (nativeTurn != nullptr && !networkWorldCombatOwner(nativeTurn).has_value()) smoke.aiTurnSeen = true;
        }
        if (!smoke.initiativeChecked) {
            WorldSnapshot snapshot;
            if (!networkWorldCaptureSnapshot({}, snapshot)) return true;
            std::array<bool, 5> owners {};
            bool nativeNpc = false;
            for (const auto& entry : snapshot.combat.initiative) {
                const unsigned id = entry.ownerId.value;
                if (id == 0) {
                    nativeNpc = true;
                    continue;
                }
                auto actorId = networkWorldFindEntity(networkWorldPlayerActor(entry.ownerId));
                if (id > 4 || owners[id] || !actorId.has_value() || *actorId != entry.actorId) return false;
                owners[id] = true;
            }
            if (!owners[1] || !owners[2] || !owners[3] || !owners[4] || !nativeNpc) return true;
            smoke.initiativeChecked = true;
            std::fprintf(stderr, "NATIVE_ROSTER_ENCOUNTER_INITIATIVE player=%u players=4 native_npc=1 canonical_actors=1 entries=%zu\n",
                networkRuntimePresentedPlayerId().value, snapshot.combat.initiative.size());
        }
        if (host) {
            bool finished = smoke.aiTurnSeen;
            for (unsigned id = 1; id <= 4; ++id)
                finished = finished && smoke.attacks[id] == 1 && smoke.endTurns[id] == 1;
            if (finished) {
                // Exit at a bounded native turn boundary. The fixture proves
                // installed combat rules and transport, not campaign victory.
                combat_over_from_load();
                return true;
            }
        }
        const auto local = networkRuntimePresentedPlayerId();
        Object* actor = networkWorldPlayerActor(local);
        const auto revision = networkWorldCombatTurnRevision();
        if (networkWorldActiveCombatOwner() != local || actor == nullptr
            || actor->data.critter.combat.ap <= 0 || revision == smoke.submittedTurn
            || (host && combat_whose_turn() != actor)) return true;
        if (smoke.submittedTurn != 0) return false;
        smoke.submittedTurn = revision;
        smoke.submitting = true;
        const int before = actor->data.critter.combat.ap;
        if (!host) smoke.pendingResults.push_back(lobby.nextLocalCommandSequence());
        bool sent = networkRuntimeSubmitCombatAttack(networkWorldCombatSmokeTarget(), HIT_MODE_PUNCH, HIT_LOCATION_UNCALLED);
        if (host) {
            sent = sent && actor->data.critter.combat.ap < before;
            sent = sent && submitHostCommand(EndTurnCommand { revision });
            combat_end_turn();
        } else if (sent) {
            smoke.pendingResults.push_back(lobby.nextLocalCommandSequence());
            sent = lobby.sendLocalEndTurn(revision, networkWorldPhaseRevision());
        }
        smoke.submitting = false;
        if (!sent) return false;
        std::fprintf(stderr, "NATIVE_ROSTER_ENCOUNTER_TURN player=%u revision=%llu initial_ap=%d authenticated_commands=2\n",
            local.value, static_cast<unsigned long long>(revision), before);
    } else if (!host && smoke.sawCombat && smoke.initiativeChecked) {
        if (smoke.resultsReceived != 2) return true;
        for (unsigned id = 1; id <= 4; ++id)
            if (smoke.observedAttacks[id] != 1) return true;
        if (!lobby.sendChatMessage("Roster encounter replicas are complete")) return false;
        smoke.completed = true;
        std::fprintf(stderr, "NATIVE_ROSTER_ENCOUNTER_PASS player=%u players=4 canonical_initiative=1 targeted_results=2 replicated_attacks=4 replica_only=1 bounded_exit=1\n",
            networkRuntimePresentedPlayerId().value);
    }
    return true;
}

static bool runRosterEncounterSmokeHost()
{
    auto& smoke = rosterEncounterSmoke;
    if (smoke.started) return !smoke.failed;
    smoke.started = true;
    if (!networkWorldPrepareCombatAttackSmoke()) return false;
    Object* target = networkWorldFindObject(networkWorldCombatSmokeTarget());
    if (target == nullptr || stat_set_bonus(target, STAT_MAXIMUM_HIT_POINTS, 1000) != 0) return false;
    target->data.critter.hp = stat_level(target, STAT_MAXIMUM_HIT_POINTS);
    for (unsigned id : { 1u, 3u, 4u }) {
        Object* actor = networkWorldPlayerActor(PlayerId { id });
        bool placed = false;
        for (int rotation = 0; rotation < ROTATION_COUNT; ++rotation) {
            int tile = tile_num_in_direction(target->tile, rotation, 1);
            if (hexGridTileIsValid(tile) && obj_blocking_at(actor, tile, target->elevation) == nullptr
                && obj_move_to_tile(actor, tile, target->elevation, nullptr) == 0) {
                placed = true;
                break;
            }
        }
        if (!placed) return false;
    }
    WorldSnapshot prepared;
    if (!networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), prepared)
        || !lobby.sendAuthoritativeState(prepared)) return false;
    std::fprintf(stderr, "NATIVE_ROSTER_ENCOUNTER_PREPARED players=4 target=%u target_hp=%d adjacent=1 health_padding=1000\n",
        networkWorldCombatSmokeTarget().value, critter_get_hits(target));
    smoke.running = true;
    smoke.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
    STRUCT_664980 encounter {};
    encounter.attacker = target;
    encounter.defender = networkWorldPlayerActor(kHostPlayerId);
    encounter.maxDamage = 500;
    combat(&encounter);
    smoke.running = false;
    bool passed = !smoke.failed && smoke.sawCombat && smoke.initiativeChecked && smoke.aiTurnSeen
        && networkWorldPhase() == SessionPhase::Exploration && !isInCombat();
    for (unsigned id = 1; id <= 4; ++id)
        passed = passed && smoke.attacks[id] == 1 && smoke.endTurns[id] == 1;
    if (!passed) {
        std::fprintf(stderr, "NATIVE_ROSTER_ENCOUNTER_FAIL phase=%d failed=%d initiative=%d ai_turn_seen=%d\n",
            static_cast<int>(networkWorldPhase()), smoke.failed, smoke.initiativeChecked, smoke.aiTurnSeen);
        return false;
    }
    WorldSnapshot completed;
    if (!networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), completed)
        || !lobby.sendAuthoritativeState(completed)) return false;
    smoke.completed = true;
    std::fprintf(stderr, "NATIVE_ROSTER_ENCOUNTER_PASS player=1 players=4 canonical_initiative=1 native_loop=1 attacks=4 turn_completions=4 targeted_results=0 ai_turn_seen=1 bounded_exit=1\n");
    return true;
}

static bool tickRosterWorldMapSmoke(bool hostMayBegin)
{
    auto& smoke = rosterWorldMapSmoke;
    const bool host = launchOptions.mode == NetworkLaunchMode::Host;
    const PlayerId local = networkRuntimePresentedPlayerId();
    const PlayerId proposer { smokeRosterWorldMapProposer };
    const unsigned allPlayers = ((1u << (configuredPlayers + 1)) - 1u) & ~1u;
    auto fail = [&](int line) {
        std::fprintf(stderr, "NATIVE_ROSTER_WORLDMAP_FAIL line=%d player=%u leg=%u phase=%d map=%d approvals=%u arrivals=%u\n",
            line, local.value, smoke.leg, static_cast<int>(networkWorldPhase()), map_data.field_34, smoke.approvals, smoke.arrivals);
        return false;
    };
    if (smoke.failed) return fail(__LINE__);
    if (smoke.completed) return true;
    if (!host && (lobby.state() != NetworkLobbyState::Ready || lobby.recoveryInProgress())) return true;
    if (!host && smoke.disconnectRequested && !smoke.reconnected) {
        smoke.reconnected = true;
        std::fprintf(stderr, "NATIVE_ROSTER_WORLDMAP_RECONNECT player=%u leg=%u credential=1 pinned_host=1 recovery=1\n",
            local.value, smoke.leg);
    }
    if (host && hostMayBegin && (!smoke.begun || smoke.arrivals == allPlayers)) {
        if (smoke.leg == 2) {
            smoke.completed = true;
            std::fprintf(stderr, "NATIVE_ROSTER_WORLDMAP_PASS players=%zu proposer=%u legs=2 every_replica_visited=1 partial_consent_held=1 native_travel=1 forced_destinations=1\n",
                configuredPlayers, proposer.value);
            return true;
        }
        const unsigned nextLeg = smoke.leg + 1;
        const int origin = smoke.leg == 0 ? map_data.field_34 : smoke.originMap;
        WorldMapState position;
        worldmap_capture_state(position);
        smoke = {};
        smoke.leg = nextLeg;
        smoke.originMap = origin;
        smoke.destinationMap = nextLeg == 1 ? (origin == 12 ? 13 : 12) : origin;
        smoke.targetX = position.x + (nextLeg == 1 ? 3 : -3);
        smoke.targetY = position.y;
        smoke.begun = true;
        const std::string begin = "Roster world-map begin " + std::to_string(nextLeg) + " "
            + std::to_string(smoke.destinationMap) + " " + std::to_string(smoke.targetX)
            + " " + std::to_string(smoke.targetY);
        if (!lobby.sendChatMessage(begin)) return fail(__LINE__);
    }
    if (!smoke.begun) return true;
    if (!smoke.baselineCaptured) {
        for (PlayerId id : networkWorldPlayerIds()) {
            Object* actor = networkWorldPlayerActor(id);
            if (actor == nullptr) return fail(__LINE__);
            smoke.actorIds[id.value] = networkWorldFindEntity(actor).value_or(EntityId {});
            if (!isValid(smoke.actorIds[id.value])) return fail(__LINE__);
            smoke.inventories[id.value] = rosterInventoryFingerprint(actor);
            if (smoke.inventories[id.value] == 0) return fail(__LINE__);
        }
        smoke.baselineCaptured = true;
    }
    if (!smoke.submitted && networkWorldPhase() == SessionPhase::Exploration) {
        if (local == proposer) {
            smoke.submitted = networkRuntimeRequestSharedModal(SharedModalKind::WorldMap, true);
            if (!smoke.submitted) return fail(__LINE__);
        } else if (networkWorldPendingWorldMapProposer() == proposer) {
            if (smoke.approveAt == std::chrono::steady_clock::time_point {})
                smoke.approveAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(150 * local.value);
            if (std::chrono::steady_clock::now() >= smoke.approveAt) {
                smoke.submitted = networkRuntimeRequestSharedModal(SharedModalKind::WorldMap, true);
                if (!smoke.submitted) return fail(__LINE__);
            }
        }
    }
    if (networkWorldWorldMapTravelApproved()) {
        const auto controller = networkWorldCombatOwner(networkWorldWorldMapControllerActor());
        if (!controller.has_value()
            || (*controller != proposer && !(smokeRosterWorldMapTakeover && smoke.leg == 1 && *controller == kHostPlayerId))
            || networkWorldLocalWorldMapController() != (local == *controller)) return fail(__LINE__);
        if (local == proposer && !smoke.routed) {
            smoke.routed = networkRuntimeSubmitLocalWorldMapRoute(smoke.targetX, smoke.targetY);
            if (!smoke.routed) return fail(__LINE__);
        }
        if (smokeRosterWorldMapTakeover && smoke.leg == 1 && local == proposer && smoke.routed
            && !smoke.disconnectRequested
            && networkWorldSelectedWorldMapRoute() == std::make_pair(smoke.targetX, smoke.targetY)) {
            smoke.disconnectRequested = lobby.disconnectForReconnect();
            if (!smoke.disconnectRequested) return fail(__LINE__);
            nextReconnectAttempt = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            std::fprintf(stderr, "NATIVE_ROSTER_WORLDMAP_DROP player=%u leg=1 route_accepted=1\n", local.value);
            return true;
        }
        if (host && networkWorldSelectedWorldMapRoute().has_value() && !smoke.landed) {
            if (smokeRosterWorldMapTakeover && smoke.leg == 1 && !smoke.takeoverObserved) {
                if (lobby.peerConnected(proposer)) return true;
                if (*controller != kHostPlayerId || lobby.state() != NetworkLobbyState::Ready
                    || lobby.connectedPeerIds().size() != configuredPlayers - 2) return fail(__LINE__);
                smoke.takeoverObserved = true;
                std::fprintf(stderr, "NATIVE_ROSTER_WORLDMAP_TAKEOVER proposer=%u leg=1 host_ready=1 native_controller=1 healthy_peers=%zu\n",
                    proposer.value, lobby.connectedPeerIds().size());
            }
            if (smoke.approvals != allPlayers || smoke.approvalCount != configuredPlayers) return fail(__LINE__);
            const auto step = networkWorldAdvanceWorldMapTravel();
            if (step.status != WorldMapTravelStepStatus::Moving && step.status != WorldMapTravelStepStatus::Arrived)
                return fail(__LINE__);
            if (step.x == smoke.targetX && step.y == smoke.targetY) {
                smoke.landed = networkWorldFinishWorldMapTravel(WorldMapArrivalKind::City, 0, smoke.destinationMap);
                if (!smoke.landed) return fail(__LINE__);
                // Native map loading re-enables background critter/time ticks.
                // Hold them again while all replicas measure this checkpoint.
                scr_disable_critters();
                // Flush the ordered arrival and activity events before taking
                // the authority checkpoint used by every replica's proof.
                return true;
            }
        }
    }
    if (smoke.submitted && !smoke.reported && networkWorldPhase() == SessionPhase::Exploration
        && map_data.field_34 == smoke.destinationMap
        && (host || (smoke.expectedDigest != 0 && lobby.lastAppliedEvent().value == smoke.expectedBoundary))) {
        WorldMapState position;
        worldmap_capture_state(position);
        if (position.x != smoke.targetX || position.y != smoke.targetY) return fail(__LINE__);
        WorldSnapshot snapshot;
        const EventSequence boundary = host ? lobby.latestAuthoritativeEvent() : lobby.lastAppliedEvent();
        if (host) {
            if (smoke.stableAt == std::chrono::steady_clock::time_point {} || smoke.stableBoundary != boundary) {
                smoke.stableBoundary = boundary;
                smoke.stableAt = std::chrono::steady_clock::now();
                return true;
            }
            // Native placement can trigger the ordinary local-facing sender
            // on each process. Include those ordered events in the proof.
            if (std::chrono::steady_clock::now() - smoke.stableAt < std::chrono::milliseconds(500)) return true;
            for (PlayerId id : networkWorldPlayerIds())
                if (id != kHostPlayerId && lobby.acknowledgedEvent(id).value < boundary.value) return true;
        }
        if (!networkWorldCaptureAuthoritativeState(boundary, snapshot))
            return networkWorldLastSnapshotCaptureDiagnostic().failure == SnapshotCaptureFailure::BusyObject;
        const auto digest = computeSnapshotDigest(snapshot);
        if (!digest || snapshot.actors.size() != configuredPlayers || !networkWorldValidateNativeSaveIdentities()) return fail(__LINE__);
        if (!host && digest.digest.overall != smoke.expectedDigest) {
            if (!smoke.diagnosticReported) {
                smoke.diagnosticReported = true;
                std::fprintf(stderr, "NATIVE_ROSTER_WORLDMAP_WAIT player=%u boundary=%llu expected=%llu actual=%llu session=%llu actors=%llu critters=%llu doors=%llu scenery=%llu items=%llu globals=%llu mapvars=%llu timers=%llu worldmap=%llu time=%d\n",
                    local.value, static_cast<unsigned long long>(boundary.value),
                    static_cast<unsigned long long>(smoke.expectedDigest), static_cast<unsigned long long>(digest.digest.overall),
                    static_cast<unsigned long long>(digest.digest.session), static_cast<unsigned long long>(digest.digest.actors),
                    static_cast<unsigned long long>(digest.digest.critters), static_cast<unsigned long long>(digest.digest.doors),
                    static_cast<unsigned long long>(digest.digest.scenery), static_cast<unsigned long long>(digest.digest.items),
                    static_cast<unsigned long long>(digest.digest.globals), static_cast<unsigned long long>(digest.digest.mapVariables),
                    static_cast<unsigned long long>(digest.digest.timedEvents), static_cast<unsigned long long>(digest.digest.worldMap), snapshot.gameTime);
            }
            return true;
        }
        for (PlayerId id : networkWorldPlayerIds()) {
            Object* actor = networkWorldPlayerActor(id);
            if (actor == nullptr || networkWorldFindEntity(actor) != smoke.actorIds[id.value]
                || rosterInventoryFingerprint(actor) != smoke.inventories[id.value]) {
                std::fprintf(stderr, "NATIVE_ROSTER_WORLDMAP_FAIL gate=carried_state leg=%u player=%u native_id=%d actor_id=%u/%u inventory=%llu/%llu\n",
                    smoke.leg, id.value, actor != nullptr ? actor->id : -1, networkWorldFindEntity(actor).value_or(EntityId {}).value, smoke.actorIds[id.value].value,
                    static_cast<unsigned long long>(rosterInventoryFingerprint(actor)),
                    static_cast<unsigned long long>(smoke.inventories[id.value]));
                return fail(__LINE__);
            }
        }
        std::fprintf(stderr, "NATIVE_ROSTER_WORLDMAP_ARRIVAL player=%u leg=%u map=%d digest=%llu canonical_actor_ids_preserved=1 native_ids_valid=1 inventory_preserved=1 world_position=1\n",
            local.value, smoke.leg, snapshot.mapId, static_cast<unsigned long long>(digest.digest.overall));
        smoke.reported = true;
        if (host) {
            std::fprintf(stderr, "NATIVE_ROSTER_WORLDMAP_CHECKPOINT boundary=%llu session=%llu actors=%llu critters=%llu doors=%llu scenery=%llu items=%llu globals=%llu mapvars=%llu timers=%llu worldmap=%llu time=%d\n",
                static_cast<unsigned long long>(boundary.value), static_cast<unsigned long long>(digest.digest.session),
                static_cast<unsigned long long>(digest.digest.actors), static_cast<unsigned long long>(digest.digest.critters),
                static_cast<unsigned long long>(digest.digest.doors), static_cast<unsigned long long>(digest.digest.scenery),
                static_cast<unsigned long long>(digest.digest.items), static_cast<unsigned long long>(digest.digest.globals),
                static_cast<unsigned long long>(digest.digest.mapVariables), static_cast<unsigned long long>(digest.digest.timedEvents),
                static_cast<unsigned long long>(digest.digest.worldMap), snapshot.gameTime);
            smoke.arrivals |= 1u << local.value;
            if (!lobby.sendAuthoritativeState(snapshot)
                || !lobby.sendChatMessage("Roster world-map checkpoint " + std::to_string(smoke.leg)
                    + " " + std::to_string(boundary.value) + " " + std::to_string(digest.digest.overall))) return fail(__LINE__);
        }
        else if (!lobby.sendChatMessage("Roster world-map arrived " + std::to_string(smoke.leg)
                     + " " + std::to_string(smoke.destinationMap))) return fail(__LINE__);
    }
    return !smoke.failed;
}

static bool runNativeRosterSmoke()
{
    if (configuredPlayers < 3) {
        setStatus("MULTIPLAYER ROSTER SMOKE FAILED: THREE OR FOUR PLAYERS REQUIRED");
        return false;
    }
    if ((smokeRosterTrade || smokeRosterRewards || smokeRosterEncounter || smokeRosterCompanions || smokeRosterLoot || smokeRosterDialogueProposer != 0)
        && configuredPlayers != 4) return false;
    if (smokeRosterWorldMapProposer > configuredPlayers) return false;
    if (smokeRosterWorldMapTakeover && smokeRosterWorldMapProposer < 2) return false;
    std::optional<MultiplayerSaveSidecar> expectedSave;
    std::vector<std::pair<PlayerId, std::uint64_t>> expectedInventories;
    if (launchOptions.mode == NetworkLaunchMode::Host && smokeRosterSavedSlot >= 0) {
        if (!LoadMultiplayerGameSlot(smokeRosterSavedSlot) || !networkRuntimePrepareLoadedSaveLobby()
            || !pendingLoadedSave.has_value()) {
            std::fprintf(stderr, "NATIVE_ROSTER_LOAD_FAIL gate=load_slot\n");
            return false;
        }
        expectedSave = pendingLoadedSave;
        for (const auto& remote : pendingLoadedRemoteActors) {
            auto digest = rosterInventoryFingerprint(remote.second);
            if (digest == 0) return false;
            expectedInventories.emplace_back(remote.first, digest);
        }
    }
    bool entered = false;
    bool initialized = false;
    bool faceSent = false;
    bool travelled = false;
    bool reconnectRequested = false;
    bool reconnectConfirmed = false;
    bool terminalRequested = false;
    bool probing = false;
    bool restStarted = false;
    bool restApproved = false;
    bool restCompleted = false;
    bool storyCompleted = false;
    bool lootCompleted = false;
    bool realtimeClockIsolated = false;
    int restStartTime = 0;
    std::size_t restPartialApprovals = 0;
    std::chrono::steady_clock::time_point restApprovalAt {};
    struct RestoreRealtimeClock {
        bool& isolated;
        ~RestoreRealtimeClock() { if (isolated) scr_enable_critters(); }
    } clockCleanup { realtimeClockIsolated };
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(90);
    while (std::chrono::steady_clock::now() < deadline && !networkRuntimeFailed()) {
        networkRuntimeBackgroundProcess();
        if (smokeNativeStory) networkRuntimeProcessPendingStory();
        if (rosterPregameStarted && !pendingLocalSheet.has_value()) {
            CharacterCreationSheet sheet;
            sheet.playerId = networkRuntimePresentedPlayerId();
            sheet.name = "Roster Player " + std::to_string(sheet.playerId.value);
            sheet.primaryStats = { 5, 5, 5, 5, 5, 5, 10 };
            if (smokeRosterEncounter) {
                sheet.primaryStats[STAT_AGILITY] = 4 + static_cast<int>(sheet.playerId.value);
                sheet.primaryStats[STAT_LUCK] = 11 - static_cast<int>(sheet.playerId.value);
            }
            if (smokeRosterDialogueProposer != 0 && sheet.playerId.value >= 3) {
                const int charismaBonus = static_cast<int>(sheet.playerId.value) - 1;
                sheet.primaryStats[STAT_CHARISMA] += charismaBonus;
                sheet.primaryStats[STAT_LUCK] -= charismaBonus;
            }
            sheet.taggedSkills = { SKILL_SMALL_GUNS, SKILL_FIRST_AID, SKILL_SPEECH };
            pendingLocalSheet = sheet;
        }
        if (!entered && networkRuntimeLobbyReady()) {
            if (launchOptions.mode == NetworkLaunchMode::Host && !networkRuntimeStartRequested()) {
                if (!networkRuntimeRequestStart()) break;
            }
            if (networkRuntimeStartRequested()) {
                entered = networkRuntimeEnterWorld();
                if (!entered) break;
                if (expectedSave.has_value()) {
                    for (const auto& saved : expectedSave->players) {
                        Object* actor = networkWorldPlayerActor(saved.playerId);
                        auto* state = playerStateForActor(actor);
                        if (state == nullptr || state->build != saved.build) {
                            std::fprintf(stderr, "NATIVE_ROSTER_LOAD_FAIL gate=build player=%u\n", saved.playerId.value);
                            return false;
                        }
                    }
                    for (const auto& expected : expectedInventories) {
                        if (rosterInventoryFingerprint(networkWorldPlayerActor(expected.first)) != expected.second) {
                            std::fprintf(stderr, "NATIVE_ROSTER_LOAD_FAIL gate=inventory player=%u\n", expected.first.value);
                            return false;
                        }
                    }
                    if (!reportRosterSmokeSavedState("load")) {
                        std::fprintf(stderr, "NATIVE_ROSTER_LOAD_FAIL gate=remote_timer\n");
                        return false;
                    }
                    std::fprintf(stderr, "NATIVE_ROSTER_LOAD_PASS players=%zu remote_objects=%zu sidecar_version=%u inventories_preserved=1 builds_preserved=1 remote_timers_preserved=1\n",
                        configuredPlayers, configuredPlayers - 1, expectedSave->version);
                }
                std::fprintf(stderr, "NATIVE_ROSTER_ENTERED player=%u players=%zu map=%d\n",
                    networkRuntimePresentedPlayerId().value, configuredPlayers, map_data.field_34);
            }
        }
        if (entered && !initialized && (launchOptions.mode == NetworkLaunchMode::Host
                || (replicaWorldReady && smokeRosterHostReleased))) {
            object_animate();
            WorldSnapshot ready;
            if (networkWorldCaptureSnapshot({}, ready)) {
                if (!networkWorldRunRosterSmokeTest(false)) break;
                initialized = true;
                engineExecutionProbeBegin();
                probing = true;
            }
        }
        if (initialized && !faceSent) {
            const int rotation = static_cast<int>(networkRuntimePresentedPlayerId().value % ROTATION_COUNT);
            faceSent = launchOptions.mode == NetworkLaunchMode::Host
                ? networkRuntimeSubmitLocalFacing(rotation)
                : lobby.sendLocalFacing(rotation, networkWorldPhaseRevision());
            if (!faceSent) break;
        }
        if (initialized && faceSent && smokeRosterReconnect
            && networkRuntimePresentedPlayerId().value == configuredPlayers) {
            if (!reconnectRequested) {
                reconnectRequested = lobby.disconnectForReconnect();
                if (!reconnectRequested) break;
                nextReconnectAttempt = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
                std::fprintf(stderr, "NATIVE_ROSTER_RECONNECT_REQUEST player=%u\n", networkRuntimePresentedPlayerId().value);
            } else if (!reconnectConfirmed && lobby.state() == NetworkLobbyState::Ready
                && !lobby.recoveryInProgress() && replicaWorldReady) {
                reconnectConfirmed = true;
                std::fprintf(stderr, "NATIVE_ROSTER_RECONNECT_PASS player=%u actor_identity=1 credential=1 pinned_host=1 recovery=1\n",
                    networkRuntimePresentedPlayerId().value);
            }
        }
        if (initialized && faceSent && smokeRosterRest && !restApproved
            && launchOptions.mode == NetworkLaunchMode::Join
            && lobby.state() == NetworkLobbyState::Ready && !lobby.recoveryInProgress()
            && networkWorldPendingRestMinutes() == 10) {
            const auto ready = networkWorldRestReadyPlayers();
            const PlayerId local = networkRuntimePresentedPlayerId();
            bool predecessorsReady = ready.size() == local.value - 1;
            for (std::size_t index = 0; index < ready.size(); ++index) {
                predecessorsReady = predecessorsReady && ready[index].value == index + 1;
            }
            if (predecessorsReady && restApprovalAt == std::chrono::steady_clock::time_point {}) {
                restApprovalAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
            }
            if (predecessorsReady && std::chrono::steady_clock::now() >= restApprovalAt) {
                restApproved = networkRuntimeSubmitLocalRest(10);
                if (!restApproved) break;
                std::fprintf(stderr, "NATIVE_ROSTER_REST_APPROVED player=%u predecessors=%zu authenticated_command=1\n",
                    local.value, ready.size());
            }
        }
        if (initialized && faceSent && smokeRosterTrade && launchOptions.mode == NetworkLaunchMode::Join
            && !tickRosterTradeSmoke(false)) break;
        if (initialized && faceSent && smokeRosterWorldMapProposer != 0 && launchOptions.mode == NetworkLaunchMode::Join
            && !tickRosterWorldMapSmoke(false)) break;
        if (initialized && faceSent && smokeRosterRewards && launchOptions.mode == NetworkLaunchMode::Join
            && !tickRosterRewardSmoke(false)) break;
        if (initialized && faceSent && smokeRosterCompanions && launchOptions.mode == NetworkLaunchMode::Join
            && !tickRosterCompanionSmoke(false)) break;
        if (initialized && faceSent && smokeRosterDialogueProposer != 0 && !tickRosterDialogueSmoke(false)) break;
        if (smokeRosterEncounter && rosterEncounterSmoke.failed) break;
        if (initialized && faceSent && launchOptions.mode == NetworkLaunchMode::Host && !terminalRequested) {
            bool everyPlayerFaced = true;
            for (PlayerId id : networkWorldPlayerIds()) {
                Object* actor = networkWorldPlayerActor(id);
                everyPlayerFaced = everyPlayerFaced && actor != nullptr
                    && std::find(rosterSmokeFacedPlayers.begin(), rosterSmokeFacedPlayers.end(), id) != rosterSmokeFacedPlayers.end()
                    && !anim_busy(actor);
            }
            bool recovered = !smokeRosterReconnect
                || (std::find(rosterSmokeReconnectedPlayers.begin(), rosterSmokeReconnectedPlayers.end(), PlayerId { static_cast<std::uint32_t>(configuredPlayers) })
                        != rosterSmokeReconnectedPlayers.end()
                    && lobby.acknowledgedEvent(PlayerId { static_cast<std::uint32_t>(configuredPlayers) }).value >= lobby.latestAuthoritativeEvent().value);
            if (everyPlayerFaced && recovered && smokeRosterWorldMapProposer != 0 && !rosterWorldMapSmoke.completed) {
                if (!realtimeClockIsolated) {
                    scr_disable_critters();
                    realtimeClockIsolated = true;
                }
                if (!tickRosterWorldMapSmoke(true)) break;
                if (!rosterWorldMapSmoke.completed) {
                    get_input();
                    object_animate();
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    continue;
                }
            }
            if (everyPlayerFaced && recovered && smokeRosterRest && !restStarted) {
                // Hold only background critter ticking while consent arrives.
                // The real RestCommand still executes native timed queues and
                // host rules when every authenticated player has approved.
                scr_disable_critters();
                realtimeClockIsolated = true;
                restStartTime = game_time();
                restStarted = networkRuntimeSubmitLocalRest(10);
                if (!restStarted || networkWorldPendingRestMinutes() != 10) {
                    std::fprintf(stderr, "NATIVE_ROSTER_REST_FAIL gate=proposal map=%d\n", map_data.field_34);
                    break;
                }
            }
            if (restStarted && !restCompleted) {
                const auto ready = networkWorldRestReadyPlayers();
                if (!ready.empty()) {
                    if (ready.size() >= configuredPlayers || game_time() != restStartTime) {
                        std::fprintf(stderr, "NATIVE_ROSTER_REST_FAIL gate=early_clock ready=%zu time=%d/%d\n",
                            ready.size(), game_time(), restStartTime);
                        break;
                    }
                    if (ready.size() > restPartialApprovals) {
                        restPartialApprovals = ready.size();
                        std::fprintf(stderr, "NATIVE_ROSTER_REST_WAIT players=%zu ready=%zu time_unchanged=1\n",
                            configuredPlayers, ready.size());
                    }
                } else if (networkWorldPendingRestMinutes() == 0) {
                    const int expected = restStartTime + 10 * (GAME_TIME_TICKS_PER_HOUR / 60);
                    if (game_time() != expected || restPartialApprovals != configuredPlayers - 1) {
                        std::fprintf(stderr, "NATIVE_ROSTER_REST_FAIL gate=duration time=%d/%d witnessed=%zu\n",
                            game_time(), expected, restPartialApprovals);
                        break;
                    }
                    restCompleted = true;
                    scr_enable_critters();
                    realtimeClockIsolated = false;
                    std::fprintf(stderr,
                        "NATIVE_ROSTER_REST_PASS players=%zu approvals=%zu minutes=10 before_unanimous_clock_held=1 native_clock_advanced=1 realtime_clock_isolated=1\n",
                        configuredPlayers, configuredPlayers);
                }
            }
            if (everyPlayerFaced && recovered && (!smokeRosterRest || restCompleted)
                && smokeRosterTrade && !tickRosterTradeSmoke(true)) break;
            if (everyPlayerFaced && recovered && smokeRosterRewards
                && (!smokeRosterRest || restCompleted)
                && (!smokeRosterTrade || rosterTradeSmoke.completed) && !tickRosterRewardSmoke(true)) break;
            if (everyPlayerFaced && recovered && smokeRosterEncounter && (!smokeRosterRest || restCompleted)
                && (!smokeRosterTrade || rosterTradeSmoke.completed)
                && (!smokeRosterRewards || rosterRewardSmoke.completed)
                && !runRosterEncounterSmokeHost()) break;
            const bool encounterCompleted = !smokeRosterEncounter || (rosterEncounterSmoke.completed
                && rosterEncounterSmoke.replicasCompleted[2] && rosterEncounterSmoke.replicasCompleted[3]
                && rosterEncounterSmoke.replicasCompleted[4]);
            if (everyPlayerFaced && recovered && smokeRosterDialogueProposer != 0 && (!smokeRosterRest || restCompleted)
                && (!smokeRosterTrade || rosterTradeSmoke.completed)
                && (!smokeRosterRewards || rosterRewardSmoke.completed) && encounterCompleted
                && !tickRosterDialogueSmoke(true)) break;
            const bool dialogueCompleted = smokeRosterDialogueProposer == 0 || (rosterDialogueSmoke.completed
                && rosterDialogueSmoke.replicasCompleted[2] && rosterDialogueSmoke.replicasCompleted[3]
                && rosterDialogueSmoke.replicasCompleted[4]);
            if (everyPlayerFaced && recovered && smokeRosterCompanions && (!smokeRosterRest || restCompleted)
                && (!smokeRosterTrade || rosterTradeSmoke.completed)
                && (!smokeRosterRewards || rosterRewardSmoke.completed) && encounterCompleted && dialogueCompleted
                && !tickRosterCompanionSmoke(true)) break;
            const bool companionsCompleted = !smokeRosterCompanions || (rosterCompanionSmoke.completed
                && rosterCompanionSmoke.replicasCompleted[2] && rosterCompanionSmoke.replicasCompleted[3]
                && rosterCompanionSmoke.replicasCompleted[4]);
            if (everyPlayerFaced && recovered && (!smokeRosterRest || restCompleted)
                && (!smokeRosterTrade || rosterTradeSmoke.completed)
                && (!smokeRosterRewards || rosterRewardSmoke.completed) && encounterCompleted && dialogueCompleted && companionsCompleted) {
                if (smokeRosterLoot && !lootCompleted) {
                    if (!networkWorldVerifyRosterLootSmokeTest()) break;
                    lootCompleted = true;
                }
                if (smokeNativeStory && !storyCompleted) {
                    storyCompleted = networkWorldRunStoryResolverSmoke([&] {
                        auto result = networkRuntimePresentStory(StoryPresentationKind::Movie, MOVIE_VEXPLD,
                            GAME_MOVIE_FADE_IN | GAME_MOVIE_FADE_OUT | GAME_MOVIE_PAUSE_MUSIC, {});
                        return result.has_value() && *result == 0 && !storyFailed
                            && !networkWorldStory().active
                            && networkWorldStory().completed.size() == configuredPlayers;
                    });
                    if (!storyCompleted) return false;
                    std::fprintf(stderr, "NATIVE_ROSTER_STORY_PASS players=%zu completed=%zu actual_movie=1 scoped_resolver=1 authenticated_reconnect=%d\n",
                        configuredPlayers, networkWorldStory().completed.size(),
                        std::find(rosterSmokeReconnectedPlayers.begin(), rosterSmokeReconnectedPlayers.end(),
                            PlayerId { static_cast<std::uint32_t>(configuredPlayers) }) != rosterSmokeReconnectedPlayers.end());
                }
                if (smokeRosterCombat && !networkWorldRunRosterCombatSmokeTest()) break;
                if (smokeNativeRosterTravel && !travelled) {
                    if (!networkWorldRunRosterSmokeTest(true, smokeNativeRosterRoundTrip)) break;
                    travelled = true;
                }
                if (smokeRosterSave) {
                    if (!smokeNativeRosterTravel) {
                        for (PlayerId id : networkWorldPlayerIds()) {
                            if (id == kHostPlayerId) continue;
                            Object* actor = networkWorldPlayerActor(id);
                            actor->data.critter.poison = static_cast<int>(id.value + 7);
                            queue_remove_this(actor, EVENT_TYPE_POISON);
                            if (queue_add(1000000 + static_cast<int>(id.value * 1000), actor, nullptr, EVENT_TYPE_POISON) != 0
                                || item_caps_adjust(actor, static_cast<int>(id.value * 17)) != 0) return false;
                        }
                    }
                    MultiplayerSaveSidecar published;
                    if (!SaveMultiplayerGameSlot(0) || !TestMultiplayerSaveIdentityConservation(0)
                        || !readRosterSmokeSave(published)
                        || !reportRosterSmokeSavedState("save")) {
                        std::fprintf(stderr, "NATIVE_ROSTER_SAVE_FAIL gate=native_disk_publication\n");
                        return false;
                    }
                    std::fprintf(stderr, "NATIVE_ROSTER_SAVE_PASS players=%zu remote_objects=%zu sidecar_version=%u\n",
                        configuredPlayers, configuredPlayers - 1, published.version);
                }
                std::fprintf(stderr, "NATIVE_ROSTER_COMMANDS_PASS players=%zu facing=every_player travel=%d\n",
                    configuredPlayers, travelled);
                terminalRequested = true;
                networkRuntimeEndHostSession();
            }
        }
        if (entered && networkWorldPhase() == SessionPhase::Ending
            && (launchOptions.mode == NetworkLaunchMode::Join
                || lobby.acknowledgedEndingPhaseRevision() == networkWorldPhaseRevision())) {
            WorldSnapshot snapshot;
            SnapshotDigestResult digest;
            EventSequence boundary = launchOptions.mode == NetworkLaunchMode::Host
                ? lobby.latestAuthoritativeEvent() : lobby.lastAppliedEvent();
            if (!networkWorldCaptureAuthoritativeState(boundary, snapshot)) {
                const auto& diagnostic = networkWorldLastSnapshotCaptureDiagnostic();
                if (diagnostic.failure == SnapshotCaptureFailure::BusyObject) {
                    get_input();
                    object_animate();
                    std::this_thread::sleep_for(std::chrono::milliseconds(2));
                    continue;
                }
                std::fprintf(stderr, "NATIVE_ROSTER_TERMINAL_CAPTURE_FAIL failure=%d section=%s error=%d\n",
                    static_cast<int>(diagnostic.failure), diagnostic.section,
                    static_cast<int>(diagnostic.snapshotError));
                break;
            }
            if (snapshot.actors.size() != configuredPlayers || !(digest = computeSnapshotDigest(snapshot))) {
                std::fprintf(stderr, "NATIVE_ROSTER_TERMINAL_DIGEST_FAIL actors=%zu error=%d\n",
                    snapshot.actors.size(), static_cast<int>(digest.error));
                break;
            }
            auto counts = engineExecutionProbeEnd();
            if (launchOptions.mode == NetworkLaunchMode::Join
                && (counts.scriptProcedures != 0 || counts.combatAttacks != 0 || counts.randomDraws != 0)) {
                std::fprintf(stderr, "NATIVE_ROSTER_REPLICA_RULE_FAIL scripts=%u attacks=%u rng=%u\n",
                    counts.scriptProcedures, counts.combatAttacks, counts.randomDraws);
                setStatus("MULTIPLAYER ROSTER SMOKE FAILED: REPLICA EXECUTED RULES");
                break;
            }
            std::fprintf(stdout,
                "MULTIPLAYER_ROSTER_SMOKE_PASS player=%u players=%zu actors=%zu digest=%llu scripts=%u attacks=%u rng=%u map=%d\n",
                networkRuntimePresentedPlayerId().value, configuredPlayers, snapshot.actors.size(),
                static_cast<unsigned long long>(digest.digest.overall), counts.scriptProcedures,
                counts.combatAttacks, counts.randomDraws, snapshot.mapId);
            std::fflush(stdout);
            return true;
        }
        get_input();
        object_animate();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    if (probing) engineExecutionProbeEnd();
    std::fprintf(stderr, "MULTIPLAYER_ROSTER_SMOKE_FAIL player=%u entered=%d initialized=%d faced=%d status=%s\n",
        networkRuntimePresentedPlayerId().value, entered, initialized, faceSent, networkRuntimeStatus());
    return false;
}

bool networkRuntimeRunSmokeTest()
{
    if (!smokeTestEnabled || launchOptions.mode == NetworkLaunchMode::Disabled) {
        return false;
    }
    if (configuredPlayers > 2 || smokeNativeRoster) return runNativeRosterSmoke();
    if (!smokeTestTimedQueueRoundTrip()) {
        setStatus("MULTIPLAYER SMOKE TEST FAILED: TIMED QUEUE ROUND TRIP");
        return false;
    }

    CharacterCreationSheet sheet;
    sheet.playerId = launchOptions.mode == NetworkLaunchMode::Host ? kHostPlayerId : kGuestPlayerId;
    sheet.name = launchOptions.mode == NetworkLaunchMode::Host ? "Smoke Host" : "Smoke Guest";
    sheet.primaryStats = { 5, 5, 5, 5, 5, smokeWeaponPid != 0 ? 10 : 5, smokeWeaponPid != 0 ? 5 : 10 };
    sheet.taggedSkills = { SKILL_SMALL_GUNS, SKILL_FIRST_AID, SKILL_SPEECH };
    if (smokeScenario == SmokeScenario::DialogueGuest) {
        if (launchOptions.mode == NetworkLaunchMode::Host) {
            sheet.taggedSkills = { SKILL_SMALL_GUNS, SKILL_FIRST_AID, SKILL_REPAIR };
        } else {
            sheet.primaryStats = { 5, 5, 5, 5, 8, 5, 7 };
        }
    }

    bool submitted = false;
    auto deadline = std::chrono::steady_clock::now()
        + std::chrono::seconds(smokeRestInterrupt || isDialogueSmokeScenario() ? 90 : 25);
    while (std::chrono::steady_clock::now() < deadline) {
        networkRuntimeBackgroundProcess();
        if (lobbyStarted && !submitted && lobby.state() == NetworkLobbyState::Waiting) {
            pendingLocalSheet = sheet;
            CharacterLobbyError error = lobby.submitLocalSheet(sheet);
            if (error != CharacterLobbyError::None) {
                setStatus(std::string("MULTIPLAYER SMOKE TEST FAILED: ") + characterLobbyErrorMessage(error));
                break;
            }
            submitted = true;
            reportLobbyStatus();
        }

        if (lobbyStarted && lobby.state() == NetworkLobbyState::Ready) {
            if ((smokeNativeSnapshotCapacity || smokeNativeWorldDiscovery || smokeNativeCharacterEditor || smokeNativeExplosiveTimer || smokeNativeAutomap || smokeScenario == SmokeScenario::DirectTrade
                    || smokeScenario == SmokeScenario::Recovery
                    || smokeScenario == SmokeScenario::WorldMapTravel
                    || isDialogueSmokeScenario()
                    || smokeScenario == SmokeScenario::CombatTurn
                    || smokeScenario == SmokeScenario::CombatAttack
                    || smokeScenario == SmokeScenario::CombatMove
                    || smokeScenario == SmokeScenario::CombatKill
                    || smokeScenario == SmokeScenario::CombatFace
                    || smokeScenario == SmokeScenario::CombatItem
                    || smokeScenario == SmokeScenario::CombatItemTarget
                    || smokeScenario == SmokeScenario::CombatReload
                    || smokeScenario == SmokeScenario::CombatReconnect
                    || smokeScenario == SmokeScenario::CombatElevation
                    || smokeScenario == SmokeScenario::CombatScriptStatus)
                && !lobby.startRequested()) {
                if (launchOptions.mode == NetworkLaunchMode::Host
                    && !networkRuntimeRequestStart()) {
                    setStatus("MULTIPLAYER WORLD-MAP SMOKE FAILED: LOBBY START");
                    break;
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
                continue;
            }
            const CharacterCreationSheet* peer = lobby.peerSheet();
            if (peer == nullptr) {
                break;
            }

            EngineExecutionProbeCounts authorityProbeCounts;
            if (!networkWorldEnter(launchOptions.mode, sheet, *peer)) {
                setStatus("MULTIPLAYER SMOKE TEST FAILED: ENGINE WORLD ENTRY");
                break;
            }
            if (!networkWorldRunSharedModalSmokeTest()) {
                setStatus("MULTIPLAYER SMOKE TEST FAILED: SHARED MODAL CONTROLLER");
                break;
            }
            if (!networkWorldRunPartyRecoverySmokeTest(networkRuntimeProcessPartyDefeat)) {
                setStatus("MULTIPLAYER SMOKE TEST FAILED: PARTY RECOVERY");
                break;
            }
            // Do not interpret the actors' spawn hex as a new exit-grid step.
            pendingLocalExitGrid = networkWorldReadyLocalExitGrid();
            if (!networkWorldRunPartyExperienceSmokeTest()) {
                setStatus("MULTIPLAYER SMOKE TEST FAILED: PARTY EXPERIENCE AUTHORITY");
                break;
            }

            if (smokeNativeSnapshotCapacity) {
                if (runNativeSnapshotCapacitySmoke()) return true;
                break;
            }
            if (smokeNativeWorldDiscovery) {
                if (runNativeWorldDiscoverySmoke()) return true;
                break;
            }

            if (smokeNativeAutomap) {
                if (runNativeMapScreenSmoke()) return true;
                break;
            }
            if (smokeNativeExplosiveTimer) {
                if (runNativeExplosiveTimerSmoke()) return true;
                break;
            }
            if (smokeNativeCharacterEditor) {
                if (runNativeCharacterEditorSmoke()) return true;
                break;
            }
            if (smokeScenario == SmokeScenario::DirectTrade) {
                if (runLiveDirectTradeSmoke(bootstrap.sessionId())) return true;
                break;
            }

            if (smokeNativeCompanion.has_value()) {
                if (runNativeCompanionSmoke()) return true;
                break;
            }
            if (smokeNativeStory) {
                if (runNativeStorySmoke()) return true;
                break;
            }
            if (smokeScenario == SmokeScenario::Recovery) {
                if (smokeNativeDenseMap >= 0 && !runNativeDenseMapArrival()) break;
                if (runLiveRecoverySmoke(sheet, bootstrap.sessionId())) return true;
                break;
            }

            if (smokeScenario == SmokeScenario::WorldMapTravel) {
                if (runLiveWorldMapTravelSmoke(bootstrap.sessionId())) return true;
                break;
            }
            if (isDialogueSmokeScenario()) {
                if (runLiveDialogueSmoke(bootstrap.sessionId())) return true;
                break;
            }
            if (smokeScenario == SmokeScenario::CombatTurn
                || smokeScenario == SmokeScenario::CombatAttack
                || smokeScenario == SmokeScenario::CombatMove
                || smokeScenario == SmokeScenario::CombatKill
                || smokeScenario == SmokeScenario::CombatFace
                || smokeScenario == SmokeScenario::CombatItem
                || smokeScenario == SmokeScenario::CombatItemTarget
                || smokeScenario == SmokeScenario::CombatReload
                || smokeScenario == SmokeScenario::CombatReconnect
                || smokeScenario == SmokeScenario::CombatElevation
                || smokeScenario == SmokeScenario::CombatScriptStatus) {
                if (runLiveCombatTurnSmoke(bootstrap.sessionId())) return true;
                break;
            }

            const SessionId sessionId = bootstrap.sessionId();
            std::uint64_t nextSendSequence = lobby.nextSendSequence();
            std::uint64_t nextReceiveSequence = lobby.nextReceiveSequence();
            std::unique_ptr<Transport> transport = lobby.takeTransport();
            if (transport == nullptr) {
                setStatus("MULTIPLAYER SMOKE TEST FAILED: MISSING GAMEPLAY TRANSPORT");
                break;
            }

            // These older exploration fixtures use a raw transport rather than
            // the live lobby runtime. They still need the same initial host
            // checkpoint as a real session, including both starting kits and
            // their authoritative entity IDs.
            bool initialStateReady = false;
            if (launchOptions.mode == NetworkLaunchMode::Host) {
                WorldSnapshot initialState;
                ProtocolEnvelope initialEnvelope;
                initialEnvelope.kind = MessageKind::Snapshot;
                initialEnvelope.sessionId = sessionId;
                initialEnvelope.sequence = nextSendSequence++;
                std::vector<std::uint8_t> packet;
                initialStateReady = networkWorldCaptureAuthoritativeState(EventSequence {}, initialState)
                    && encodeSnapshot(initialState, initialEnvelope.payload) == SnapshotError::None
                    && encodeEnvelope(initialEnvelope, packet) == ProtocolError::None
                    && transport->send(std::move(packet)) == TransportSendResult::Sent;
            } else {
                while (std::chrono::steady_clock::now() < deadline && !initialStateReady) {
                    transport->poll();
                    if (auto packet = transport->receive()) {
                        auto decoded = decodeEnvelope(*packet);
                        if (!decoded || decoded.envelope.kind != MessageKind::Snapshot
                            || decoded.envelope.sessionId != sessionId
                            || decoded.envelope.sequence != nextReceiveSequence++) break;
                        auto initialState = decodeSnapshot(decoded.envelope.payload);
                        initialStateReady = initialState && networkWorldApplyAuthoritativeState(initialState.snapshot);
                        break;
                    }
                    if (!transport->isConnected()) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            }
            if (!initialStateReady) {
                setStatus("MULTIPLAYER SMOKE TEST FAILED: INITIAL HOST CHECKPOINT");
                break;
            }

            GameCommand scenarioCommand;
            scenarioCommand.sequence = CommandSequence { 1 };
            scenarioCommand.playerId = kGuestPlayerId;
            scenarioCommand.actorId = EntityId { 2 };
            scenarioCommand.expectedPhase = SessionPhase::Exploration;
            scenarioCommand.expectedPhaseRevision = networkWorldPhaseRevision();
            bool scenarioCommandReady = true;
            Object* scenarioActor = networkWorldPlayerActor(kGuestPlayerId);
            int scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
            int scenarioDestinationTile = -1;
            std::optional<EntityId> scenarioTargetId;
            std::optional<QuestSmokeFixture> questFixture;
            std::optional<ElevatorSmokeFixture> elevatorFixture;
            std::optional<MapTransitionSmokeFixture> mapTransitionFixture;
            std::optional<ExitGridSmokeFixture> exitGridFixture;
            std::optional<SceneryTransitionSmokeFixture> sceneryTransitionFixture;
            int restStartingGameTime = game_time();
            WorldMapState initialWorldMap;
            worldmap_capture_state(initialWorldMap);
            auto worldMapStateMatchesFixture = [&](const WorldMapState& state) {
                return !smokeWorldMapState
                    || (state.specialEncounters == (initialWorldMap.specialEncounters ^ 1)
                        && state.grid[42] == (initialWorldMap.grid[42] == 0 ? 1 : 0)
                        && state.knownTownEntrances[4]
                            == (initialWorldMap.knownTownEntrances[4] == 0 ? 1 : 0)
                        && state.x == 1327
                        && state.y == 325);
            };
            if (smokeScenario == SmokeScenario::Rest && smokeRestInterrupt
                && launchOptions.mode == NetworkLaunchMode::Host) {
                // Fallout's withdrawal handler returns nonzero for the story
                // actor. Ending a nonexistent addiction is otherwise inert.
                auto* withdrawal = static_cast<WithdrawalEvent*>(mem_malloc(sizeof(WithdrawalEvent)));
                if (withdrawal == nullptr) {
                    setStatus("MULTIPLAYER SMOKE TEST FAILED: REST INTERRUPT FIXTURE");
                    break;
                }
                *withdrawal = WithdrawalEvent { 0, 0, PERK_BUFFOUT_ADDICTION };
                if (queue_add(600, networkWorldPlayerActor(kHostPlayerId), withdrawal,
                        EVENT_TYPE_WITHDRAWAL) == -1) {
                    mem_free(withdrawal);
                    setStatus("MULTIPLAYER SMOKE TEST FAILED: REST INTERRUPT QUEUE");
                    break;
                }
            }
            int restExpectedMinutes = smokeRestMinutes > 0 ? smokeRestMinutes
                : smokeRestMinutes == kRestUntilHealed ? 180
                : restMinutesUntilHour(smokeRestMinutes, game_time_hour());
            int restCompletionGameTime = 0;
            bool restCompletionInterrupted = false;
            auto restTimeReached = [&](int finalTime) {
                return smokeRestInterrupt
                    ? finalTime > restStartingGameTime
                        && finalTime < restStartingGameTime + restExpectedMinutes * 600
                    : finalTime >= restStartingGameTime + restExpectedMinutes * 600;
            };
            int restHostInitialHits = 0;
            int restGuestInitialHits = 0;
            if (smokeScenario == SmokeScenario::Rest
                && (restExpectedMinutes >= 180 || smokeRestMinutes == kRestUntilHealed)) {
                Object* restHost = networkWorldPlayerActor(kHostPlayerId);
                Object* restGuest = networkWorldPlayerActor(kGuestPlayerId);
                if (restHost == nullptr || restGuest == nullptr
                    || critter_get_hits(restHost) <= 3
                    || critter_get_hits(restGuest) <= 3) {
                    setStatus("MULTIPLAYER SMOKE TEST FAILED: REST HEALING FIXTURE");
                    break;
                }
                critter_adjust_hits(restHost, -3);
                critter_adjust_hits(restGuest, -3);
                restHostInitialHits = critter_get_hits(restHost);
                restGuestInitialHits = critter_get_hits(restGuest);
            }
            auto restHealed = [&]() {
                if (restExpectedMinutes < 180 && smokeRestMinutes != kRestUntilHealed) {
                    return true;
                }
                Object* restHost = networkWorldPlayerActor(kHostPlayerId);
                Object* restGuest = networkWorldPlayerActor(kGuestPlayerId);
                if (smokeRestInterrupt) {
                    return restHost != nullptr && restGuest != nullptr
                        && critter_get_hits(restHost) == restHostInitialHits
                        && critter_get_hits(restGuest) == restGuestInitialHits;
                }
                return restHost != nullptr
                    && restGuest != nullptr
                    && critter_get_hits(restHost) > restHostInitialHits
                    && critter_get_hits(restGuest) > restGuestInitialHits
                    && (smokeRestMinutes != kRestUntilHealed
                        || (critter_get_hits(restHost) >= stat_level(restHost, STAT_MAXIMUM_HIT_POINTS)
                            && critter_get_hits(restGuest) >= stat_level(restGuest, STAT_MAXIMUM_HIT_POINTS)));
            };
            if (smokeScenario == SmokeScenario::Door) {
                scenarioTargetId = networkWorldPrepareDoorSmokeTest();
                scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
            } else if (smokeScenario == SmokeScenario::Pickup) {
                scenarioTargetId = networkWorldPreparePickupSmokeTest();
                scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
            } else if (smokeScenario == SmokeScenario::Loot) {
                scenarioTargetId = networkWorldPrepareLootSmokeTest();
                scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
                if (scenarioTargetId.has_value()
                    && !networkWorldVerifyLootRangeSmokeTest(*scenarioTargetId)) {
                    scenarioTargetId.reset();
                }
            } else if (smokeScenario == SmokeScenario::PlayerTransfer) {
                scenarioTargetId = networkWorldPreparePlayerTransferSmokeTest();
                scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
                if (scenarioTargetId.has_value()
                    && !networkWorldVerifyPlayerTransferRangeSmokeTest(*scenarioTargetId)) {
                    scenarioTargetId.reset();
                }
            } else if (smokeScenario == SmokeScenario::Skill) {
                scenarioTargetId = networkWorldPrepareSkillSmokeTest();
                scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
            } else if (smokeScenario == SmokeScenario::Scenery) {
                scenarioTargetId = networkWorldPrepareScenerySmokeTest();
                scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
            } else if (smokeScenario == SmokeScenario::Container) {
                scenarioTargetId = networkWorldPrepareContainerSmokeTest();
                scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
            } else if (smokeScenario == SmokeScenario::Quest) {
                questFixture = networkWorldPrepareQuestSmokeTest();
                if (questFixture.has_value()) {
                    scenarioTargetId = questFixture->targetId;
                }
                scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
            } else if (smokeScenario == SmokeScenario::Elevation) {
                elevatorFixture = networkWorldPrepareElevatorSmokeTest();
                scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
            } else if (smokeScenario == SmokeScenario::MapTransition) {
                mapTransitionFixture = networkWorldPrepareMapTransitionSmokeTest();
                scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
            } else if (smokeScenario == SmokeScenario::ExitGrid) {
                exitGridFixture = networkWorldPrepareExitGridSmokeTest();
                if (exitGridFixture.has_value()) {
                    scenarioTargetId = exitGridFixture->exitId;
                }
                scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
            } else if (isSceneryTransitionSmokeScenario()) {
                sceneryTransitionFixture = smokeScenario == SmokeScenario::Stairs
                    ? networkWorldPrepareSceneryTransitionSmokeTest()
                    : networkWorldPrepareSceneryTransitionSmokeTest(
                        true,
                        smokeScenario == SmokeScenario::TypedStairsIndependent ? 18900 : 18894,
                        smokeScenario == SmokeScenario::TypedStairsCrossMap);
                if (sceneryTransitionFixture.has_value()) {
                    scenarioTargetId = sceneryTransitionFixture->transitionId;
                }
                scenarioStartingTile = scenarioActor != nullptr ? scenarioActor->tile : -1;
            } else if (scenarioActor != nullptr) {
                for (int distance = 1; distance <= 4 && scenarioDestinationTile == -1; distance++) {
                    for (int rotation = 0; rotation < ROTATION_COUNT; rotation++) {
                        int candidate = tile_num_in_direction(scenarioStartingTile, rotation, distance);
                        if (hexGridTileIsValid(candidate)
                            && make_path(scenarioActor, scenarioStartingTile, candidate, nullptr, 1) > 0) {
                            scenarioDestinationTile = candidate;
                            break;
                        }
                    }
                }
            }
            if ((smokeScenario != SmokeScenario::Movement
                    && smokeScenario != SmokeScenario::Elevation
                    && smokeScenario != SmokeScenario::MapTransition
                    && smokeScenario != SmokeScenario::ExitGrid
                    && !isSceneryTransitionSmokeScenario()
                    && smokeScenario != SmokeScenario::Rest
                    && !scenarioTargetId.has_value())
                || (smokeScenario == SmokeScenario::Elevation && !elevatorFixture.has_value())
                || (smokeScenario == SmokeScenario::MapTransition && !mapTransitionFixture.has_value())
                || (smokeScenario == SmokeScenario::ExitGrid && !exitGridFixture.has_value())
                || (isSceneryTransitionSmokeScenario() && !sceneryTransitionFixture.has_value())
                || (smokeScenario == SmokeScenario::Movement && scenarioDestinationTile == -1)) {
                setStatus("MULTIPLAYER SMOKE TEST FAILED: NO EXPLORATION FIXTURE");
                break;
            }
            switch (smokeScenario) {
            case SmokeScenario::Movement:
                scenarioCommand.payload = MoveCommand { scenarioDestinationTile, scenarioActor->elevation, false };
                break;
            case SmokeScenario::Door:
                scenarioCommand.payload = InteractCommand { *scenarioTargetId };
                break;
            case SmokeScenario::Pickup:
                scenarioCommand.payload = PickupCommand { *scenarioTargetId };
                break;
            case SmokeScenario::Loot:
                scenarioCommand.payload = LootCommand { *scenarioTargetId };
                break;
            case SmokeScenario::PlayerTransfer: {
                Object* item = networkWorldFindObject(*scenarioTargetId);
                ItemDescriptor descriptor;
                if (item == nullptr || !networkWorldDescribeItem(item, descriptor)) {
                    setStatus("MULTIPLAYER SMOKE TEST FAILED: INVALID PLAYER TRANSFER FIXTURE");
                    scenarioCommandReady = false;
                    break;
                }
                scenarioCommand.payload = InventoryTransferCommand {
                    EntityId { kGuestPlayerId.value },
                    EntityId { kHostPlayerId.value },
                    *scenarioTargetId,
                    3,
                    7,
                    descriptor,
                };
                break;
            }
            case SmokeScenario::Skill:
                scenarioCommand.payload = UseSkillCommand { *scenarioTargetId, ExplorationSkill::Traps };
                break;
            case SmokeScenario::Scenery:
                scenarioCommand.payload = UseSkillCommand { *scenarioTargetId, ExplorationSkill::Science };
                break;
            case SmokeScenario::Container:
                scenarioCommand.payload = UseSkillCommand { *scenarioTargetId, ExplorationSkill::Lockpick };
                break;
            case SmokeScenario::Quest:
                scenarioCommand.payload = UseItemOnCommand { questFixture->itemId, questFixture->targetId };
                break;
            case SmokeScenario::Elevation:
                scenarioCommand.payload = ElevatorCommand { elevatorFixture->elevatorType, elevatorFixture->destinationLevel };
                break;
            case SmokeScenario::MapTransition:
                scenarioCommand.payload = ElevatorCommand { mapTransitionFixture->elevatorType, mapTransitionFixture->destinationLevel };
                break;
            case SmokeScenario::ExitGrid:
                scenarioCommand.payload = ExitGridCommand { exitGridFixture->exitId };
                break;
            case SmokeScenario::Stairs:
            case SmokeScenario::TypedStairsIndependent:
            case SmokeScenario::TypedStairsCrossMap:
                scenarioCommand.payload = SceneryTransitionCommand { sceneryTransitionFixture->transitionId };
                break;
            case SmokeScenario::Rest:
                scenarioCommand.payload = RestCommand { smokeRestMinutes };
                break;
            }
            if (!scenarioCommandReady) {
                break;
            }
            EventSequence scenarioFinalEventSequence {
                smokeScenario == SmokeScenario::Pickup || smokeScenario == SmokeScenario::Rest ? 2ULL : 1ULL
            };

            bool gameplayPassed = false;
            std::vector<GameEvent> authoritativeEvents;
            if (isAuthorityProbedSmokeScenario()) {
                engineExecutionProbeBegin();
            }
            if (smokeScenario == SmokeScenario::Rest && launchOptions.mode == NetworkLaunchMode::Host) {
                GameCommand hostProposal;
                hostProposal.sequence.value = 1;
                hostProposal.playerId = kHostPlayerId;
                hostProposal.actorId = EntityId { kHostPlayerId.value };
                hostProposal.expectedPhase = SessionPhase::Exploration;
                hostProposal.expectedPhaseRevision = networkWorldPhaseRevision();
                hostProposal.payload = RestCommand { smokeRestMinutes };
                AuthoritativeCommandResult proposal = networkWorldProcessCommand(hostProposal);
                const auto* proposed = proposal.event.has_value()
                    ? std::get_if<RestStateChangedEvent>(&proposal.event->payload)
                    : nullptr;
                if (proposal.result.status != CommandStatus::Accepted
                    || proposed == nullptr
                    || proposed->completed
                    || game_time() != restStartingGameTime
                    || networkWorldPendingRestMinutes() != smokeRestMinutes) {
                    setStatus("MULTIPLAYER SMOKE TEST FAILED: REST PROPOSAL ADVANCED TIME");
                    break;
                }
                authoritativeEvents.push_back(*proposal.event);
            }
            if (launchOptions.mode == NetworkLaunchMode::Join) {
                ProtocolEnvelope commandEnvelope;
                commandEnvelope.sessionId = sessionId;
                commandEnvelope.sequence = nextSendSequence++;
                std::vector<std::uint8_t> commandPacket;
                if (encodeGameCommand(scenarioCommand, commandEnvelope) != GameplayWireError::None
                    || encodeEnvelope(commandEnvelope, commandPacket) != ProtocolError::None
                    || transport->send(std::move(commandPacket)) != TransportSendResult::Sent) {
                    setStatus("MULTIPLAYER SMOKE TEST FAILED: COULD NOT SEND SCENARIO COMMAND");
                    break;
                }

                bool receivedResult = false;
                std::uint64_t receivedEventCount = 0;
                bool stateConverged = false;
                while (std::chrono::steady_clock::now() < deadline
                    && (!receivedResult || receivedEventCount < scenarioFinalEventSequence.value || !stateConverged)) {
                    transport->poll();
                    while (std::optional<Packet> packet = transport->receive()) {
                        ProtocolDecodeResult decoded = decodeEnvelope(*packet);
                        if (!decoded || decoded.envelope.sessionId != sessionId
                            || decoded.envelope.sequence != nextReceiveSequence++) {
                            setStatus("MULTIPLAYER SMOKE TEST FAILED: INVALID GAMEPLAY ENVELOPE");
                            break;
                        }
                        if (decoded.envelope.kind == MessageKind::CommandResult) {
                            CommandResultDecodeResult result = decodeCommandResult(decoded.envelope);
                            receivedResult = result
                                && result.result.commandSequence == scenarioCommand.sequence
                                && result.result.status == CommandStatus::Accepted
                                && result.result.firstEventSequence == EventSequence { smokeScenario == SmokeScenario::Rest ? 2ULL : 1ULL }
                                && result.result.eventCount == 1;
                        } else if (decoded.envelope.kind == MessageKind::Event) {
                            GameEventDecodeResult event = decodeGameEvent(decoded.envelope);
                            bool eventApplied = false;
                            EventSequence expectedEventSequence { receivedEventCount + 1 };
                            if (event && smokeScenario == SmokeScenario::Rest
                                && event.event.sequence == expectedEventSequence) {
                                const auto* rest = std::get_if<RestStateChangedEvent>(&event.event.payload);
                                if (receivedEventCount == 0) {
                                    eventApplied = rest != nullptr
                                        && event.event.causedBy == CommandSequence { 1 }
                                        && rest->actorId == EntityId { kHostPlayerId.value }
                                        && rest->minutes == smokeRestMinutes
                                        && !rest->completed
                                        && networkWorldApplyPeerRest(*rest)
                                        && networkWorldPendingRestMinutes() == smokeRestMinutes
                                        && game_time() == restStartingGameTime;
                                } else {
                                    eventApplied = rest != nullptr
                                        && event.event.causedBy == scenarioCommand.sequence
                                        && rest->actorId == scenarioCommand.actorId
                                        && rest->minutes == smokeRestMinutes
                                        && rest->completed
                                        && rest->interrupted == smokeRestInterrupt
                                        && networkWorldApplyPeerRest(*rest)
                                        && networkWorldPendingRestMinutes() == 0
                                        && game_time() == rest->gameTime;
                                    if (eventApplied) {
                                        restCompletionGameTime = rest->gameTime;
                                        restCompletionInterrupted = rest->interrupted;
                                    }
                                }
                            } else if (event
                                && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && smokeScenario == SmokeScenario::Door) {
                                const auto* door = event ? std::get_if<DoorUseStartedEvent>(&event.event.payload) : nullptr;
                                eventApplied = door != nullptr
                                    && door->actorId == scenarioCommand.actorId
                                    && door->targetId == *scenarioTargetId
                                    && networkWorldApplyPeerDoorUse(*door);
                            } else if (event && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && smokeScenario == SmokeScenario::Movement) {
                                const auto* movement = event ? std::get_if<ActorMovementStartedEvent>(&event.event.payload) : nullptr;
                                eventApplied = movement != nullptr
                                    && movement->actorId == scenarioCommand.actorId
                                    && movement->startingTile == scenarioStartingTile
                                    && movement->destinationTile == scenarioDestinationTile
                                    && movement->elevation == scenarioActor->elevation
                                    && !movement->running
                                    && !movement->path.empty()
                                    && networkWorldApplyPeerMove(*movement);
                            } else if (event && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && smokeScenario == SmokeScenario::Pickup) {
                                if (receivedEventCount == 0) {
                                    const auto* pickup = std::get_if<ItemPickupStartedEvent>(&event.event.payload);
                                    eventApplied = pickup != nullptr
                                        && pickup->actorId == scenarioCommand.actorId
                                        && pickup->targetId == *scenarioTargetId
                                        && networkWorldApplyPeerPickup(*pickup);
                                } else {
                                    const auto* pickup = std::get_if<ItemPickupCompletedEvent>(&event.event.payload);
                                    eventApplied = pickup != nullptr
                                        && pickup->actorId == scenarioCommand.actorId
                                        && pickup->targetId == *scenarioTargetId
                                        && pickup->succeeded
                                        && pickup->quantity > 0
                                        && networkWorldApplyPeerPickupCompletion(*pickup);
                                }
                            } else if (event && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && smokeScenario == SmokeScenario::Loot) {
                                const auto* loot = std::get_if<LootStartedEvent>(&event.event.payload);
                                eventApplied = loot != nullptr
                                    && loot->actorId == scenarioCommand.actorId
                                    && loot->targetId == *scenarioTargetId
                                    && networkWorldApplyPeerLoot(*loot);
                            } else if (event && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && smokeScenario == SmokeScenario::PlayerTransfer) {
                                const auto* transfer = std::get_if<InventoryTransferredEvent>(&event.event.payload);
                                eventApplied = transfer != nullptr
                                    && transfer->actorId == scenarioCommand.actorId
                                    && transfer->sourceId == EntityId { kGuestPlayerId.value }
                                    && transfer->destinationId == EntityId { kHostPlayerId.value }
                                    && transfer->itemId == *scenarioTargetId
                                    && transfer->quantity == 3
                                    && transfer->sourceQuantity == 7
                                    && isValid(transfer->remainderItemId)
                                    && transfer->itemDescriptor.pid == PROTO_ID_MONEY
                                    && networkWorldApplyInventoryTransfer(*transfer)
                                    && item_caps_total(networkWorldPlayerActor(kHostPlayerId)) == 3
                                    && item_caps_total(networkWorldPlayerActor(kGuestPlayerId)) == 4;
                            } else if (event && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && smokeScenario == SmokeScenario::Skill) {
                                const auto* skill = std::get_if<SkillUseStartedEvent>(&event.event.payload);
                                eventApplied = skill != nullptr
                                    && skill->actorId == scenarioCommand.actorId
                                    && skill->targetId == *scenarioTargetId
                                    && skill->skill == ExplorationSkill::Traps
                                && networkWorldApplyPeerSkillUse(*skill);
                            } else if (event && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && smokeScenario == SmokeScenario::Container) {
                                const auto* skill = std::get_if<SkillUseStartedEvent>(&event.event.payload);
                                eventApplied = skill != nullptr
                                    && skill->actorId == scenarioCommand.actorId
                                    && skill->targetId == *scenarioTargetId
                                    && skill->skill == ExplorationSkill::Lockpick
                                    && networkWorldApplyPeerSkillUse(*skill);
                            } else if (event && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && smokeScenario == SmokeScenario::Scenery) {
                                const auto* skill = std::get_if<SkillUseStartedEvent>(&event.event.payload);
                                eventApplied = skill != nullptr
                                    && skill->actorId == scenarioCommand.actorId
                                    && skill->targetId == *scenarioTargetId
                                    && skill->skill == ExplorationSkill::Science
                                    && networkWorldApplyPeerSkillUse(*skill);
                            } else if (event && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && smokeScenario == SmokeScenario::Quest) {
                                const auto* itemUse = std::get_if<ItemUseStartedEvent>(&event.event.payload);
                                eventApplied = itemUse != nullptr
                                    && itemUse->actorId == scenarioCommand.actorId
                                    && itemUse->itemId == questFixture->itemId
                                    && itemUse->targetId == questFixture->targetId
                                    && networkWorldApplyPeerItemUse(*itemUse);
                            } else if (event && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && smokeScenario == SmokeScenario::Elevation) {
                                const auto* elevator = std::get_if<ElevatorTransitionedEvent>(&event.event.payload);
                                eventApplied = elevator != nullptr
                                    && elevator->actorId == scenarioCommand.actorId
                                    && elevator->elevatorType == elevatorFixture->elevatorType
                                    && elevator->placements.size() == 2
                                    && elevator->placements[0].playerId == kHostPlayerId
                                    && elevator->placements[0].elevation == elevatorFixture->sourceElevation
                                    && elevator->placements[0].tile == elevatorFixture->hostTile
                                    && elevator->placements[1].playerId == kGuestPlayerId
                                    && elevator->placements[1].elevation == elevatorFixture->destinationElevation
                                    && networkWorldApplyPeerElevator(*elevator);
                            } else if (event && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && smokeScenario == SmokeScenario::MapTransition) {
                                const auto* elevator = std::get_if<ElevatorTransitionedEvent>(&event.event.payload);
                                eventApplied = elevator != nullptr
                                    && elevator->actorId == scenarioCommand.actorId
                                    && elevator->elevatorType == mapTransitionFixture->elevatorType
                                    && elevator->map == mapTransitionFixture->destinationMap
                                    && !elevator->placements.empty()
                                    && std::all_of(elevator->placements.begin(), elevator->placements.end(),
                                        [&](const PlayerTransitionPlacement& placement) {
                                            return placement.elevation == mapTransitionFixture->destinationElevation;
                                        })
                                    && networkWorldApplyPeerElevator(*elevator);
                            } else if (event && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && smokeScenario == SmokeScenario::ExitGrid) {
                                const auto* exitGrid = std::get_if<ExitGridTransitionedEvent>(&event.event.payload);
                                eventApplied = exitGrid != nullptr
                                    && exitGrid->actorId == scenarioCommand.actorId
                                    && exitGrid->exitId == exitGridFixture->exitId
                                    && exitGrid->map == exitGridFixture->destinationMap
                                    && exitGrid->placements.size() == 2
                                    && networkWorldApplyPeerExitGrid(*exitGrid);
                            } else if (event && event.event.sequence == expectedEventSequence
                                && event.event.causedBy == scenarioCommand.sequence
                                && isSceneryTransitionSmokeScenario()) {
                                const auto* transition = std::get_if<SceneryTransitionedEvent>(&event.event.payload);
                                eventApplied = transition != nullptr
                                    && transition->actorId == scenarioCommand.actorId
                                    && transition->transitionId == sceneryTransitionFixture->transitionId
                                    && transition->map == sceneryTransitionFixture->map
                                    && transition->placements.size() == 2
                                    && networkWorldApplyPeerSceneryTransition(*transition);
                            }
                            if (eventApplied) {
                                receivedEventCount++;
                            }
                        } else if (decoded.envelope.kind == MessageKind::Combat) {
                            SnapshotDecodeResult state = decodeSnapshot(decoded.envelope.payload);
                            WorldSnapshot localState;
                            anim_stop();
                            bool boundaryMatches = state
                                && state.snapshot.lastIncludedEvent == scenarioFinalEventSequence;
                            bool stateApplied = boundaryMatches
                                && networkWorldApplyAuthoritativeState(state.snapshot);
                            bool localCaptured = stateApplied
                                && networkWorldCaptureAuthoritativeState(scenarioFinalEventSequence, localState);
                            stateConverged = localCaptured;
                            if (localCaptured) {
                                SnapshotDigestResult expectedDigest = computeSnapshotDigest(state.snapshot);
                                SnapshotDigestResult actualDigest = computeSnapshotDigest(localState);
                                stateConverged = expectedDigest && actualDigest
                                    && expectedDigest.digest == actualDigest.digest;
                                stateConverged = stateConverged
                                    && worldMapStateMatchesFixture(localState.worldMap);
                                if (stateConverged && smokeScenario == SmokeScenario::Quest) {
                                    stateConverged = networkWorldVerifyQuestSmokeTest(*questFixture);
                                } else if (stateConverged && smokeScenario == SmokeScenario::Elevation) {
                                    stateConverged = networkWorldVerifyElevatorSmokeTest(*elevatorFixture);
                                } else if (stateConverged && smokeScenario == SmokeScenario::MapTransition) {
                                    stateConverged = networkWorldVerifyMapTransitionSmokeTest(*mapTransitionFixture);
                                } else if (stateConverged && smokeScenario == SmokeScenario::ExitGrid) {
                                    stateConverged = networkWorldVerifyExitGridSmokeTest(*exitGridFixture);
                                } else if (stateConverged && isSceneryTransitionSmokeScenario()) {
                                    stateConverged = networkWorldVerifySceneryTransitionSmokeTest(*sceneryTransitionFixture);
                                } else if (stateConverged && smokeScenario == SmokeScenario::Rest) {
                                    stateConverged = restTimeReached(restCompletionGameTime)
                                        && restCompletionInterrupted == smokeRestInterrupt
                                        && game_time() == restCompletionGameTime
                                        && networkWorldPendingRestMinutes() == 0
                                        && networkWorldPhase() == SessionPhase::Exploration
                                        && restHealed();
                                }
                            }
                            if (!stateConverged) {
                                std::fprintf(stderr,
                                    "Multiplayer scenario checkpoint: decoded=%d boundary=%d applied=%d captured=%d.\n",
                                    state ? 1 : 0,
                                    boundaryMatches ? 1 : 0,
                                    stateApplied ? 1 : 0,
                                    localCaptured ? 1 : 0);
                                if (state && localCaptured) {
                                    SnapshotDigestResult expectedDigest = computeSnapshotDigest(state.snapshot);
                                    SnapshotDigestResult actualDigest = computeSnapshotDigest(localState);
                                    std::fprintf(stderr,
                                        "Multiplayer scenario divergence: section=%d expected=%llu actual=%llu.\n",
                                        static_cast<int>(firstDivergentSection(expectedDigest.digest, actualDigest.digest)),
                                        static_cast<unsigned long long>(expectedDigest.digest.overall),
                                        static_cast<unsigned long long>(actualDigest.digest.overall));
                                }
                            }
                        } else {
                            setStatus("MULTIPLAYER SMOKE TEST FAILED: UNEXPECTED GAMEPLAY MESSAGE");
                            break;
                        }
                    }
                    if (!transport->isConnected()
                        && (!receivedResult || receivedEventCount < scenarioFinalEventSequence.value || !stateConverged)) {
                        setStatus("MULTIPLAYER SMOKE TEST FAILED: GAMEPLAY TRANSPORT DISCONNECTED");
                        break;
                    }
                    if (!receivedResult || receivedEventCount < scenarioFinalEventSequence.value || !stateConverged) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                }
                gameplayPassed = receivedResult
                    && receivedEventCount == scenarioFinalEventSequence.value
                    && stateConverged;
            } else {
                std::optional<GameCommand> receivedCommand;
                while (std::chrono::steady_clock::now() < deadline && !receivedCommand.has_value()) {
                    transport->poll();
                    while (std::optional<Packet> packet = transport->receive()) {
                        ProtocolDecodeResult decoded = decodeEnvelope(*packet);
                        if (!decoded || decoded.envelope.sessionId != sessionId
                            || decoded.envelope.sequence != nextReceiveSequence++) {
                            setStatus("MULTIPLAYER SMOKE TEST FAILED: INVALID GAMEPLAY ENVELOPE");
                            break;
                        }
                        GameCommandDecodeResult command = decodeGameCommand(decoded.envelope);
                        bool payloadMatches = false;
                        if (command) {
                            if (smokeScenario == SmokeScenario::Door) {
                                const auto* door = std::get_if<InteractCommand>(&command.command.payload);
                                payloadMatches = door != nullptr && door->targetId == *scenarioTargetId;
                            } else if (smokeScenario == SmokeScenario::Pickup) {
                                const auto* pickup = std::get_if<PickupCommand>(&command.command.payload);
                                payloadMatches = pickup != nullptr && pickup->targetId == *scenarioTargetId;
                            } else if (smokeScenario == SmokeScenario::Loot) {
                                const auto* loot = std::get_if<LootCommand>(&command.command.payload);
                                payloadMatches = loot != nullptr && loot->targetId == *scenarioTargetId;
                            } else if (smokeScenario == SmokeScenario::PlayerTransfer) {
                                const auto* transfer = std::get_if<InventoryTransferCommand>(&command.command.payload);
                                payloadMatches = transfer != nullptr
                                    && transfer->sourceId == EntityId { kGuestPlayerId.value }
                                    && transfer->destinationId == EntityId { kHostPlayerId.value }
                                    && transfer->itemId == *scenarioTargetId
                                    && transfer->quantity == 3
                                    && transfer->sourceQuantity == 7
                                    && transfer->itemDescriptor.pid == PROTO_ID_MONEY;
                            } else if (smokeScenario == SmokeScenario::Skill) {
                                const auto* skill = std::get_if<UseSkillCommand>(&command.command.payload);
                                payloadMatches = skill != nullptr
                                    && skill->targetId == *scenarioTargetId
                                    && skill->skill == ExplorationSkill::Traps;
                            } else if (smokeScenario == SmokeScenario::Scenery) {
                                const auto* skill = std::get_if<UseSkillCommand>(&command.command.payload);
                                payloadMatches = skill != nullptr
                                    && skill->targetId == *scenarioTargetId
                                    && skill->skill == ExplorationSkill::Science;
                            } else if (smokeScenario == SmokeScenario::Container) {
                                const auto* skill = std::get_if<UseSkillCommand>(&command.command.payload);
                                payloadMatches = skill != nullptr
                                    && skill->targetId == *scenarioTargetId
                                    && skill->skill == ExplorationSkill::Lockpick;
                            } else if (smokeScenario == SmokeScenario::Quest) {
                                const auto* itemUse = std::get_if<UseItemOnCommand>(&command.command.payload);
                                payloadMatches = itemUse != nullptr
                                    && itemUse->itemId == questFixture->itemId
                                    && itemUse->targetId == questFixture->targetId;
                            } else if (smokeScenario == SmokeScenario::Elevation) {
                                const auto* elevator = std::get_if<ElevatorCommand>(&command.command.payload);
                                payloadMatches = elevator != nullptr
                                    && elevator->elevatorType == elevatorFixture->elevatorType
                                    && elevator->destinationLevel == elevatorFixture->destinationLevel;
                            } else if (smokeScenario == SmokeScenario::MapTransition) {
                                const auto* elevator = std::get_if<ElevatorCommand>(&command.command.payload);
                                payloadMatches = elevator != nullptr
                                    && elevator->elevatorType == mapTransitionFixture->elevatorType
                                    && elevator->destinationLevel == mapTransitionFixture->destinationLevel;
                            } else if (smokeScenario == SmokeScenario::ExitGrid) {
                                const auto* exitGrid = std::get_if<ExitGridCommand>(&command.command.payload);
                                payloadMatches = exitGrid != nullptr
                                    && exitGrid->exitId == exitGridFixture->exitId;
                            } else if (isSceneryTransitionSmokeScenario()) {
                                const auto* transition = std::get_if<SceneryTransitionCommand>(&command.command.payload);
                                payloadMatches = transition != nullptr
                                    && transition->transitionId == sceneryTransitionFixture->transitionId;
                            } else if (smokeScenario == SmokeScenario::Rest) {
                                const auto* rest = std::get_if<RestCommand>(&command.command.payload);
                                payloadMatches = rest != nullptr && rest->minutes == smokeRestMinutes;
                            } else {
                                const auto* movement = std::get_if<MoveCommand>(&command.command.payload);
                                payloadMatches = movement != nullptr
                                    && movement->destinationTile == scenarioDestinationTile
                                    && movement->elevation == scenarioActor->elevation
                                    && !movement->running;
                            }
                        }
                        if (!payloadMatches || command.command.sequence != scenarioCommand.sequence
                            || command.command.playerId != scenarioCommand.playerId
                            || command.command.actorId != scenarioCommand.actorId
                            || command.command.expectedPhase != scenarioCommand.expectedPhase
                            || command.command.expectedPhaseRevision != scenarioCommand.expectedPhaseRevision) {
                            std::fprintf(stderr,
                                "Smoke command mismatch: payload=%d type=%zu/%zu sequence=%llu/%llu player=%u/%u actor=%u/%u phase=%d/%d revision=%u/%u.\n",
                                payloadMatches,
                                command.command.payload.index(),
                                scenarioCommand.payload.index(),
                                static_cast<unsigned long long>(command.command.sequence.value),
                                static_cast<unsigned long long>(scenarioCommand.sequence.value),
                                command.command.playerId.value,
                                scenarioCommand.playerId.value,
                                command.command.actorId.value,
                                scenarioCommand.actorId.value,
                                static_cast<int>(command.command.expectedPhase),
                                static_cast<int>(scenarioCommand.expectedPhase),
                                command.command.expectedPhaseRevision,
                                scenarioCommand.expectedPhaseRevision);
                            if (const auto* receivedMove = std::get_if<MoveCommand>(&command.command.payload)) {
                                const auto* expectedMove = std::get_if<MoveCommand>(&scenarioCommand.payload);
                                if (expectedMove != nullptr) {
                                    std::fprintf(stderr,
                                        "Smoke move mismatch: tile=%d/%d elevation=%d/%d running=%d/%d.\n",
                                        receivedMove->destinationTile, expectedMove->destinationTile,
                                        receivedMove->elevation, expectedMove->elevation,
                                        receivedMove->running, expectedMove->running);
                                }
                            }
                            setStatus("MULTIPLAYER SMOKE TEST FAILED: INVALID SCENARIO COMMAND");
                            break;
                        }
                        receivedCommand = command.command;
                    }
                    if (!transport->isConnected() && !receivedCommand.has_value()) {
                        setStatus("MULTIPLAYER SMOKE TEST FAILED: GAMEPLAY TRANSPORT DISCONNECTED");
                        break;
                    }
                    if (!receivedCommand.has_value()) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                }

                if (receivedCommand.has_value()) {
                    AuthoritativeCommandResult outcome = networkWorldProcessCommand(*receivedCommand);
                    Object* scenarioTarget = scenarioTargetId.has_value()
                        ? networkWorldFindObject(*scenarioTargetId)
                        : nullptr;
                    std::optional<GameEvent> pickupCompletion;
                    auto actionDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
                    auto actionComplete = [&]() {
                        switch (smokeScenario) {
                        case SmokeScenario::Movement:
                            return scenarioActor->tile == scenarioDestinationTile;
                        case SmokeScenario::Door:
                            return anim_busy(scenarioActor) != -1 && anim_busy(scenarioTarget) != -1;
                        case SmokeScenario::Pickup:
                            return pickupCompletion.has_value();
                        case SmokeScenario::Loot:
                            return true;
                        case SmokeScenario::PlayerTransfer:
                            return item_caps_total(networkWorldPlayerActor(kHostPlayerId)) == 3
                                && item_caps_total(networkWorldPlayerActor(kGuestPlayerId)) == 4;
                        case SmokeScenario::Skill:
                            return anim_busy(scenarioActor) != -1;
                        case SmokeScenario::Scenery:
                            return anim_busy(scenarioActor) != -1;
                        case SmokeScenario::Container:
                            return anim_busy(scenarioActor) != -1;
                        case SmokeScenario::Quest:
                            return anim_busy(scenarioActor) != -1
                                && networkWorldFindObject(questFixture->itemId) == nullptr;
                        case SmokeScenario::Elevation:
                            return networkWorldVerifyElevatorSmokeTest(*elevatorFixture);
                        case SmokeScenario::MapTransition:
                            return networkWorldVerifyMapTransitionSmokeTest(*mapTransitionFixture);
                        case SmokeScenario::ExitGrid:
                            return networkWorldVerifyExitGridSmokeTest(*exitGridFixture);
                        case SmokeScenario::Stairs:
                        case SmokeScenario::TypedStairsIndependent:
                        case SmokeScenario::TypedStairsCrossMap:
                            return networkWorldVerifySceneryTransitionSmokeTest(*sceneryTransitionFixture);
                        case SmokeScenario::Rest:
                            return restTimeReached(game_time())
                                && networkWorldPendingRestMinutes() == 0
                                && networkWorldPhase() == SessionPhase::Exploration
                                && restHealed();
                        }
                        return false;
                    };
                    while (!actionComplete() && std::chrono::steady_clock::now() < actionDeadline) {
                        object_animate();
                        if (smokeScenario == SmokeScenario::Pickup) {
                            while (std::optional<GameEvent> deferred = networkWorldTakeDeferredEvent()) {
                                if (std::holds_alternative<ItemPickupCompletedEvent>(deferred->payload)) {
                                    pickupCompletion = std::move(*deferred);
                                    break;
                                }
                            }
                        }
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                    bool objectMutated = (smokeScenario != SmokeScenario::Scenery
                                             || networkWorldMutateScenerySmokeTest(*scenarioTargetId))
                        && (smokeScenario != SmokeScenario::Container
                            || networkWorldMutateContainerSmokeTest(*scenarioTargetId));
                    if (!objectMutated) {
                        setStatus("MULTIPLAYER SMOKE TEST FAILED: OBJECT MUTATION FIXTURE");
                    }
                    if (smokeWorldMapState) {
                        WorldMapState changedWorldMap = initialWorldMap;
                        changedWorldMap.specialEncounters ^= 1;
                        changedWorldMap.grid[42] = changedWorldMap.grid[42] == 0 ? 1 : 0;
                        changedWorldMap.knownTownEntrances[4]
                            = changedWorldMap.knownTownEntrances[4] == 0 ? 1 : 0;
                        changedWorldMap.x = 1325;
                        changedWorldMap.y = 325; // Two city-terrain pixels move without a time tick.
                        int savedVaultWater = game_global_vars[GVAR_VAULT_WATER];
                        int savedVatsCountdown = game_global_vars[GVAR_VATS_COUNTDOWN];
                        int savedMasterCountdown = game_global_vars[GVAR_COUNTDOWN_TO_DESTRUCTION];
                        game_global_vars[GVAR_VAULT_WATER] = 1;
                        game_global_vars[GVAR_VATS_COUNTDOWN] = 0;
                        game_global_vars[GVAR_COUNTDOWN_TO_DESTRUCTION] = 0;
                        int beforeTravelTime = game_time();
                        bool travelStarted = worldmap_apply_state(changedWorldMap)
                            && worldmap_authoritative_travel_begin(1328, 325);
                        WorldMapTravelStepResult travelStep = worldmap_authoritative_travel_step();
                        worldmap_authoritative_travel_cancel();
                        game_global_vars[GVAR_VAULT_WATER] = savedVaultWater;
                        game_global_vars[GVAR_VATS_COUNTDOWN] = savedVatsCountdown;
                        game_global_vars[GVAR_COUNTDOWN_TO_DESTRUCTION] = savedMasterCountdown;
                        objectMutated = objectMutated && travelStarted
                            && travelStep.status == WorldMapTravelStepStatus::Moving
                            && travelStep.x == 1327 && travelStep.y == 325
                            && travelStep.gameTime == beforeTravelTime;
                    }
                    if (smokeScenario == SmokeScenario::Door && outcome.event.has_value()) {
                        auto* door = std::get_if<DoorUseStartedEvent>(&outcome.event->payload);
                        if (door != nullptr && scenarioTarget != nullptr) {
                            door->open = obj_is_open(scenarioTarget) != 0;
                            door->locked = obj_is_locked(scenarioTarget);
                            door->frame = scenarioTarget->frame;
                        }
                    }
                    if (outcome.event.has_value()) {
                        if (smokeScenario == SmokeScenario::Rest) {
                            const auto* rest = std::get_if<RestStateChangedEvent>(&outcome.event->payload);
                            if (rest != nullptr && rest->completed) {
                                restCompletionGameTime = rest->gameTime;
                                restCompletionInterrupted = rest->interrupted;
                            }
                        }
                        authoritativeEvents.push_back(*outcome.event);
                    }
                    if (pickupCompletion.has_value()) {
                        pickupCompletion->sequence = scenarioFinalEventSequence;
                        authoritativeEvents.push_back(std::move(*pickupCompletion));
                    }
                    WorldSnapshot state;
                    std::vector<std::uint8_t> statePayload;
                    anim_stop();
                    bool accepted = outcome.result.status == CommandStatus::Accepted;
                    bool scenarioCompleted = actionComplete();
                    bool questCompleted = smokeScenario != SmokeScenario::Quest
                        || networkWorldVerifyQuestSmokeTest(*questFixture);
                    bool elevationCompleted = smokeScenario != SmokeScenario::Elevation
                        || networkWorldVerifyElevatorSmokeTest(*elevatorFixture);
                    bool mapTransitionCompleted = smokeScenario != SmokeScenario::MapTransition
                        || networkWorldVerifyMapTransitionSmokeTest(*mapTransitionFixture);
                    bool exitGridCompleted = smokeScenario != SmokeScenario::ExitGrid
                        || networkWorldVerifyExitGridSmokeTest(*exitGridFixture);
                    bool sceneryTransitionCompleted = !isSceneryTransitionSmokeScenario()
                        || networkWorldVerifySceneryTransitionSmokeTest(*sceneryTransitionFixture);
                    bool restCompleted = smokeScenario != SmokeScenario::Rest
                        || (restTimeReached(restCompletionGameTime)
                            && restCompletionInterrupted == smokeRestInterrupt
                            && game_time() == restCompletionGameTime
                            && networkWorldPendingRestMinutes() == 0
                            && networkWorldPhase() == SessionPhase::Exploration
                            && restHealed());
                    bool captured = accepted
                        && scenarioCompleted
                        && questCompleted
                        && elevationCompleted
                        && mapTransitionCompleted
                        && exitGridCompleted
                        && sceneryTransitionCompleted
                        && restCompleted
                        && objectMutated
                        && authoritativeEvents.size() == scenarioFinalEventSequence.value
                        && networkWorldCaptureAuthoritativeState(scenarioFinalEventSequence, state)
                        && worldMapStateMatchesFixture(state.worldMap);
                    SnapshotError snapshotError = captured
                        ? encodeSnapshot(state, statePayload)
                        : SnapshotError::None;
                    bool validOutcome = captured && snapshotError == SnapshotError::None;
                    if (!validOutcome) {
                        std::fprintf(stderr,
                            "Multiplayer scenario: accepted=%d event=%d action=%d captured=%d snapshot=%d rejection=%d.\n",
                            accepted ? 1 : 0,
                            outcome.event.has_value() ? 1 : 0,
                            scenarioCompleted ? 1 : 0,
                            captured ? 1 : 0,
                            captured ? static_cast<int>(snapshotError) : -1,
                            static_cast<int>(outcome.result.rejection));
                        if (smokeScenario == SmokeScenario::Rest) {
                            Object* restHost = networkWorldPlayerActor(kHostPlayerId);
                            Object* restGuest = networkWorldPlayerActor(kGuestPlayerId);
                            std::fprintf(stderr,
                                "Multiplayer rest: time=%d start=%d expected_delta=%d event_time=%d pending=%d phase=%d host_hp=%d/%d guest_hp=%d/%d.\n",
                                game_time(),
                                restStartingGameTime,
                                restExpectedMinutes * 600,
                                restCompletionGameTime,
                                networkWorldPendingRestMinutes(),
                                static_cast<int>(networkWorldPhase()),
                                restHost != nullptr ? critter_get_hits(restHost) : -1,
                                restHostInitialHits,
                                restGuest != nullptr ? critter_get_hits(restGuest) : -1,
                                restGuestInitialHits);
                        }
                    }

                    ProtocolEnvelope resultEnvelope;
                    resultEnvelope.sessionId = sessionId;
                    resultEnvelope.sequence = nextSendSequence++;
                    std::vector<std::uint8_t> resultPacket;
                    gameplayPassed = validOutcome
                        && encodeCommandResult(outcome.result, resultEnvelope) == GameplayWireError::None
                        && encodeEnvelope(resultEnvelope, resultPacket) == ProtocolError::None
                        && transport->send(std::move(resultPacket)) == TransportSendResult::Sent;
                    for (const GameEvent& event : authoritativeEvents) {
                        ProtocolEnvelope eventEnvelope;
                        eventEnvelope.sessionId = sessionId;
                        eventEnvelope.sequence = nextSendSequence++;
                        std::vector<std::uint8_t> eventPacket;
                        gameplayPassed = gameplayPassed
                            && encodeGameEvent(event, eventEnvelope) == GameplayWireError::None
                            && encodeEnvelope(eventEnvelope, eventPacket) == ProtocolError::None
                            && transport->send(std::move(eventPacket)) == TransportSendResult::Sent;
                    }
                    ProtocolEnvelope stateEnvelope;
                    stateEnvelope.kind = MessageKind::Combat;
                    stateEnvelope.sessionId = sessionId;
                    stateEnvelope.sequence = nextSendSequence++;
                    stateEnvelope.payload = std::move(statePayload);
                    std::vector<std::uint8_t> statePacket;
                    gameplayPassed = gameplayPassed
                        && encodeEnvelope(stateEnvelope, statePacket) == ProtocolError::None
                        && transport->send(std::move(statePacket)) == TransportSendResult::Sent;
                    if (gameplayPassed) {
                        // Give the non-blocking socket a chance to flush before this test process exits.
                        for (int attempt = 0; attempt < 50 && transport->isConnected(); attempt++) {
                            transport->poll();
                            std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        }
                    }
                }
            }

            EngineExecutionProbeCounts scenarioProbeCounts;
            bool scenarioAuthorityPassed = true;
            if (isAuthorityProbedSmokeScenario()) {
                scenarioProbeCounts = engineExecutionProbeEnd();
                scenarioAuthorityPassed = launchOptions.mode == NetworkLaunchMode::Host
                    ? ((smokeScenario != SmokeScenario::Quest && !isSceneryTransitionSmokeScenario())
                            || scenarioProbeCounts.scriptProcedures > 0)
                        && scenarioProbeCounts.combatAttacks == 0
                    : scenarioProbeCounts.scriptProcedures == 0
                        && scenarioProbeCounts.combatAttacks == 0
                        && scenarioProbeCounts.randomDraws == 0;
            }

            if (!gameplayPassed || !scenarioAuthorityPassed) {
                if (runtimeStatus.find("SMOKE TEST FAILED") == std::string::npos) {
                    setStatus(!scenarioAuthorityPassed
                            ? "MULTIPLAYER SMOKE TEST FAILED: SCENARIO AUTHORITY PROBE"
                            : "MULTIPLAYER SMOKE TEST FAILED: GAMEPLAY WIRE EXCHANGE");
                }
                break;
            }

            if (isAuthorityProbedSmokeScenario()) {
                authorityProbeCounts = scenarioProbeCounts;
            } else if (smokeScenario == SmokeScenario::Elevation) {
                // The transition event itself is applied under the execution probe
                // above. The standard door/attack probe assumes both actors remain
                // on the entrance elevation, which is deliberately false here.
                authorityProbeCounts = {};
            } else if (!networkWorldRunEngineAuthoritySmokeTest(authorityProbeCounts)) {
                setStatus("MULTIPLAYER SMOKE TEST FAILED: ENGINE AUTHORITY PROBE");
                break;
            }

            transport->close();

            bool reconnectPassed = false;
            if (launchOptions.mode == NetworkLaunchMode::Join) {
                std::optional<TransportPeerIdentity> identity = bootstrap.peerIdentity();
                TcpConnectResult reconnect = identity.has_value()
                    ? connectTcp(launchOptions.address, launchOptions.port, 5000, identity)
                    : TcpConnectResult {};
                if (reconnect) {
                    reconnectPassed = sendReconnectHandshake(*reconnect.transport,
                        ReconnectHello { sessionId, kGuestPlayerId, bootstrap.reconnectToken(), EventSequence {} });
                    bool welcomed = false;
                    std::uint64_t replayedEventCount = 0;
                    while (reconnectPassed && std::chrono::steady_clock::now() < deadline
                        && (!welcomed || replayedEventCount < scenarioFinalEventSequence.value)) {
                        reconnect.transport->poll();
                        while (std::optional<Packet> packet = reconnect.transport->receive()) {
                            ProtocolDecodeResult decoded = decodeEnvelope(*packet);
                            if (!decoded || decoded.envelope.sessionId != sessionId) {
                                reconnectPassed = false;
                                break;
                            }
                            if (decoded.envelope.sequence == 1 && decoded.envelope.kind == MessageKind::Handshake) {
                                HandshakeDecodeResult handshake = decodeHandshakeMessage(decoded.envelope);
                                const ReconnectWelcome* welcome = handshake
                                    ? std::get_if<ReconnectWelcome>(&handshake.message)
                                    : nullptr;
                                welcomed = welcome != nullptr
                                    && welcome->sessionId == sessionId
                                    && welcome->latestEvent == scenarioFinalEventSequence;
                            } else if (decoded.envelope.sequence == replayedEventCount + 2
                                && decoded.envelope.kind == MessageKind::Event) {
                                GameEventDecodeResult event = decodeGameEvent(decoded.envelope);
                                if (event
                                    && event.event.sequence == EventSequence { replayedEventCount + 1 }
                                    && event.event.causedBy == scenarioCommand.sequence) {
                                    replayedEventCount++;
                                } else {
                                    reconnectPassed = false;
                                    break;
                                }
                            } else {
                                reconnectPassed = false;
                                break;
                            }
                        }
                        if (!reconnect.transport->isConnected()
                            && (!welcomed || replayedEventCount < scenarioFinalEventSequence.value)) {
                            reconnectPassed = false;
                        }
                        if (!welcomed || replayedEventCount < scenarioFinalEventSequence.value) {
                            std::this_thread::sleep_for(std::chrono::milliseconds(1));
                        }
                    }
                    reconnectPassed = reconnectPassed
                        && welcomed
                        && replayedEventCount == scenarioFinalEventSequence.value;
                }
            } else {
                std::unique_ptr<Transport> resumed;
                while (std::chrono::steady_clock::now() < deadline && resumed == nullptr) {
                    resumed = bootstrap.acceptReconnectTransport();
                    if (resumed == nullptr) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                }
                std::optional<ReconnectHello> hello;
                while (resumed != nullptr && std::chrono::steady_clock::now() < deadline && !hello.has_value()) {
                    std::optional<HandshakeMessage> handshake = receiveReconnectHandshake(*resumed);
                    if (handshake.has_value()) {
                        if (const auto* decoded = std::get_if<ReconnectHello>(&*handshake)) {
                            hello = *decoded;
                        }
                    }
                    if (!hello.has_value()) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                }
                if (resumed != nullptr
                    && hello.has_value()
                    && hello->sessionId == sessionId
                    && hello->playerId == kGuestPlayerId
                    && hello->lastAppliedEvent == EventSequence {}
                    && reconnectTokensEqual(hello->reconnectToken, bootstrap.reconnectToken())) {
                    ProtocolEnvelope eventEnvelope;
                    eventEnvelope.sessionId = sessionId;
                    reconnectPassed = sendReconnectHandshake(*resumed,
                        ReconnectWelcome { sessionId, scenarioFinalEventSequence });
                    for (std::size_t index = 0; reconnectPassed && index < authoritativeEvents.size(); index++) {
                        eventEnvelope.sequence = index + 2;
                        Packet eventPacket;
                        reconnectPassed = encodeGameEvent(authoritativeEvents[index], eventEnvelope) == GameplayWireError::None
                            && encodeEnvelope(eventEnvelope, eventPacket) == ProtocolError::None
                            && resumed->send(std::move(eventPacket)) == TransportSendResult::Sent;
                    }
                    for (int attempt = 0; reconnectPassed && attempt < 100; attempt++) {
                        resumed->poll();
                        std::this_thread::sleep_for(std::chrono::milliseconds(1));
                    }
                }
            }

            if (!reconnectPassed) {
                setStatus("MULTIPLAYER SMOKE TEST FAILED: TLS RECONNECT AND EVENT REPLAY");
                break;
            }

            std::fprintf(stdout,
                "MULTIPLAYER_SMOKE_TEST_PASS role=%s session=%llu local=%s peer=%s command=%s checkpoint=state-digest reconnect=tls-replay xp=party scripts=%u attacks=%u rng=%u\n",
                launchOptions.mode == NetworkLaunchMode::Host ? "host" : "guest",
                static_cast<unsigned long long>(sessionId.value),
                sheet.name.c_str(),
                peer->name.c_str(),
                smokeScenarioName(),
                authorityProbeCounts.scriptProcedures,
                authorityProbeCounts.combatAttacks,
                authorityProbeCounts.randomDraws);
            std::fflush(stdout);
            return peer != nullptr;
        }
        if (bootstrap.state() == NetworkBootstrapState::Rejected
            || bootstrap.state() == NetworkBootstrapState::Failed
            || (lobbyStarted && (lobby.state() == NetworkLobbyState::Rejected || lobby.state() == NetworkLobbyState::Failed))) {
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    std::fprintf(stdout, "MULTIPLAYER_SMOKE_TEST_FAIL status=%s\n", runtimeStatus.c_str());
    std::fflush(stdout);
    return false;
}

bool networkRuntimeStart()
{
    if (launchOptions.mode == NetworkLaunchMode::Disabled) {
        return true;
    }

    return startConfiguredRuntime();
}

bool networkRuntimeHost(std::uint16_t port)
{
    networkRuntimeDisconnect();
    launchOptions.mode = NetworkLaunchMode::Host;
    launchOptions.port = port;
    launchOptions.address.clear();
    return startConfiguredRuntime();
}

bool networkRuntimeJoin(const char* endpoint)
{
    std::string address;
    std::uint16_t port;
    if (endpoint == nullptr || !parseNetworkJoinEndpoint(endpoint, address, port)) {
        setStatus("MULTIPLAYER CONNECTION FAILED: INVALID HOST ADDRESS");
        return false;
    }

    networkRuntimeDisconnect();
    launchOptions.mode = NetworkLaunchMode::Join;
    launchOptions.address = address;
    launchOptions.port = port;
    return startConfiguredRuntime();
}

void networkRuntimeDisconnect()
{
    networkRuntimeStop();
    launchOptions = NetworkLaunchOptions {};
    pendingLocalSheet.reset();
    reportedState = NetworkBootstrapState::Disabled;
    setStatus("MULTIPLAYER: NOT CONNECTED");
}

NetworkLaunchMode networkRuntimeMode()
{
    return launchOptions.mode;
}

bool networkRuntimeIsGuestReplica()
{
    // Peer actor rebinding temporarily clears peerActor while the destination
    // map loads. Script/queue authority must remain disabled through that gap.
    return launchOptions.mode == NetworkLaunchMode::Join
        && networkWorldReplicaSessionActive();
}

std::size_t networkRuntimePlayerCount()
{
    return configuredPlayers;
}

std::uint16_t networkRuntimeHostPort()
{
    return configuredPlayers > 2 ? rosterBootstrap.port() : bootstrap.port();
}

bool networkRuntimeLobbySeatConnected(PlayerId playerId)
{
    if (networkRuntimeMode() == NetworkLaunchMode::Disabled || networkRuntimeFailed()) return false;
    if (networkRuntimeMode() == NetworkLaunchMode::Host) {
        if (playerId == kHostPlayerId) return networkRuntimeHostPort() != 0;
        if (configuredPlayers > 2) return rosterLobby.peerConnected(playerId);
        return networkRuntimeConnected() && playerId == kGuestPlayerId;
    }
    if (!networkRuntimeConnected()) return false;
    // The guest learns about other guests through canonical character sheets.
    return playerId == kHostPlayerId || playerId == networkRuntimePresentedPlayerId()
        || networkRuntimeSheet(playerId) != nullptr;
}

bool networkRuntimeSetPlayerCount(std::size_t playerCount)
{
    if (playerCount < 2 || playerCount > kMaximumSessionPlayers || networkWorldActive()) return false;
    if (playerCount != configuredPlayers) networkRuntimeDisconnect();
    configuredPlayers = playerCount;
    return true;
}

const CharacterCreationSheet* networkRuntimeSheet(PlayerId playerId)
{
    if (configuredPlayers > 2 && !rosterGameplayStarted) return rosterLobby.sheet(playerId);
    return lobbyStarted ? lobby.sheet(playerId) : nullptr;
}

std::string networkRuntimePlayerName(PlayerId playerId)
{
    std::string name = networkWorldPlayerName(playerId);
    if (!name.empty()) return name;
    const auto* sheet = networkRuntimeSheet(playerId);
    return sheet != nullptr ? sheet->name : playerLabel(playerId);
}

bool networkRuntimeConnected()
{
    if (configuredPlayers > 2 && !rosterGameplayStarted) {
        return rosterPregameStarted && (rosterLobby.state() == NetworkLobbyState::Waiting
            || rosterLobby.state() == NetworkLobbyState::Ready);
    }
    return lobbyStarted && (lobby.state() == NetworkLobbyState::Waiting || lobby.state() == NetworkLobbyState::Ready);
}

bool networkRuntimeHostWorldActive()
{
    return launchOptions.mode == NetworkLaunchMode::Host
        && networkWorldActive();
}

bool networkRuntimeSaveAllowed()
{
#if !FALLOUT_ENABLE_MULTIPLAYER
    return true;
#else
    return !snapshotCapacityFailed();
#endif
}

bool networkRuntimeInitialWorldWaiting()
{
    return initialHostWorldWaiting;
}

bool networkRuntimeInitialAnimationDrainAllowed()
{
    return initialHostWorldWaiting && initialSetupAnimationDrain && !snapshotCapacityFailed()
        && networkWorldActive() && !networkWorldPartyDefeated() && game_user_wants_to_quit == 0;
}

bool networkRuntimeSimulationStopped()
{
    return initialHostWorldWaiting || !networkRuntimeSaveAllowed();
}

MultiplayerSaveError networkRuntimeCaptureSave(std::uint64_t generation,
    std::uint64_t saveDatDigest,
    MultiplayerSaveSidecar& sidecar)
{
    if (snapshotCapacityFailed()) return MultiplayerSaveError::PayloadTooLarge;
    if (!networkRuntimeHostWorldActive()) {
        return MultiplayerSaveError::PlayerMissing;
    }
    if (configuredPlayers > 2) {
        std::vector<std::pair<PlayerId, ReconnectToken>> credentials;
        for (const auto& peer : rosterBootstrap.peers()) credentials.emplace_back(peer.playerId, peer.reconnectToken);
        return networkWorldCaptureMultiplayerSave(generation, saveDatDigest, credentials, sidecar);
    }
    return networkWorldCaptureMultiplayerSave(generation, saveDatDigest,
        bootstrap.reconnectToken(), sidecar);
}

bool networkRuntimeStageLoadedSave(const MultiplayerSaveSidecar& sidecar,
    Object* savedGuestActor)
{
    return networkRuntimeStageLoadedSave(sidecar, { { kGuestPlayerId, savedGuestActor } });
}

bool networkRuntimeStageLoadedSave(const MultiplayerSaveSidecar& sidecar,
    const std::vector<std::pair<PlayerId, Object*>>& savedRemoteActors)
{
    if (launchOptions.mode != NetworkLaunchMode::Host || networkWorldActive()
        || validateMultiplayerSave(sidecar) != MultiplayerSaveError::None
        || sidecar.players.size() != configuredPlayers
        || savedRemoteActors.size() + 1 != configuredPlayers) return false;
    for (std::size_t index = 0; index < sidecar.players.size(); ++index) {
        if (sidecar.players[index].playerId.value != index + 1) return false;
    }
    for (std::size_t index = 0; index < savedRemoteActors.size(); ++index) {
        const auto& entry = savedRemoteActors[index];
        if (entry.first.value != index + 2 || entry.second == nullptr) return false;
        for (std::size_t previous = 0; previous < index; ++previous) {
            if (savedRemoteActors[previous].second == entry.second) return false;
        }
    }
    discardPendingLoadedSave();
    pendingLoadedSave = sidecar;
    pendingLoadedRemoteActors = savedRemoteActors;
    for (const auto& entry : pendingLoadedRemoteActors) {
        entry.second->flags |= OBJECT_NO_SAVE;
        entry.second->flags &= ~OBJECT_NO_REMOVE;
    }
    return true;
}

bool networkRuntimeSmokeTestMissingMovie()
{
    return smokeTestEnabled && smokeNativeStoryMissing && networkRuntimeIsGuestReplica();
}

void networkRuntimeStoryTick()
{
    if (storyPlaying) networkRuntimeBackgroundProcess();
}

static int playNativeStory(const StoryPresentationState& state)
{
    if (state.kind == StoryPresentationKind::Movie) return gmovie_play(state.movie, state.flags);
    if (state.kind == StoryPresentationKind::Slides) endgame_play_slides(state.slides);
    else endgame_play_finale(state.movie);
    return 0;
}

std::optional<int> networkRuntimePresentStory(StoryPresentationKind kind, int movie,
    std::uint32_t flags, const std::vector<int>& slides)
{
    if (storyPlaying || !networkWorldActive()
        || (kind == StoryPresentationKind::Movie && movie < MOVIE_VEXPLD)) return std::nullopt;
    // Replica scripts must never initiate a new presentation or choose outcomes.
    if (networkRuntimeIsGuestReplica()) return -1;
    StoryPresentationState state;
    state.revision = networkWorldStory().revision + 1;
    state.kind = kind;
    state.movie = movie;
    state.flags = flags;
    state.slides = slides;
    if (!networkWorldBeginStory(state)) {
        std::fprintf(stderr, "Story begin rejected: revision=%llu previous=%llu active=%d mode=%d\n",
            static_cast<unsigned long long>(state.revision), static_cast<unsigned long long>(networkWorldStory().revision),
            networkWorldStory().active, static_cast<int>(launchOptions.mode));
        return -1;
    }
    bool mapWasEnabled = map_disable_bk_processes();
    struct MapScope {
        bool restoreEnabled;
        ~MapScope() { if (restoreEnabled) map_enable_bk_processes(); else map_disable_bk_processes(); }
    } mapScope { mapWasEnabled };
    WorldSnapshot checkpoint;
    bool captured = false;
    auto captureDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    do {
        captured = networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), checkpoint);
        if (captured) break;
        // Native movie callers may already have disabled object_animate.
        // Let an existing action finish before taking the complete checkpoint.
        map_enable_bk_processes();
        process_bk();
        map_disable_bk_processes();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } while (std::chrono::steady_clock::now() < captureDeadline && !networkRuntimeFailed());
    if (!captured || validateSnapshot(checkpoint) != SnapshotError::None) {
        setStatus("MULTIPLAYER STORY CHECKPOINT FAILED");
        storyFailed = true;
        game_user_wants_to_quit = 2;
        networkWorldFinishStory();
        return -1;
    }
    if (lobby.state() == NetworkLobbyState::Ready) lobby.sendAuthoritativeState(checkpoint);
    struct StoryRecoveryScope {
        const WorldSnapshot* previous;
        explicit StoryRecoveryScope(const WorldSnapshot& checkpoint)
            : previous(stableStoryCheckpoint)
        {
            stableStoryCheckpoint = &checkpoint;
        }
        ~StoryRecoveryScope() { stableStoryCheckpoint = previous; }
    } recoveryScope(checkpoint);
    storyPlaying = true;
    std::fprintf(stderr, "NATIVE_STORY_STARTED role=host revision=%llu kind=%u movie=%d\n",
        static_cast<unsigned long long>(state.revision), static_cast<unsigned>(kind), movie);
    int result = playNativeStory(state);
    networkWorldCompleteStory(kHostPlayerId, state.revision);
    std::fprintf(stderr, "NATIVE_STORY_COMPLETED role=host revision=%llu kind=%u result=%d\n",
        static_cast<unsigned long long>(state.revision), static_cast<unsigned>(kind), result);
    // A teammate may skip while another watches every narration or the credits.
    // Keep the bounded failure deadline longer than the full native sequence.
    auto deadline = std::chrono::steady_clock::now()
        + (kind == StoryPresentationKind::Movie ? std::chrono::minutes(10) : std::chrono::minutes(30));
    while (game_user_wants_to_quit == 0 && !networkRuntimeFailed()) {
        networkRuntimeBackgroundProcess();
        pumpStableStoryRecovery();
        while (auto completed = lobby.takeStoryPresentationCompleted())
            networkWorldCompleteStory(completed->playerId, completed->revision);
        const auto& completed = networkWorldStory().completed;
        bool everyone = std::all_of(checkpoint.actors.begin(), checkpoint.actors.end(), [&](const auto& actor) {
            return std::find(completed.begin(), completed.end(), actor.ownerId) != completed.end();
        });
        if (everyone) break;
        if (std::chrono::steady_clock::now() >= deadline) {
            setStatus("MULTIPLAYER STORY PRESENTATION TIMED OUT");
            storyFailed = true;
            game_user_wants_to_quit = 2;
            break;
        }
        get_input();
        renderPresent();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    storyPlaying = false;
    networkWorldFinishStory();
    if (networkWorldCaptureAuthoritativeState(lobby.latestAuthoritativeEvent(), checkpoint)
        && lobby.state() == NetworkLobbyState::Ready) lobby.sendAuthoritativeState(checkpoint);
    return result;
}

void networkRuntimeProcessPendingStory()
{
    if (storyPlaying || !networkRuntimeIsGuestReplica() || !replicaWorldReady) return;
    auto state = networkWorldStory();
    if (!state.active || state.revision == 0) return;
    if (state.revision > playedStoryRevision) {
        storyPlaying = true;
        std::fprintf(stderr, "NATIVE_STORY_STARTED role=guest revision=%llu kind=%u movie=%d\n",
            static_cast<unsigned long long>(state.revision), static_cast<unsigned>(state.kind), state.movie);
        int result = playNativeStory(state);
        playedStoryRevision = state.revision;
        storyPlaying = false;
        char waitingMessage[80];
        std::snprintf(waitingMessage, sizeof(waitingMessage), "%s", result == -1
            ? "This movie is unavailable. Waiting for the other players."
            : "Waiting for the other players to finish.");
        display_print(waitingMessage);
        std::fprintf(stderr, "NATIVE_STORY_COMPLETED role=guest revision=%llu kind=%u result=%d\n",
            static_cast<unsigned long long>(state.revision), static_cast<unsigned>(state.kind), result);
    }
    if (smokeNativeStoryReconnect && !smokeNativeStoryReconnectRequested && playedStoryRevision == 1) {
        smokeNativeStoryReconnectRequested = lobby.disconnectForReconnect();
        if (smokeNativeStoryReconnectRequested) {
            std::fprintf(stderr, "NATIVE_STORY_RECONNECT_REQUEST revision=1 completed_before_ack=1\n");
            storyCompletionSent = 0;
        }
    }
    if (state.revision == playedStoryRevision && storyCompletionSent != state.revision
        && lobby.confirmStoryPresentationCompleted(state.revision)) storyCompletionSent = state.revision;
}

void networkRuntimeEndHostSession()
{
    if (launchOptions.mode != NetworkLaunchMode::Host) {
        return;
    }
    if (!networkWorldBeginEnding()) {
        std::fprintf(stderr,
            "Multiplayer ending checkpoint could not enter Ending phase.\n");
        return;
    }
    WorldSnapshot ending;
    if (!networkWorldCaptureAuthoritativeState(
            lobby.latestAuthoritativeEvent(), ending)) {
        std::fprintf(stderr,
            "Multiplayer ending checkpoint could not capture authoritative state.\n");
        return;
    }
    std::vector<std::uint8_t> encodedEnding;
    SnapshotError endingEncodeError = encodeSnapshot(ending, encodedEnding);
    if (endingEncodeError != SnapshotError::None) {
        std::fprintf(stderr,
            "Multiplayer ending checkpoint encoding failed: error=%d.\n",
            static_cast<int>(endingEncodeError));
        return;
    }
    // Keep the listener and native recovery pump alive through the bounded
    // terminal handshake. A disconnect at death must not lose Ending or let
    // the reconnecting guest resume the last live checkpoint.
    if (initialHostWorldWaiting) initialWorldCheckpoint = ending;
    bool sent = lobby.state() == NetworkLobbyState::Ready && lobby.sendAuthoritativeState(ending);
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (lobby.acknowledgedEndingPhaseRevision() != ending.phaseRevision
        && std::chrono::steady_clock::now() < deadline && !networkRuntimeFailed()) {
        networkRuntimeBackgroundProcess();
        if (lobby.state() == NetworkLobbyState::Disconnected) sent = false;
        else if (!sent && lobby.state() == NetworkLobbyState::Ready) sent = lobby.sendAuthoritativeState(ending);
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (lobby.acknowledgedEndingPhaseRevision() != ending.phaseRevision) {
        std::fprintf(stderr,
            "Multiplayer ending checkpoint acknowledgement timed out at revision %u.\n",
            ending.phaseRevision);
    }
}

bool networkRuntimeFailed()
{
    if (configuredPlayers > 2 && !rosterGameplayStarted) {
        return storyFailed || rosterLobby.state() == NetworkLobbyState::Failed
            || rosterLobby.state() == NetworkLobbyState::Disconnected
            || rosterBootstrap.error() != NetworkBootstrapError::None
            || bootstrap.state() == NetworkBootstrapState::Rejected
            || bootstrap.state() == NetworkBootstrapState::Failed;
    }
    return storyFailed || bootstrap.state() == NetworkBootstrapState::Rejected
        || bootstrap.state() == NetworkBootstrapState::Failed
        || (lobbyStarted && (lobby.state() == NetworkLobbyState::Rejected || lobby.state() == NetworkLobbyState::Failed));
}

const char* networkRuntimeStatus()
{
    return runtimeStatus.empty() ? "MULTIPLAYER: NOT CONNECTED" : runtimeStatus.c_str();
}

const CharacterCreationSheet* networkRuntimeLocalSheet()
{
    return networkRuntimeSheet(networkRuntimePresentedPlayerId());
}

const CharacterCreationSheet* networkRuntimePeerSheet()
{
    for (std::uint32_t id = 1; id <= configuredPlayers; ++id) {
        if (id != networkRuntimePresentedPlayerId().value) {
            if (const auto* sheet = networkRuntimeSheet(PlayerId { id })) return sheet;
        }
    }
    return nullptr;
}

bool networkRuntimeSendChatMessage(const char* text)
{
    if (text == nullptr) return false;
    if (configuredPlayers > 2 && !rosterGameplayStarted) return rosterPregameStarted && rosterLobby.sendChatMessage(text);
    return lobbyStarted && lobby.sendChatMessage(text);
}

std::optional<LobbyChatMessage> networkRuntimeTakeChatMessage()
{
    if (configuredPlayers > 2 && !rosterGameplayStarted) return rosterPregameStarted ? rosterLobby.takeChatMessage() : std::nullopt;
    return lobbyStarted ? lobby.takeChatMessage() : std::nullopt;
}

bool networkRuntimeHandleGameChatInput(int keyCode)
{
    if (!networkWorldActive() || !networkRuntimeConnected()) {
        return false;
    }

    // A world-map proposal is an explicit consent request, not a local map
    // open. Keep the prompt in the ordinary game loop so both peers can answer
    // while exploration is still running.
    std::optional<PlayerId> proposer = networkWorldPendingWorldMapProposer();
    PlayerId localPlayerId = networkRuntimePresentedPlayerId();
    std::optional<DirectTradeState> activeTrade
        = networkWorldDirectTradeState();
    if (!activeTrade.has_value()
        && networkWorldPhase() == SessionPhase::Exploration
        && (keyCode == KEY_LOWERCASE_T || keyCode == KEY_UPPERCASE_T)) {
        std::optional<EntityId> otherActor;
        Object* self = networkWorldPlayerActor(localPlayerId);
        for (PlayerId candidate : networkWorldPlayerIds()) {
            Object* target = networkWorldPlayerActor(candidate);
            if (candidate != localPlayerId && self != nullptr && target != nullptr
                && self->elevation == target->elevation && obj_dist(self, target) == 1) {
                otherActor = networkWorldFindEntity(target);
                break;
            }
        }
        if (!otherActor.has_value()
            || !networkRuntimeBeginDirectTrade(*otherActor)) {
            char message[] = "Move next to the other player before trading.";
            display_print(message);
        } else {
            char message[] = "Trade opened. O changes offer, C confirms, Esc cancels.";
            display_print(message);
        }
        return true;
    }
    if (activeTrade.has_value()) {
        if (keyCode == KEY_ESCAPE) {
            return networkRuntimeSubmitDirectTrade(DirectTradeCommand {
                DirectTradeAction::Cancel, activeTrade->tradeId,
                activeTrade->revision, {}, {}, {} });
        }
        if (keyCode == KEY_LOWERCASE_C || keyCode == KEY_UPPERCASE_C) {
            return networkRuntimeSubmitDirectTrade(DirectTradeCommand {
                DirectTradeAction::Confirm, activeTrade->tradeId,
                activeTrade->revision, {}, {}, {} });
        }
        if (keyCode == KEY_LOWERCASE_O || keyCode == KEY_UPPERCASE_O) {
            char input[96] = {};
            if (win_get_str(input, 94,
                    "Offer: caps [item-id quantity] (0 clears)", 80, 80, [] {
                        return game_user_wants_to_quit != 0 || networkWorldPhase() != SessionPhase::Dialogue;
                    })
                != 0) return true;
            unsigned int caps = 0;
            unsigned int itemId = 0;
            unsigned int quantity = 0;
            int fields = std::sscanf(input, "%u %u %u",
                &caps, &itemId, &quantity);
            DirectTradeCommand offer;
            offer.action = DirectTradeAction::SetOffer;
            offer.tradeId = activeTrade->tradeId;
            offer.revision = activeTrade->revision;
            offer.offer.caps = caps;
            if (fields == 3 && itemId != 0 && quantity != 0) {
                offer.offer.items.push_back({ EntityId { itemId }, quantity });
            } else if (fields != 1) {
                char message[] = "Enter caps, optionally followed by item ID and quantity.";
                display_print(message);
                return true;
            }
            if (!networkRuntimeSubmitDirectTrade(offer)) {
                char message[] = "Trade offer was rejected.";
                display_print(message);
            }
            return true;
        }
        // The shared Dialogue phase is a modal trade window. Consume all
        // unrelated game input while keeping chat/network processing alive.
        if (networkWorldPhase() == SessionPhase::Dialogue) return true;
    }
    std::vector<PlayerId> readyPlayers = networkWorldWorldMapReadyPlayers();
    if (proposer != announcedWorldMapProposer
        || (proposer == localPlayerId && launchOptions.mode == NetworkLaunchMode::Host
            && readyPlayers != announcedWorldMapReadyPlayers)) {
        announcedWorldMapProposer = proposer;
        announcedWorldMapReadyPlayers = readyPlayers;
        if (proposer.has_value()) {
            std::vector<PlayerId> waiting;
            for (PlayerId player : networkWorldPlayerIds()) {
                if (std::find(readyPlayers.begin(), readyPlayers.end(), player) == readyPlayers.end())
                    waiting.push_back(player);
            }
            std::string message;
            if (*proposer == localPlayerId) {
                // Partial approvals are not sent to replicas. Only the host
                // can name unconfirmed players without inventing peer state.
                std::string outstanding = launchOptions.mode == NetworkLaunchMode::Host
                    ? (waiting.empty() ? std::string("the party") : playerNumberList(waiting))
                    : (configuredPlayers == 2 ? "the other player" : "the other players");
                message = "Travel proposed. Waiting for " + outstanding + ". N withdraws.";
            } else {
                message = playerDisplayLabel(*proposer) + " proposes world-map travel. Y accepts; N declines.";
            }
            display_print(message.data());
        }
    }
    if (proposer.has_value()
        && (keyCode == KEY_UPPERCASE_Y || keyCode == KEY_LOWERCASE_Y
            || keyCode == KEY_UPPERCASE_N || keyCode == KEY_LOWERCASE_N)) {
        if (*proposer != localPlayerId
            || keyCode == KEY_UPPERCASE_N || keyCode == KEY_LOWERCASE_N) {
            bool accept = keyCode == KEY_UPPERCASE_Y || keyCode == KEY_LOWERCASE_Y;
            if (!networkRuntimeRequestSharedModal(SharedModalKind::WorldMap, accept)) {
                char failure[] = "World-map travel response could not be sent.";
                display_print(failure);
            }
        }
        return true;
    }
    if (keyCode != KEY_RETURN) {
        return false;
    }

    char input[kMaxLobbyChatMessageLength + 2] = {};
    if (win_get_str(input,
            static_cast<int>(kMaxLobbyChatMessageLength),
            "Say to the party:",
            80,
            80)
        != 0) {
        return true;
    }

    std::string text = trimmedChatText(input);
    if (text.empty()) {
        return true;
    }
    if (!lobby.sendChatMessage(text)) {
        char failure[] = "Multiplayer message could not be sent.";
        display_print(failure);
        return true;
    }

    presentGameChatMessage(LobbyChatMessage { localPlayerId, std::move(text) }, "outgoing");
    return true;
}

bool networkRuntimeHandleCombatInput(int keyCode)
{
    if (launchOptions.mode != NetworkLaunchMode::Join
        || !networkWorldActive()
        || networkWorldPhase() != SessionPhase::Combat) {
        return false;
    }
    std::uint64_t revision = networkWorldCombatTurnRevision();
    bool ownsTurn = networkWorldActiveCombatOwner() == localPlayerId()
        && revision != 0;
    if (keyCode == KEY_HOME) {
        game_handle_input(keyCode, true);
        return true;
    }
    if (keyCode == KEY_SPACE) {
        if (!ownsTurn) {
            char message[] = "It is not your combat turn.";
            display_print(message);
        } else if (lastSentCombatEndRevision != revision) {
            if (lobby.sendLocalEndTurn(revision, networkWorldPhaseRevision())) {
                lastSentCombatEndRevision = revision;
            } else {
                char message[] = "Combat end-turn could not be sent.";
                display_print(message);
            }
        }
        return true;
    }
    if (keyCode == KEY_LOWERCASE_I || keyCode == KEY_UPPERCASE_I) {
        if (ownsTurn) handle_inventory();
        else {
            char message[] = "Inventory is available on your combat turn.";
            display_print(message);
        }
        return true;
    }
    if (keyCode == KEY_LOWERCASE_B || keyCode == KEY_UPPERCASE_B
        || keyCode == KEY_LOWERCASE_N || keyCode == KEY_UPPERCASE_N) {
        game_handle_input(keyCode, true);
        return true;
    }
    if (!ownsTurn) {
        return keyCode == -2 || keyCode == -20
            || keyCode == KEY_LOWERCASE_R || keyCode == KEY_UPPERCASE_R;
    }
    if (keyCode == -2) {
        if (gmouse_3d_get_mode() == GAME_MOUSE_MODE_ARROW) {
            int mouseX, mouseY;
            mouse_get_position(&mouseX, &mouseY);
            gmouse_handle_event(mouseX, mouseY, mouse_get_buttons());
            return true;
        }
        int buttons = mouse_get_buttons();
        if ((buttons & MOUSE_EVENT_RIGHT_BUTTON_DOWN) != 0
            && (buttons & MOUSE_EVENT_RIGHT_BUTTON_REPEAT) == 0) {
            gmouse_3d_toggle_mode();
        } else if ((buttons & MOUSE_EVENT_LEFT_BUTTON_UP) != 0) {
            Object* actor = localPlayerActor();
            if (actor == nullptr || actor->data.critter.combat.ap <= 0) {
                return true;
            }
            if (gmouse_3d_get_mode() == GAME_MOUSE_MODE_MOVE
                && obj_mouse_flat != nullptr) {
                networkRuntimeSubmitLocalMove(obj_mouse_flat->tile,
                    actor->elevation, false);
            } else if (gmouse_3d_get_mode() == GAME_MOUSE_MODE_CROSSHAIR) {
                Object* target = object_under_mouse(OBJ_TYPE_CRITTER,
                    false, actor->elevation);
                int hitMode;
                bool aiming;
                if (target != nullptr && intface_get_attack(&hitMode, &aiming) != -1) {
                    int location = HIT_LOCATION_UNCALLED;
                    if (!aiming || combat_select_hit_location(target, &location, hitMode) != -1) {
                        networkRuntimeHandleLocalAttack(target, hitMode, location);
                    }
                }
            } else if (gmouse_3d_get_mode() == GAME_MOUSE_MODE_USE_CROSSHAIR) {
                Object* target = object_under_mouse(-1, true, actor->elevation);
                Object* item = nullptr;
                if (target != nullptr && intface_get_current_item(&item) != -1
                    && item != nullptr) {
                    networkRuntimeHandleLocalItemUse(actor, item, target);
                }
            }
        }
        return true;
    }
    if (keyCode == -20 || keyCode == KEY_LOWERCASE_R
        || keyCode == KEY_UPPERCASE_R) {
        Object* actor = localPlayerActor();
        if (actor == nullptr || actor->data.critter.combat.ap <= 0) return true;
        Object* item = nullptr;
        if (intface_get_current_item(&item) != -1) {
            if (keyCode == -20 && item == nullptr) {
                gmouse_set_cursor(MOUSE_CURSOR_CROSSHAIR);
                gmouse_3d_set_mode(GAME_MOUSE_MODE_CROSSHAIR);
                return true;
            }
            if (item == nullptr) return true;
            if (keyCode == -20 && proto_action_can_use(item->pid)
                && item_get_type(item) != ITEM_TYPE_WEAPON) {
                networkRuntimeHandleCombatItemUse(item);
            } else if (keyCode == -20
                && proto_action_can_use_on(item->pid)) {
                gmouse_set_cursor(MOUSE_CURSOR_USE_CROSSHAIR);
                gmouse_3d_set_mode(GAME_MOUSE_MODE_USE_CROSSHAIR);
            } else if (keyCode == -20
                && item_get_type(item) == ITEM_TYPE_WEAPON) {
                gmouse_set_cursor(MOUSE_CURSOR_CROSSHAIR);
                gmouse_3d_set_mode(GAME_MOUSE_MODE_CROSSHAIR);
            } else if (keyCode != -20
                && item_get_type(item) == ITEM_TYPE_WEAPON) {
                int hitMode = intface_is_item_right_hand()
                    ? HIT_MODE_RIGHT_WEAPON_RELOAD
                    : HIT_MODE_LEFT_WEAPON_RELOAD;
                networkRuntimeHandleCombatReload(item, hitMode);
            }
        }
        return true;
    }
    return false;
}

bool networkRuntimeSubmitLocalCharacter(Object* actor)
{
    if (launchOptions.mode == NetworkLaunchMode::Disabled) {
        return true;
    }

    CharacterBuild build;
    if (!captureLegacyCharacterBuild(actor, build)) {
        setStatus("MULTIPLAYER CHARACTER REJECTED: COULD NOT READ CHARACTER BUILD");
        return false;
    }

    PlayerId playerId = networkRuntimePresentedPlayerId();
    const char* actorName = critter_name(actor);
    CharacterCreationSheet sheet = characterSheetFromBuild(
        playerId,
        actorName != nullptr && *actorName != '\0' ? actorName : playerLabel(playerId),
        build);
    CharacterLobbyError error = validateCharacterSheet(sheet);
    if (error != CharacterLobbyError::None) {
        setStatus(std::string("MULTIPLAYER CHARACTER REJECTED: ") + characterLobbyErrorMessage(error));
        return false;
    }

    if (configuredPlayers > 2 && !rosterGameplayStarted) {
        const auto* submitted = networkRuntimeLocalSheet();
        if (rosterLobby.state() == NetworkLobbyState::Ready) return submitted != nullptr && *submitted == sheet;
        pendingLocalSheet = sheet;
        pollRosterPregame();
        return !networkRuntimeFailed();
    }
    if (lobbyStarted && lobby.state() == NetworkLobbyState::Ready) {
        const CharacterCreationSheet* submitted = lobby.localSheet();
        return submitted != nullptr && *submitted == sheet;
    }

    pendingLocalSheet = sheet;
    if (!lobbyStarted) {
        setStatus("MULTIPLAYER: CHARACTER READY, WAITING FOR CONNECTION");
        return true;
    }

    error = lobby.submitLocalSheet(sheet);
    if (error != CharacterLobbyError::None) {
        setStatus(std::string("MULTIPLAYER CHARACTER REJECTED: ") + characterLobbyErrorMessage(error));
        return false;
    }
    reportLobbyStatus();
    return true;
}

bool networkRuntimePrepareLoadedSaveLobby()
{
    if (launchOptions.mode == NetworkLaunchMode::Disabled) return true;
    if (launchOptions.mode != NetworkLaunchMode::Host || !pendingLoadedSave.has_value()) return false;
    // Lobby sheets identify participants; the sidecar restores their complete
    // builds. Advanced characters may exceed the creation screen's 40 points.
    if (networkRuntimeLocalSheet() != nullptr) return true;
    const SavedPlayerCharacter* host = nullptr;
    for (const auto& player : pendingLoadedSave->players) {
        if (player.playerId == kHostPlayerId) host = &player;
    }
    if (host == nullptr) return false;
    CharacterCreationSheet sheet;
    sheet.playerId = kHostPlayerId;
    sheet.name = host->name;
    sheet.primaryStats = { 5, 5, 5, 5, 5, 5, 10 };
    sheet.taggedSkills = { SKILL_SMALL_GUNS, SKILL_FIRST_AID, SKILL_SPEECH };
    pendingLocalSheet = sheet;
    if (lobbyStarted && lobby.submitLocalSheet(sheet) != CharacterLobbyError::None) return false;
    return true;
}

bool networkRuntimeWaitForLobby()
{
    if (launchOptions.mode == NetworkLaunchMode::Disabled) {
        return true;
    }
    if (!pendingLocalSheet.has_value()) {
        return false;
    }

    constexpr int windowWidth = 520;
    constexpr int windowHeight = 120;
    int window = win_add((screenGetWidth() - windowWidth) / 2,
        (screenGetHeight() - windowHeight) / 2,
        windowWidth,
        windowHeight,
        colorTable[0],
        WINDOW_MODAL | WINDOW_MOVE_ON_TOP);
    if (window == -1) {
        return false;
    }

    std::string drawnStatus;
    bool ready = false;
    for (;;) {
        if (drawnStatus != runtimeStatus) {
            drawnStatus = runtimeStatus;
            win_fill(window, 0, 0, windowWidth, windowHeight, colorTable[0]);
            win_border(window);
            int oldFont = text_curr();
            text_font(103);
            win_print(window, "MULTIPLAYER LOBBY", 0, 20, 18, colorTable[21091]);
            text_font(101);
            win_print(window, drawnStatus.c_str(), windowWidth - 40, 20, 52, colorTable[21204]);
            win_print(window, "Press Esc to return to the main menu.", 0, 20, 88, colorTable[21204]);
            text_font(oldFont);
            win_draw(window);
        }

        if (networkRuntimeLobbyReady()) {
            if (launchOptions.mode == NetworkLaunchMode::Host && !networkRuntimeStartRequested()) {
                networkRuntimeRequestStart();
            }
            if (networkRuntimeStartRequested()) {
                ready = true;
                break;
            }
        }
        if (networkRuntimeFailed() || game_user_wants_to_quit != 0) {
            break;
        }
        if (get_input() == KEY_ESCAPE) {
            break;
        }
    }

    win_delete(window);
    return ready;
}

bool networkRuntimeLobbyReady()
{
    if (launchOptions.mode == NetworkLaunchMode::Disabled) return true;
    if (configuredPlayers > 2 && !rosterGameplayStarted) return rosterLobby.state() == NetworkLobbyState::Ready;
    return lobbyStarted && lobby.state() == NetworkLobbyState::Ready;
}

bool networkRuntimeRequestStart()
{
    if (launchOptions.mode != NetworkLaunchMode::Host) return false;
    if (configuredPlayers > 2 && !rosterGameplayStarted) {
        bool started = rosterPregameStarted && rosterLobby.requestStart();
        if (started) pollRosterPregame();
        return started && !networkRuntimeFailed();
    }
    bool started = lobbyStarted && lobby.requestStart();
    if (started) reportLobbyStatus();
    return started;
}

bool networkRuntimeStartRequested()
{
    if (configuredPlayers > 2 && !rosterGameplayStarted) return rosterPregameStarted && rosterLobby.startRequested();
    return lobbyStarted && lobby.startRequested();
}

static bool waitForInitialRosterWorld()
{
    const bool mapWasEnabled = map_disable_bk_processes();
    struct MapScope {
        bool enabled;
        ~MapScope() { if (enabled) map_enable_bk_processes(); }
    } mapScope { mapWasEnabled };
    const int width = std::min(520, screenGetWidth() - 20);
    int window = win_add((screenGetWidth() - width) / 2, (screenGetHeight() - 150) / 2,
        width, 150, colorTable[0], WINDOW_MODAL | WINDOW_MOVE_ON_TOP);
    if (window == -1) return false;
    struct WindowScope { int id; ~WindowScope() { win_delete(id); } } windowScope { window };
    std::string previousStatus;
    auto draw = [&] {
        if (previousStatus == runtimeStatus) return;
        previousStatus = runtimeStatus;
        win_fill(window, 0, 0, width, 150, colorTable[0]);
        win_border(window);
        int font = text_curr();
        text_font(103);
        win_print(window, "WAITING FOR PLAYERS", 0, 20, 18, colorTable[21091]);
        text_font(101);
        win_print(window, runtimeStatus.c_str(), width - 40, 20, 52, colorTable[21204]);
        win_print(window, "Press Esc to cancel and return to the main menu.", width - 40, 20, 112, colorTable[21204]);
        text_font(font);
        win_draw(window);
    };
    setStatus("Preparing the initial multiplayer checkpoint.");
    draw();
    const char* busyTest = std::getenv("FALLOUT_STARTUP_BUSY_TEST");
    if (agentStartupProbeEnabled() && busyTest != nullptr && std::strcmp(busyTest, "1") == 0) {
        Object* actor = networkWorldPlayerActor(kHostPlayerId);
        if (actor == nullptr || register_begin(ANIMATION_REQUEST_RESERVED) != 0
            || register_object_animate(actor, ANIM_WALK, 0) != 0 || register_end() != 0) return false;
    }
    const auto setupDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    bool drainedAnimation = false;
    bool cancelAfterSetup = false;
    for (;;) {
        if (std::chrono::steady_clock::now() >= setupDeadline || networkRuntimeFailed()
            || game_user_wants_to_quit != 0 || networkWorldPartyDefeated()) return false;
        // Completed native map-entry effects precede this initial full state.
        while (auto event = networkWorldTakeDeferredEvent())
            if (!lobby.publishDeferredEvent(std::move(*event))) return false;
        WorldSnapshot checkpoint;
        if (captureRuntimeCheckpoint(lobby.latestAuthoritativeEvent(), checkpoint)) {
            initialWorldCheckpoint = std::move(checkpoint);
            break;
        }
        if (networkWorldLastSnapshotCaptureDiagnostic().failure != SnapshotCaptureFailure::BusyObject
            || std::chrono::steady_clock::now() >= setupDeadline || networkRuntimeFailed()
            || game_user_wants_to_quit != 0) return false;
        initialSetupAnimationDrain = true;
        object_animate();
        initialSetupAnimationDrain = false;
        drainedAnimation = true;
        if (get_input() == KEY_ESCAPE) {
            cancelAfterSetup = true;
            setStatus("Canceling startup after the setup animation finishes.");
            draw();
        }
        renderPresent();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    if (drainedAnimation) std::fprintf(stderr, "NATIVE_STARTUP_BUSY_DRAIN_PASS strict_checkpoint=1 clock_held=1\n");
    // Keep the existing strict Ending handshake usable when Escape arrives
    // during a finite map-entry animation. No gameplay is released first.
    if (cancelAfterSetup) {
        setStatus("MULTIPLAYER START CANCELED: INITIAL SETUP FINISHED");
        return false;
    }
    lobby.sendChatMessage("Waiting for all players to load. Host can press Esc to cancel.");
    nextAuthoritativeState = {};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
    for (;;) {
        std::string waiting;
        for (std::uint32_t id = 2; id <= configuredPlayers; ++id)
            if (!lobby.peerInitialCheckpointApplied(PlayerId { id })) {
                if (!waiting.empty()) waiting += ", ";
                waiting += std::to_string(id);
            }
        if (waiting.empty()) {
            lobby.sendChatMessage("All players are ready. The shared game is starting.");
            setStatus("MULTIPLAYER: ALL PLAYERS READY");
            return true;
        }
        setStatus("Waiting for players " + waiting + " to finish loading.");
        draw();
        if (get_input() == KEY_ESCAPE || game_user_wants_to_quit != 0
            || networkRuntimeFailed() || std::chrono::steady_clock::now() >= deadline) {
            setStatus("MULTIPLAYER START CANCELED: PLAYERS WERE NOT READY");
            return false;
        }
        renderPresent();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

bool networkRuntimeEnterWorld()
{
    if (initialHostCanceled) {
        networkRuntimeDisconnect();
        setStatus("MULTIPLAYER START CANCELED BY HOST");
        return false;
    }
    if (launchOptions.mode == NetworkLaunchMode::Disabled) {
        return true;
    }
    const CharacterCreationSheet* local = networkRuntimeLocalSheet();
    const CharacterCreationSheet* peer = networkRuntimePeerSheet();
    if (!networkRuntimeLobbyReady()
        || !networkRuntimeStartRequested()
        || local == nullptr
        || peer == nullptr) {
        setStatus("MULTIPLAYER WORLD FAILED: LOBBY DID NOT START");
        return false;
    }
    replicaWorldReady = false;
    if (pendingLoadedSave.has_value()) {
        std::vector<std::pair<PlayerId, ReconnectToken>> credentials;
        if (configuredPlayers > 2) {
            for (const auto& peer : rosterBootstrap.peers()) credentials.emplace_back(peer.playerId, peer.reconnectToken);
        } else credentials.emplace_back(kGuestPlayerId, bootstrap.reconnectToken());
        for (const auto& credential : credentials) {
            auto resolution = resolveSavedPlayerSlot(*pendingLoadedSave, credential.first, credential.second, true);
            if ((resolution == SavedPlayerSlotResolution::ReplacementAllowed
                    && claimSavedPlayerSlot(*pendingLoadedSave, credential.first, credential.second) != MultiplayerSaveError::None)
                || (resolution != SavedPlayerSlotResolution::ExactReconnect
                    && resolution != SavedPlayerSlotResolution::ReplacementAllowed)) {
                setStatus("MULTIPLAYER WORLD FAILED: SAVED PLAYER SLOT COULD NOT BE CLAIMED");
                return false;
            }
        }
    }
    nextHostCommandSequence = 1;
    const bool waitForRoster = launchOptions.mode == NetworkLaunchMode::Host && configuredPlayers > 2;
    initialHostWorldWaiting = waitForRoster;
    struct InitialEntryScope {
        bool waiting;
        bool success = false;
        ~InitialEntryScope() {
            initialSetupAnimationDrain = false;
            if (waiting && !success) {
                if (networkWorldActive()) networkRuntimeEndHostSession();
                networkWorldLeave();
                networkRuntimeDisconnect();
            }
            initialHostWorldWaiting = false;
            initialWorldCheckpoint.reset();
            if (waiting && success) networkWorldFreezeInitialClock(false);
        }
    } initialEntry { waitForRoster };
    bool entered = configuredPlayers > 2
        ? networkWorldEnter(launchOptions.mode, networkRuntimePresentedPlayerId(), rosterSheets, !pendingLoadedSave.has_value())
        : networkWorldEnter(launchOptions.mode, *local, *peer, !pendingLoadedSave.has_value());
    if (!entered) {
        setStatus("MULTIPLAYER WORLD FAILED: COULD NOT PLACE PLAYER ROSTER");
        return false;
    }
    if (waitForRoster) networkWorldFreezeInitialClock(true);
    if (configuredPlayers > 2) {
        for (PlayerId id : networkWorldPlayerIds()) {
            auto actor = networkWorldFindEntity(networkWorldPlayerActor(id));
            if (!actor.has_value() || !lobby.setPlayerActor(id, *actor)) {
                networkWorldLeave();
                return false;
            }
        }
    }
    if (pendingLoadedSave.has_value()) {
        bool restored = launchOptions.mode == NetworkLaunchMode::Host
            && networkWorldRestoreMultiplayerSave(*pendingLoadedSave,
                pendingLoadedRemoteActors);
        discardPendingLoadedSave();
        if (!restored) {
            networkWorldLeave();
            setStatus("MULTIPLAYER WORLD FAILED: RECOVERY SAVE COULD NOT BE RESTORED");
            return false;
        }
    }
    if (waitForRoster && networkWorldPhase() != SessionPhase::Ending && !waitForInitialRosterWorld()) return false;
    initialEntry.success = true;
    lastSentLocalRotation = -1;
    lastSentCombatEndRevision = 0;
    nextAuthoritativeState = {};
    nextAgentWorldReport = {};
    pendingLocalExitGrid = networkWorldReadyLocalExitGrid();
    beginAgentStartupLiveProbe();
    reportLobbyStatus();
    return true;
}

bool networkRuntimeSubmitLocalMove(int destinationTile, int elevation, bool running)
{
    Object* actor = localPlayerActor();
    if (!networkWorldActive() || actor == nullptr || elevation != actor->elevation) {
        return false;
    }
    if (networkRuntimeIsGuestReplica() && !replicaWorldReady) {
        return true;
    }
    if (destinationTile == actor->tile) {
        return true;
    }

    if (networkWorldPhase() == SessionPhase::Combat) {
        if (networkWorldActiveCombatOwner() != localPlayerId()) {
            return true;
        }
        std::uint64_t revision = networkWorldCombatTurnRevision();
        bool submitted = launchOptions.mode == NetworkLaunchMode::Host
            ? submitHostCommand(CombatMoveCommand { revision,
                  destinationTile, elevation, running })
            : lobby.sendLocalCombatMove(destinationTile, elevation, running,
                  revision, networkWorldPhaseRevision());
        if (!submitted) {
            debug_printf("Multiplayer combat movement could not be submitted.\n");
        }
        return true;
    }

    if (launchOptions.mode == NetworkLaunchMode::Host) {
        submitHostCommand(MoveCommand { destinationTile, elevation, running });
        return true;
    }

    bool sent = lobby.sendLocalMove(destinationTile, elevation, running, -1, {}, networkWorldPhaseRevision());
    if (!sent) {
        debug_printf("Multiplayer movement command could not be sent.\n");
    }
    return true;
}

bool networkRuntimeSubmitLocalFacing(int rotation)
{
    if (!networkWorldActive() || rotation < 0 || rotation >= ROTATION_COUNT) {
        return false;
    }
    if (networkRuntimeIsGuestReplica() && !replicaWorldReady) {
        return true;
    }
    bool combat = networkWorldPhase() == SessionPhase::Combat;
    if (combat && networkWorldActiveCombatOwner() != localPlayerId()) {
        return true;
    }
    bool submitted = combat
        ? (launchOptions.mode == NetworkLaunchMode::Host
                ? submitHostCommand(CombatFaceCommand {
                      networkWorldCombatTurnRevision(), rotation })
                : lobby.sendLocalCombatFace(rotation,
                      networkWorldCombatTurnRevision(), networkWorldPhaseRevision()))
        : (launchOptions.mode == NetworkLaunchMode::Host
                ? submitHostCommand(FaceCommand { rotation })
                : lobby.sendLocalFacing(rotation, networkWorldPhaseRevision()));
    if (submitted) {
        lastSentLocalRotation = rotation;
    }
    return submitted;
}

static int selectNetworkExplosiveTimer(Object* item)
{
    if (!obj_is_explosive(item)) return 0;
    if ((item->flags & OBJECT_USED) != 0
        || item->pid == PROTO_ID_DYNAMITE_II || item->pid == PROTO_ID_PLASTIC_EXPLOSIVES_II) {
        char message[] = "The explosive timer is already ticking.";
        display_print(message);
        return -1;
    }
    return inven_set_timer(item);
}

static bool submitScannerActivation(EntityId itemId, InventoryAction action, bool combatHud = false)
{
    Object* item = networkWorldFindObject(itemId);
    if (!networkWorldActive() || item == nullptr || item->pid != PROTO_ID_MOTION_SENSOR
        || item_m_curr_charges(item) <= 0 || pendingScannerActivation.has_value()
        || lobby.state() != NetworkLobbyState::Ready
        || (networkRuntimeIsGuestReplica() && (!replicaWorldReady || lobby.recoveryInProgress()))) return false;
    int initialCharges = item_m_curr_charges(item);
    auto phase = networkWorldPhase();
    auto phaseRevision = networkWorldPhaseRevision();
    if (phase != SessionPhase::Exploration && phase != SessionPhase::Combat) return false;
    std::uint64_t turn = phase == SessionPhase::Combat ? networkWorldCombatTurnRevision() : 0;
    InventoryActionCommand command { turn, itemId, action };
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        bool accepted = combatHud ? submitHostCommand(CombatItemCommand { turn, itemId }) : submitHostCommand(command);
        Object* applied = networkWorldFindObject(itemId);
        // A deferred checkpoint failure cannot undo an applied host action.
        return applied != nullptr && item_m_curr_charges(applied) == initialCharges - 1
            && (accepted || !networkRuntimeFailed());
    }
    pendingScannerActivation = PendingScannerActivation { lobby.nextLocalCommandSequence(), {} };
    bool sent = combatHud
        ? lobby.sendLocalCombatItem(itemId, {}, turn, phaseRevision)
        : lobby.sendLocalInventoryAction(command, phaseRevision);
    bool accepted = false;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(8);
    while (sent && std::chrono::steady_clock::now() < deadline
        && lobby.state() == NetworkLobbyState::Ready && !lobby.recoveryInProgress()
        && networkWorldPhase() == phase && networkWorldPhaseRevision() == phaseRevision) {
        networkRuntimeBackgroundProcess();
        if (!pendingScannerActivation.has_value()) break;
        if (pendingScannerActivation->result.has_value()) {
            const auto& result = *pendingScannerActivation->result;
            if (result.status == CommandStatus::Rejected) break;
            if (result.eventCount > 0 && lobby.lastAppliedEvent().value
                    >= result.firstEventSequence.value + result.eventCount - 1) {
                Object* applied = networkWorldFindObject(itemId);
                accepted = applied != nullptr && item_m_curr_charges(applied) == initialCharges - 1;
                break;
            }
        }
        renderPresent();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    pendingScannerActivation.reset();
    return accepted;
}

bool networkRuntimeActivateAutomapScanner(Object* scanner)
{
    auto id = networkWorldFindEntity(scanner);
    return id.has_value() && submitScannerActivation(*id, InventoryAction::Scan);
}

bool networkRuntimeSubmitCombatItem(EntityId itemId, EntityId targetId)
{
    if (!networkWorldActive() || networkWorldPhase() != SessionPhase::Combat
        || !isValid(itemId) || itemId == targetId
        || networkWorldActiveCombatOwner() != localPlayerId()) {
        return false;
    }
    std::uint64_t revision = networkWorldCombatTurnRevision();
    std::uint32_t phaseRevision = networkWorldPhaseRevision();
    Object* item = networkWorldFindObject(itemId);
    if (item != nullptr && item->pid == PROTO_ID_MOTION_SENSOR) {
        if (isValid(targetId)) return false;
        bool activated = submitScannerActivation(itemId, InventoryAction::Use, true);
        if (activated) automap(true, true);
        return activated;
    }
    if (obj_is_explosive(item)) {
        if (isValid(targetId) && networkWorldFindObject(targetId) != localPlayerActor()) return false;
        targetId = {};
    }
    int seconds = selectNetworkExplosiveTimer(item);
    if (seconds == -1 || networkWorldPhase() != SessionPhase::Combat
        || networkWorldCombatTurnRevision() != revision || networkWorldPhaseRevision() != phaseRevision) return false;
    return launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(CombatItemCommand { revision, itemId, targetId, seconds })
        : lobby.sendLocalCombatItem(itemId, targetId, revision, phaseRevision, seconds);
}

bool networkRuntimeHandleInventoryAction(Object* item, InventoryAction action,
    Object* ammo, std::uint32_t quantity)
{
    if (!networkWorldActive()) return false;
    auto itemId = networkWorldFindEntity(item);
    auto ammoId = ammo != nullptr ? networkWorldFindEntity(ammo) : std::optional<EntityId> {};
    if (!itemId.has_value() || (ammo != nullptr && !ammoId.has_value())
        || (networkRuntimeIsGuestReplica() && !replicaWorldReady)) return true;
    if (action == InventoryAction::Use && item != nullptr && item->pid == PROTO_ID_MOTION_SENSOR) {
        if (submitScannerActivation(*itemId, action)) automap(true, true);
        return true;
    }
    InventoryActionCommand command {
        networkWorldPhase() == SessionPhase::Combat ? networkWorldCombatTurnRevision() : 0,
        *itemId, action, ammoId.value_or(EntityId {}), quantity,
    };
    auto phase = networkWorldPhase();
    auto phaseRevision = networkWorldPhaseRevision();
    if (action == InventoryAction::Use) command.timerSeconds = selectNetworkExplosiveTimer(item);
    if (command.timerSeconds == -1 || networkWorldPhase() != phase
        || networkWorldPhaseRevision() != phaseRevision
        || (phase == SessionPhase::Combat && networkWorldCombatTurnRevision() != command.turnRevision)) return true;
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        submitHostCommand(command);
    } else {
        lobby.sendLocalInventoryAction(command, phaseRevision);
    }
    return true;
}

bool networkRuntimeHandleLocalCombatStart(Object* target, int hitMode, int hitLocation)
{
    if (!networkWorldActive()) return false;
    auto targetId = target != nullptr ? networkWorldFindEntity(target) : std::optional<EntityId> { EntityId {} };
    if (!targetId.has_value() || networkWorldPhase() != SessionPhase::Exploration
        || (networkRuntimeIsGuestReplica() && !replicaWorldReady)) return true;
    StartCombatCommand command { *targetId, hitMode, hitLocation };
    if (launchOptions.mode == NetworkLaunchMode::Host) submitHostCommand(command);
    else lobby.sendLocalStartCombat(command, networkWorldPhaseRevision());
    return true;
}

bool networkRuntimeSubmitCharacterAdvance(const CharacterAdvanceCommand& command)
{
    if (!networkWorldActive() || networkWorldPhase() != SessionPhase::Exploration
        || (networkRuntimeIsGuestReplica() && !replicaWorldReady)) return false;
    return launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(command)
        : lobby.sendLocalCharacterAdvance(command, networkWorldPhaseRevision());
}

bool networkRuntimeSubmitEquipment(const EquipmentCommand& equipment)
{
    if (!networkWorldActive() || (networkRuntimeIsGuestReplica() && !replicaWorldReady)) return false;
    bool submitted = launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(equipment)
        : lobby.sendLocalEquipment(equipment, networkWorldPhaseRevision());
    if (submitted && launchOptions.mode == NetworkLaunchMode::Host && equipment.action == EquipmentAction::Set)
        intface_select_item(equipment.activeHand);
    return submitted;
}

bool networkRuntimeSubmitCombatReload(EntityId weaponId, std::int32_t hitMode)
{
    if (!networkWorldActive() || networkWorldPhase() != SessionPhase::Combat
        || !isValid(weaponId)
        || networkWorldActiveCombatOwner() != localPlayerId()) {
        return false;
    }
    std::uint64_t revision = networkWorldCombatTurnRevision();
    return launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(CombatReloadCommand { revision, weaponId, hitMode })
        : lobby.sendLocalCombatReload(weaponId, hitMode, revision,
              networkWorldPhaseRevision());
}

bool networkRuntimeHandleCombatItemUse(Object* item)
{
    if (!networkWorldActive()) {
        return false;
    }
    std::optional<EntityId> itemId = networkWorldPhase() == SessionPhase::Combat
        ? networkWorldFindEntity(item) : std::nullopt;
    if (itemId.has_value()) {
        networkRuntimeSubmitCombatItem(*itemId);
    }
    return true;
}

bool networkRuntimeHandleCombatReload(Object* weapon, std::int32_t hitMode)
{
    if (!networkWorldActive()) {
        return false;
    }
    std::optional<EntityId> weaponId = networkWorldPhase() == SessionPhase::Combat
        ? networkWorldFindEntity(weapon) : std::nullopt;
    if (weaponId.has_value()) {
        networkRuntimeSubmitCombatReload(*weaponId, hitMode);
    }
    return true;
}

bool networkRuntimeHandleLocalDoorUse(Object* target)
{
    if (!networkWorldActive() || target == nullptr || !obj_is_a_portal(target)) {
        return false;
    }
    if (networkRuntimeHandleLocalSceneryTransition(target)) {
        return true;
    }

    std::optional<EntityId> targetId = networkWorldFindEntity(target);
    if (!targetId.has_value()) {
        debug_printf("Multiplayer door is missing a shared entity ID.\n");
        return true;
    }

    std::uint64_t turnRevision = networkWorldPhase() == SessionPhase::Combat ? networkWorldCombatTurnRevision() : 0;
    if (turnRevision != 0 && networkWorldActiveCombatOwner() != localPlayerId()) return true;
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        submitHostCommand(InteractCommand { *targetId, turnRevision });
        return true;
    }
    if (!lobby.sendLocalDoorUse(*targetId, networkWorldPhaseRevision(), turnRevision)) {
        debug_printf("Multiplayer door command could not be sent.\n");
    }
    return true;
}

bool networkRuntimeHandleLocalSceneryTransition(Object* target)
{
    if (!networkWorldActive() || target == nullptr || FID_TYPE(target->fid) != OBJ_TYPE_SCENERY) {
        return false;
    }
    Proto* proto = nullptr;
    if (proto_ptr(target->pid, &proto) == -1 || proto == nullptr) {
        return false;
    }
    // Let the door interaction run the native lock and access-code checks.
    if (proto->scenery.type == SCENERY_TYPE_DOOR && obj_is_locked(target)) {
        return false;
    }
    if (!networkWorldIsSceneryTransition(target)) {
        // Keep generic interactions without an authenticated command on the host.
        if (launchOptions.mode == NetworkLaunchMode::Join
            && proto->scenery.type == SCENERY_TYPE_GENERIC
            && proto_action_can_use(target->pid)) {
            char message[] = "Ask P1 to use this object.";
            display_print(message);
            return true;
        }
        return false;
    }
    std::optional<EntityId> transitionId = networkWorldFindEntity(target);
    if (!transitionId.has_value()) {
        debug_printf("Multiplayer scenery transition is missing a shared entity ID.\n");
        return true;
    }
    if (!networkRuntimeSubmitLocalSceneryTransition(*transitionId)) {
        debug_printf("Multiplayer scenery transition command could not be submitted.\n");
    }
    return true;
}

bool networkRuntimeHandleLocalPickup(Object* target)
{
    if (!networkWorldActive() || target == nullptr || FID_TYPE(target->fid) != OBJ_TYPE_ITEM) {
        return false;
    }
    if (item_get_type(target) == ITEM_TYPE_CONTAINER && !proto_action_can_pickup(target->pid)) {
        return networkRuntimeHandleLocalLoot(target);
    }

    std::optional<EntityId> targetId = networkWorldFindEntity(target);
    if (!targetId.has_value()) {
        debug_printf("Multiplayer ground item is missing a shared entity ID.\n");
        return true;
    }

    std::uint64_t turnRevision = networkWorldPhase() == SessionPhase::Combat ? networkWorldCombatTurnRevision() : 0;
    if (turnRevision != 0 && networkWorldActiveCombatOwner() != localPlayerId()) return true;
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        submitHostCommand(PickupCommand { *targetId, turnRevision });
        return true;
    }
    if (!lobby.sendLocalPickup(*targetId, networkWorldPhaseRevision(), turnRevision)) {
        debug_printf("Multiplayer pickup command could not be sent.\n");
    }
    return true;
}

bool networkRuntimeHandleLocalLoot(Object* target)
{
    if (!networkWorldActive() || target == nullptr
        || (FID_TYPE(target->fid) != OBJ_TYPE_CRITTER
            && (FID_TYPE(target->fid) != OBJ_TYPE_ITEM || target->owner != nullptr
                || item_get_type(target) != ITEM_TYPE_CONTAINER))) {
        return false;
    }

    std::optional<EntityId> targetId = networkWorldFindEntity(target);
    if (!targetId.has_value()) {
        debug_printf("Multiplayer loot target is missing a shared entity ID.\n");
        return true;
    }
    std::uint64_t turnRevision = networkWorldPhase() == SessionPhase::Combat ? networkWorldCombatTurnRevision() : 0;
    if (turnRevision != 0 && networkWorldActiveCombatOwner() != localPlayerId()) return true;
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        if (submitHostCommand(LootCommand { *targetId, turnRevision })) {
            scripts_request_loot_container(localPlayerActor(), target);
        }
        return true;
    }
    if (!lobby.sendLocalLoot(*targetId, networkWorldPhaseRevision(), turnRevision)) {
        debug_printf("Multiplayer loot command could not be sent.\n");
    }
    return true;
}

bool networkRuntimeHandleLocalSkillUse(Object* target, int skill)
{
    ExplorationSkill explorationSkill = static_cast<ExplorationSkill>(skill);
    if (!networkWorldActive()) {
        return false;
    }
    if (target == nullptr || !isValid(explorationSkill)) {
        return true;
    }
    std::optional<EntityId> targetId = networkWorldFindEntity(target);
    if (!targetId.has_value()) {
        debug_printf("Multiplayer skill target is missing a shared entity ID.\n");
        return true;
    }
    std::uint64_t turnRevision = explorationSkill == ExplorationSkill::Sneak
            && networkWorldPhase() == SessionPhase::Combat
        ? networkWorldCombatTurnRevision() : 0;
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        submitHostCommand(UseSkillCommand { *targetId, explorationSkill, turnRevision });
        return true;
    }
    if (!lobby.sendLocalSkillUse(*targetId, explorationSkill, networkWorldPhaseRevision(), turnRevision)) {
        debug_printf("Multiplayer skill command could not be sent.\n");
    }
    return true;
}

bool networkRuntimeHandleLocalItemUse(Object* actor, Object* item, Object* target)
{
    if (!networkWorldActive() || actor != localPlayerActor()) {
        return false;
    }
    if (target == actor && networkWorldPhase() == SessionPhase::Exploration) {
        return networkRuntimeHandleInventoryAction(item, InventoryAction::Use);
    }
    if (networkWorldPhase() == SessionPhase::Combat) {
        std::optional<EntityId> itemId = networkWorldFindEntity(item);
        std::optional<EntityId> targetId = networkWorldFindEntity(target);
        if (itemId.has_value() && targetId.has_value()) {
            networkRuntimeSubmitCombatItem(*itemId, *targetId);
        }
        return true;
    }
    if (networkWorldPhase() != SessionPhase::Exploration
        || item == nullptr
        || target == nullptr
        || item == target
        || FID_TYPE(item->fid) != OBJ_TYPE_ITEM
        || obj_top_environment(item) != actor) {
        debug_printf("Multiplayer item use is unavailable for this actor, item, or target.\n");
        return true;
    }
    std::optional<EntityId> itemId = networkWorldFindEntity(item);
    std::optional<EntityId> targetId = networkWorldFindEntity(target);
    if (!itemId.has_value() || !targetId.has_value()) {
        debug_printf("Multiplayer item use requires shared item and target identities.\n");
        return true;
    }
    bool submitted = launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(UseItemOnCommand { *itemId, *targetId })
        : lobby.sendLocalItemUse(*itemId, *targetId, networkWorldPhaseRevision());
    if (!submitted) {
        debug_printf("Multiplayer item-use command could not be sent.\n");
    }
    return true;
}

bool networkRuntimeSubmitLocalElevator(std::int32_t elevatorType, std::int32_t destinationLevel)
{
    if (!networkWorldActive()
        || networkWorldPhase() != SessionPhase::Exploration
        || elevatorType < 0
        || elevatorType >= 12
        || destinationLevel < 0
        || destinationLevel >= 4) {
        return false;
    }
    return launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(ElevatorCommand { elevatorType, destinationLevel })
        : lobby.sendLocalElevator(elevatorType, destinationLevel, networkWorldPhaseRevision());
}

bool networkRuntimeSubmitLocalExitGrid(EntityId exitId)
{
    if (!networkWorldActive()
        || networkWorldPhase() != SessionPhase::Exploration
        || !isValid(exitId)) {
        return false;
    }
    bool worldMapExit = networkWorldIsWorldMapExitGrid(exitId);
    bool submitted = launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(ExitGridCommand { exitId })
        : lobby.sendLocalExitGrid(exitId, networkWorldPhaseRevision());
    if (submitted && (launchOptions.mode == NetworkLaunchMode::Join || worldMapExit)) {
        pendingLocalExitGrid = exitId;
    } else if (launchOptions.mode == NetworkLaunchMode::Host) {
        pendingLocalExitGrid.reset();
    }
    return submitted;
}

bool networkRuntimeSubmitLocalSceneryTransition(EntityId transitionId)
{
    if (!networkWorldActive()
        || networkWorldPhase() != SessionPhase::Exploration
        || !isValid(transitionId)) {
        return false;
    }
    return launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(SceneryTransitionCommand { transitionId })
        : lobby.sendLocalSceneryTransition(transitionId, networkWorldPhaseRevision());
}

bool networkRuntimeSubmitLocalRest(std::int32_t minutes)
{
    if (!networkWorldActive()
        || lobby.state() != NetworkLobbyState::Ready
        || networkWorldPhase() != SessionPhase::Exploration
        || !isValidRestMinutes(minutes)) {
        return false;
    }
    if (launchOptions.mode == NetworkLaunchMode::Host && pipboy_is_open()) {
        pendingLocalRestRequest = minutes;
        return true;
    }
    return launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(RestCommand { minutes })
        : lobby.sendLocalRest(minutes, networkWorldPhaseRevision());
}

bool networkRuntimeSharedRestEnabled()
{
    return networkWorldActive();
}

std::int32_t networkRuntimePendingRestMinutes()
{
    return networkWorldActive() ? networkWorldPendingRestMinutes() : 0;
}

std::string networkRuntimePendingRestProposerName()
{
    return networkWorldActive() ? networkWorldPendingRestProposerName() : std::string {};
}

bool networkRuntimeLocalRestProposal()
{
    return networkWorldActive() && networkWorldLocalRestProposal();
}

bool networkRuntimeHandleLocalAttack(Object* target, int hitMode, int hitLocation)
{
    if (!networkWorldActive()
        || target == nullptr
        || FID_TYPE(target->fid) != OBJ_TYPE_CRITTER) {
        return false;
    }
    std::optional<EntityId> targetId = networkWorldFindEntity(target);
    if (!targetId.has_value()) {
        debug_printf("Multiplayer combat target is missing a shared identity.\n");
        return true;
    }
    if (!networkRuntimeSubmitCombatAttack(*targetId, hitMode, hitLocation)) {
        debug_printf("Multiplayer combat attack could not be submitted.\n");
    }
    return true;
}

bool networkRuntimeSubmitCombatAttack(EntityId targetId, std::int32_t hitMode,
    std::int32_t hitLocation)
{
    if (!networkWorldActive() || networkWorldPhase() != SessionPhase::Combat
        || networkWorldActiveCombatOwner() != localPlayerId()
        || !isValid(targetId) || hitMode < 0 || hitMode >= HIT_MODE_COUNT
        || hitMode == HIT_MODE_LEFT_WEAPON_RELOAD
        || hitMode == HIT_MODE_RIGHT_WEAPON_RELOAD
        || hitLocation < 0 || hitLocation >= HIT_LOCATION_COUNT) {
        return false;
    }
    std::uint64_t turnRevision = networkWorldCombatTurnRevision();
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        return submitHostCommand(AttackCommand { targetId, hitMode,
            hitLocation, turnRevision });
    }
    return lobby.sendLocalAttack(targetId, hitMode, hitLocation,
        turnRevision, networkWorldPhaseRevision());
}

bool networkRuntimeGiveItemToPlayer(EntityId destinationActorId, EntityId itemId, std::uint32_t quantity)
{
    if (!networkWorldActive()
        || networkWorldPhase() != SessionPhase::Exploration
        || !isValid(destinationActorId)
        || !isValid(itemId)
        || quantity == 0) {
        return false;
    }

    Object* actor = localPlayerActor();
    Object* destination = networkWorldFindObject(destinationActorId);
    Object* item = networkWorldFindObject(itemId);
    PlayerCharacterState* recipient = playerStateForActor(destination);
    std::optional<EntityId> actorId = networkWorldFindEntity(actor);
    int availableQuantity = actor != nullptr && item != nullptr
        ? item_count(actor, item)
        : 0;
    ItemDescriptor itemDescriptor;
    if (actor == nullptr
        || destination == nullptr
        || destination == actor
        || recipient == nullptr
        || actor->elevation != destination->elevation
        || obj_dist(actor, destination) != 1
        || item == nullptr
        || item->owner != actor
        || !actorId.has_value()
        || quantity > static_cast<std::uint32_t>(std::max(availableQuantity, 0))
        || !networkWorldDescribeItem(item, itemDescriptor)
        || (item->flags & (OBJECT_EQUIPPED | OBJECT_USED)) != 0) {
        return false;
    }

    InventoryTransferCommand command {
        *actorId,
        destinationActorId,
        itemId,
        quantity,
        static_cast<std::uint32_t>(availableQuantity),
        itemDescriptor,
    };
    return launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(command)
        : lobby.sendLocalInventoryTransfer(command.sourceId,
              command.destinationId,
              command.itemId,
              command.quantity,
              command.sourceQuantity,
              networkWorldPhaseRevision(),
              {},
              command.itemDescriptor);
}

bool networkRuntimeRequestSharedModal(SharedModalKind kind, bool open)
{
    if (!networkWorldActive() || !isValid(kind)) {
        return false;
    }
    if ((open && networkWorldPhase() != SessionPhase::Exploration)
        || (!open && kind != SharedModalKind::WorldMap && networkWorldPhase() != sharedModalPhase(kind))) {
        return false;
    }
    return launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(SharedModalCommand { kind, open })
        : lobby.sendLocalSharedModal(kind, open, networkWorldPhase(), networkWorldPhaseRevision());
}

bool networkRuntimeHandleLocalTalk(Object* target)
{
    if (!networkRuntimeIsGuestReplica()) return false;
    std::optional<EntityId> targetId = networkWorldFindEntity(target);
    if (!targetId.has_value()
        || !networkRuntimeSubmitLocalTalk(*targetId)) {
        char message[] = "Move closer to the NPC before starting shared dialogue.";
        display_print(message);
    }
    return true;
}

bool networkRuntimeSubmitLocalTalk(EntityId targetId)
{
    if (!networkWorldActive() || !isValid(targetId)
        || networkWorldPhase() != SessionPhase::Exploration) return false;
    return launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(TalkCommand { targetId })
        : lobby.sendLocalTalk(targetId, networkWorldPhaseRevision());
}

bool networkRuntimeBeginDialogue()
{
    if (!networkWorldActive()) return true;
    if (launchOptions.mode != NetworkLaunchMode::Host) return false;
    if (networkWorldPhase() == SessionPhase::Dialogue) return true;
    return networkRuntimeRequestSharedModal(SharedModalKind::Dialogue, true);
}

void networkRuntimeEndDialogue()
{
    if (launchOptions.mode == NetworkLaunchMode::Host && networkWorldActive()
        && networkWorldPhase() == SessionPhase::Dialogue) {
        networkWorldEndDialogue();
    }
}

bool networkRuntimeSubmitDialogueVote(std::uint64_t revision, std::uint8_t option)
{
    if (!networkWorldActive() || networkWorldPhase() != SessionPhase::Dialogue) return false;
    return launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(DialogueVoteCommand { revision, option })
        : lobby.sendLocalDialogueVote(revision, option, networkWorldPhaseRevision());
}

bool networkRuntimeSubmitNpcBarter(const NpcBarterCommand& command)
{
    if (!networkWorldActive() || networkWorldPhase() != SessionPhase::Dialogue || !isValid(command)) return false;
    return launchOptions.mode == NetworkLaunchMode::Host ? submitHostCommand(command)
        : lobby.sendLocalNpcBarter(command, networkWorldPhaseRevision());
}

PlayerId networkRuntimePresentedPlayerId()
{
    if (launchOptions.mode == NetworkLaunchMode::Host) return kHostPlayerId;
    PlayerId assigned = bootstrap.localPlayerId();
    return isSessionPlayerId(assigned) ? assigned : kGuestPlayerId;
}

bool networkRuntimeBeginNpcBarter(EntityId sellerId)
{
    return networkRuntimeSubmitNpcBarter(NpcBarterCommand { NpcBarterAction::Begin, sellerId });
}

bool networkRuntimeSubmitDirectTrade(const DirectTradeCommand& trade)
{
    if (!networkWorldActive()) return false;
    SessionPhase expected = trade.action == DirectTradeAction::Begin
        ? SessionPhase::Exploration
        : SessionPhase::Dialogue;
    if (networkWorldPhase() != expected) return false;
    return launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(trade)
        : lobby.sendLocalDirectTrade(trade, networkWorldPhaseRevision());
}

bool networkRuntimeBeginDirectTrade(EntityId otherActorId)
{
    if (!isValid(otherActorId) || nextDirectTradeId == 0) return false;
    PlayerId otherPlayerId;
    for (PlayerId candidate : networkWorldPlayerIds()) {
        Object* actor = networkWorldPlayerActor(candidate);
        std::optional<EntityId> actorId = networkWorldFindEntity(actor);
        if (actorId == otherActorId) {
            otherPlayerId = candidate;
            break;
        }
    }
    if (!isValid(otherPlayerId) || otherPlayerId == localPlayerId()) {
        return false;
    }
    DirectTradeCommand trade;
    trade.action = DirectTradeAction::Begin;
    trade.tradeId = nextDirectTradeId++;
    trade.otherPlayerId = otherPlayerId;
    trade.otherActorId = otherActorId;
    return networkRuntimeSubmitDirectTrade(trade);
}

void networkRuntimeObserveDialogueDecision(std::uint64_t revision, std::uint8_t option)
{
    if (smokeRosterDialogueProposer != 0) {
        auto& round = rosterDialogueRound(revision);
        const auto& ballots = networkWorldDialogueBallots();
        unsigned voters = 0;
        unsigned desiredVotes = 0;
        const unsigned expectedVoters = round.continuation ? kRosterDialogueAllVoters & ~(1u << 4) : kRosterDialogueAllVoters;
        bool valid = ballots.size() == 4 && round.acceptedVoters == expectedVoters && !round.resolved && option == round.desired;
        for (const auto& ballot : ballots) {
            const unsigned id = ballot.playerId.value;
            if (id < 1 || id > 4 || (voters & (1u << id)) != 0 || (!ballot.option.has_value() && (!round.continuation || id != 4))) {
                valid = false;
                continue;
            }
            if (!ballot.option.has_value()) continue;
            voters |= 1u << id;
            if (*ballot.option == round.desired) ++desiredVotes;
        }
        valid = valid && voters == expectedVoters && desiredVotes == (round.continuation ? 3u : 2u);
        round.resolved = valid;
        rosterDialogueSmoke.failed = rosterDialogueSmoke.failed || !valid;
        std::fprintf(stderr, "NATIVE_ROSTER_DIALOGUE_DECISION revision=%llu selected=%u voters=%zu split_tie=%d continuation=%d native_stats=1 valid=%d\n",
            static_cast<unsigned long long>(revision), option, ballots.size(), desiredVotes == 2, round.continuation, valid);
    }
    if (!isDialogueSmokeScenario()) return;
    const auto* presentation = networkWorldDialoguePresentation();
    if (presentation == nullptr || presentation->revision != revision) return;
    const auto& ballots = networkWorldDialogueBallots();
    if (ballots.size() != 2 || !ballots[0].option.has_value()
        || !ballots[1].option.has_value()
        || ballots[0].option == ballots[1].option) return;
    smokeDialogueTieObserved = true;
    if (smokeScenario == SmokeScenario::DialogueGuest) {
        for (const DialogueBallot& ballot : ballots) {
            if (ballot.playerId == kGuestPlayerId && ballot.option == option) {
                smokeDialogueStatWinnerObserved = true;
            }
        }
    }
    std::fprintf(stderr, "Dialogue smoke resolved revision=%llu option=%u.\n",
        static_cast<unsigned long long>(revision), option);
}

bool networkRuntimeProcessPendingTalk()
{
    if (launchOptions.mode != NetworkLaunchMode::Host || !networkWorldActive()) return false;
    EntityId actorId;
    EntityId targetId;
    if (!networkWorldTakePendingTalk(actorId, targetId)) return false;
    Object* actor = networkWorldFindObject(actorId);
    Object* target = networkWorldFindObject(targetId);
    PlayerCharacterState* player = playerStateForActor(actor);
    if (actor == nullptr || target == nullptr || player == nullptr) {
        networkWorldEndDialogue();
        return false;
    }
    ScopedActingPlayerContext acting(*player, actor);
    ScopedLocalPlayerBinding binding(actor);
    ScopedPlayerFeedback feedback(actor);
    if (smokeScenario == SmokeScenario::DialogueGuest
        && player->id == kGuestPlayerId) {
        int guestIntelligence = stat_level(actor, STAT_INTELLIGENCE);
        int guestSpeech = skill_level(actor, SKILL_SPEECH);
        Object* hostActor = networkWorldPlayerActor(kHostPlayerId);
        PlayerCharacterState* hostPlayer = playerStateForActor(hostActor);
        if (hostActor != nullptr && hostPlayer != nullptr) {
            ScopedActingPlayerContext hostActing(*hostPlayer, hostActor);
            smokeDialogueTalkerStatsObserved = guestIntelligence
                    > stat_level(hostActor, STAT_INTELLIGENCE)
                && guestSpeech > skill_level(hostActor, SKILL_SPEECH);
        }
        if (smokeDialogueTalkerStatsObserved
            && actingPlayerActorOr(obj_dude) == actor) {
            int margin = 0;
            (void)skill_result(actor, SKILL_SPEECH, 0, &margin);
            smokeDialogueSkillCheckExecuted = true;
        }
    }
    gdialog_enter(target, 1);
    if (networkWorldPhase() == SessionPhase::Dialogue) {
        networkWorldEndDialogue();
    }
    return true;
}

bool networkRuntimeSubmitLocalWorldMapRoute(std::int32_t targetX, std::int32_t targetY, bool clear)
{
    WorldMapRouteCommand route { targetX, targetY, clear };
    if (!networkWorldLocalWorldMapController() || !isValid(route)) {
        return false;
    }
    return launchOptions.mode == NetworkLaunchMode::Host
        ? submitHostCommand(route)
        : lobby.sendLocalWorldMapRoute(route, networkWorldPhaseRevision());
}

void networkRuntimeFlushWorldMapTerminalEvent()
{
    if (launchOptions.mode != NetworkLaunchMode::Host || !networkWorldActive()) return;
    for (int attempt = 0; attempt < 20; attempt++) {
        networkRuntimeBackgroundProcess();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

bool networkRuntimeBlockUnsupportedSharedModal(SharedModalKind kind)
{
    if (!networkWorldActive() || !isValid(kind)) {
        return false;
    }

    const char* name = "unknown";
    switch (kind) {
    case SharedModalKind::Dialogue:
        name = "dialogue";
        break;
    case SharedModalKind::Barter:
        name = "barter";
        break;
    case SharedModalKind::Rest:
        name = "rest";
        break;
    case SharedModalKind::Elevator:
        name = "elevator";
        break;
    case SharedModalKind::WorldMap:
        name = "world-map travel";
        break;
    }
    debug_printf("Multiplayer %s is blocked until its effects are host-authoritative.\n", name);
    return true;
}

bool networkRuntimeWorldPaused()
{
    return networkWorldActive()
        && (initialHostWorldWaiting || networkWorldPhase() == SessionPhase::Ending || networkWorldSharedModalActive()
            || (networkRuntimeIsGuestReplica()
                && (!replicaWorldReady || networkWorldPhase() == SessionPhase::Combat)));
}

bool networkRuntimeProcessPartyDefeat()
{
    if (!networkWorldActive() || networkWorldCombatActionResolving()
        || !networkWorldPartyDefeated()) return false;
    bool exitRequired = launchOptions.mode == NetworkLaunchMode::Host
        ? !isInCombat()
        : launchOptions.mode == NetworkLaunchMode::Join
            && networkWorldPhase() == SessionPhase::Ending;
    if (exitRequired && game_user_wants_to_quit == 0) {
        game_user_wants_to_quit = 2;
    }
    return exitRequired;
}

bool networkRuntimeHandleLocalLootTargetChange(Object* target)
{
    if (!networkWorldActive() || target == nullptr || FID_TYPE(target->fid) != OBJ_TYPE_CRITTER) {
        return false;
    }

    std::optional<EntityId> targetId = networkWorldFindEntity(target);
    if (!targetId.has_value()) {
        debug_printf("Multiplayer loot target is missing a shared entity ID.\n");
        return true;
    }
    std::uint64_t turnRevision = networkWorldPhase() == SessionPhase::Combat ? networkWorldCombatTurnRevision() : 0;
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        submitHostCommand(LootCommand { *targetId, turnRevision, true });
        return true;
    }
    if (!lobby.sendLocalLoot(*targetId, networkWorldPhaseRevision(), turnRevision, true)) {
        debug_printf("Multiplayer loot target change could not be sent.\n");
    }
    return true;
}

bool networkRuntimeHandleLocalInventoryTransfer(Object* source,
    Object* destination,
    Object* item,
    std::uint32_t quantity,
    std::uint32_t sourceQuantity)
{
    if (!networkWorldActive()
        || networkWorldInventoryTransferInProgress()
        || source == nullptr
        || destination == nullptr
        || item == nullptr
        || quantity == 0) {
        return false;
    }
    if (!networkWorldIsLocalInventoryTransfer(source, destination)) {
        return false;
    }

    std::optional<EntityId> sourceId = networkWorldFindEntity(source);
    std::optional<EntityId> destinationId = networkWorldFindEntity(destination);
    std::optional<EntityId> itemId = networkWorldFindEntity(item);
    ItemDescriptor itemDescriptor;
    if (!sourceId.has_value()
        || !destinationId.has_value()
        || !itemId.has_value()
        || !networkWorldDescribeItem(item, itemDescriptor)) {
        return false;
    }

    if (launchOptions.mode != NetworkLaunchMode::Host) {
        return true;
    }
    if (!lobby.sendLocalInventoryTransfer(*sourceId,
            *destinationId,
            *itemId,
            quantity,
            sourceQuantity,
            networkWorldPhaseRevision(),
            networkWorldTakeLastItemSplit(),
            itemDescriptor)) {
        debug_printf("Multiplayer inventory transfer could not be published.\n");
    }
    return true;
}

NetworkInventoryTransferDisposition networkRuntimePrepareLocalInventoryTransfer(Object* source,
    Object* destination,
    Object* item,
    std::uint32_t quantity,
    std::uint32_t availableQuantity)
{
    if (!networkWorldActive() || networkWorldInventoryTransferInProgress()) {
        return NetworkInventoryTransferDisposition::ApplyLocally;
    }
    if (!networkWorldIsLocalInventoryTransfer(source, destination)) {
        return inven_loot_window_is_active()
            ? NetworkInventoryTransferDisposition::Reject
            : NetworkInventoryTransferDisposition::ApplyLocally;
    }
    std::uint64_t turnRevision = networkWorldPhase() == SessionPhase::Combat
        ? networkWorldCombatTurnRevision() : 0;
    if (quantity == 0 || quantity > availableQuantity) {
        return NetworkInventoryTransferDisposition::Reject;
    }

    std::optional<EntityId> sourceId = networkWorldFindEntity(source);
    std::optional<EntityId> destinationId = networkWorldFindEntity(destination);
    std::optional<EntityId> itemId = networkWorldFindEntity(item);
    ItemDescriptor itemDescriptor;
    if (!sourceId.has_value()
        || !destinationId.has_value()
        || !networkWorldDescribeItem(item, itemDescriptor)) {
        debug_printf("Multiplayer inventory transfer has an invalid entity.\n");
        return NetworkInventoryTransferDisposition::Reject;
    }
    if (!itemId.has_value()
        && (item->owner != source || item->data.inventory.length != 0)) {
        debug_printf("Multiplayer can only introduce a direct, empty player inventory item.\n");
        return NetworkInventoryTransferDisposition::Reject;
    }
    if (launchOptions.mode == NetworkLaunchMode::Host) {
        if (!itemId.has_value()) {
            itemId = networkWorldEnsureItemRegistered(item);
        }
        if (!itemId.has_value()) {
            debug_printf("Multiplayer host could not assign an item entity ID.\n");
            return NetworkInventoryTransferDisposition::Reject;
        }
        bool accepted = submitHostCommand(InventoryTransferCommand {
            *sourceId,
            *destinationId,
            *itemId,
            quantity,
            availableQuantity,
            itemDescriptor,
            turnRevision,
        });
        return accepted
            ? NetworkInventoryTransferDisposition::DeferToHost
            : NetworkInventoryTransferDisposition::Reject;
    }
    if (launchOptions.mode != NetworkLaunchMode::Join) {
        return NetworkInventoryTransferDisposition::Reject;
    }

    if (!itemId.has_value()) {
        debug_printf("Multiplayer guest item is awaiting host identity.\n");
        return NetworkInventoryTransferDisposition::Reject;
    }

    if (!lobby.sendLocalInventoryTransfer(*sourceId,
            *destinationId,
            *itemId,
            quantity,
            availableQuantity,
            networkWorldPhaseRevision(),
            {},
            itemDescriptor,
            turnRevision)) {
        debug_printf("Multiplayer inventory transfer command could not be sent.\n");
        return NetworkInventoryTransferDisposition::Reject;
    }
    return NetworkInventoryTransferDisposition::DeferToHost;
}

NetworkItemDropDisposition networkRuntimePrepareLocalItemDrop(Object* source,
    Object* item,
    std::uint32_t quantity,
    std::uint32_t sourceQuantity)
{
    if (!networkWorldActive() || networkWorldItemDropInProgress()) {
        return NetworkItemDropDisposition::ApplyLocally;
    }
    if (!networkWorldIsLocalItemDrop(source, item)) {
        return NetworkItemDropDisposition::ApplyLocally;
    }
    if (quantity == 0
        || quantity > sourceQuantity
        || sourceQuantity > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())) {
        return NetworkItemDropDisposition::Reject;
    }

    if (launchOptions.mode == NetworkLaunchMode::Join
        && pendingLocalItemDrop.has_value()) {
        if (pendingLocalItemDrop->source == source
            && pendingLocalItemDrop->item == item
            && quantity == 1
            && pendingLocalItemDrop->remainingQuantity < sourceQuantity) {
            pendingLocalItemDrop->remainingQuantity++;
            return NetworkItemDropDisposition::DeferToHost;
        }
        debug_printf("Multiplayer item drop is waiting for host confirmation.\n");
        return NetworkItemDropDisposition::Reject;
    }

    std::optional<EntityId> sourceId = networkWorldFindEntity(source);
    std::optional<EntityId> itemId = networkWorldFindEntity(item);
    ItemDescriptor itemDescriptor;
    if (!sourceId.has_value() || !networkWorldDescribeItem(item, itemDescriptor)) {
        debug_printf("Multiplayer item drop has an invalid entity.\n");
        return NetworkItemDropDisposition::Reject;
    }
    if (!itemId.has_value()
        && (item->owner != source || item->data.inventory.length != 0)) {
        debug_printf("Multiplayer can only introduce a direct, empty dropped item.\n");
        return NetworkItemDropDisposition::Reject;
    }

    if (launchOptions.mode == NetworkLaunchMode::Host) {
        if (!itemId.has_value()) {
            itemId = networkWorldEnsureItemRegistered(item);
        }
        if (!itemId.has_value()) {
            debug_printf("Multiplayer host could not assign a dropped item entity ID.\n");
            return NetworkItemDropDisposition::Reject;
        }
        bool accepted = submitHostCommand(ItemDropCommand {
            *sourceId,
            *itemId,
            quantity,
            sourceQuantity,
            itemDescriptor,
        });
        return accepted
            ? NetworkItemDropDisposition::DeferToHost
            : NetworkItemDropDisposition::Reject;
    }
    if (launchOptions.mode != NetworkLaunchMode::Join) {
        return NetworkItemDropDisposition::Reject;
    }

    if (!itemId.has_value()) {
        debug_printf("Multiplayer guest item is awaiting host identity.\n");
        return NetworkItemDropDisposition::Reject;
    }

    if (!lobby.sendLocalItemDrop(*sourceId,
            itemId.value_or(EntityId {}),
            quantity,
            sourceQuantity,
            networkWorldPhaseRevision(),
            {},
            -1,
            -1,
            itemDescriptor)) {
        debug_printf("Multiplayer item drop command could not be sent.\n");
        return NetworkItemDropDisposition::Reject;
    }
    pendingLocalItemDrop = PendingLocalItemDrop {
        source,
        item,
        *sourceId,
        itemId.value_or(EntityId {}),
        quantity,
    };
    return NetworkItemDropDisposition::DeferToHost;
}

void networkRuntimeHandleLocalItemDrop(Object* source,
    Object* item,
    std::uint32_t quantity,
    std::uint32_t sourceQuantity)
{
    if (!networkWorldActive()
        || networkWorldItemDropInProgress()
        || source == nullptr
        || item == nullptr
        || item->owner != nullptr
        || item->tile < 0) {
        return;
    }
    if (launchOptions.mode != NetworkLaunchMode::Host) {
        return;
    }

    std::optional<EntityId> sourceId = networkWorldFindEntity(source);
    std::optional<EntityId> itemId = networkWorldFindEntity(item);
    ItemDescriptor itemDescriptor;
    if (!sourceId.has_value()
        || !itemId.has_value()
        || !networkWorldDescribeItem(item, itemDescriptor)) {
        debug_printf("Multiplayer item drop could not resolve its authoritative identity.\n");
        return;
    }

    if (!lobby.sendLocalItemDrop(*sourceId,
            *itemId,
            quantity,
            sourceQuantity,
            networkWorldPhaseRevision(),
            networkWorldTakeLastItemSplit(),
            item->tile,
            item->elevation,
            itemDescriptor)) {
        debug_printf("Multiplayer item drop could not be published.\n");
    }
}

bool networkRuntimeHandleLocalMoneyDrop(Object* source, Object* item, std::uint32_t quantity)
{
    if (!networkWorldActive()
        || source == nullptr
        || item == nullptr
        || item->pid != PROTO_ID_MONEY
        || !networkWorldIsLocalItemDrop(source, item)) {
        return false;
    }

    int available = item_count(source, item);
    std::uint32_t sourceQuantity = static_cast<std::uint32_t>(std::max(available, 0));
    NetworkItemDropDisposition disposition = networkRuntimePrepareLocalItemDrop(
        source,
        item,
        quantity,
        sourceQuantity);
    if (disposition == NetworkItemDropDisposition::Reject
        || disposition == NetworkItemDropDisposition::DeferToHost) {
        return true;
    }
    if (!networkWorldApplyLocalItemDrop(source, item, quantity)) {
        debug_printf("Multiplayer host could not apply a local caps drop.\n");
        return true;
    }
    networkRuntimeHandleLocalItemDrop(source, item, quantity, sourceQuantity);
    return true;
}

void networkRuntimeLeaveWorld()
{
    smokeRosterHostReleased = false;
    initialHostWorldWaiting = initialSetupAnimationDrain = initialHostCanceled = false;
    initialWorldCheckpoint.reset();
    if (agentStartupProbe.liveProbeActive) engineExecutionProbeEnd();
    agentStartupProbe = {};
    discardPendingLoadedSave();
    pendingCombatEffectAcks.clear();
    pendingTheftPresentations.clear();
    pendingLootPresentations.clear();
    lastSentLocalRotation = -1;
    nextHostCommandSequence = 1;
    nextDirectTradeId = 1;
    lastSentCombatEndRevision = 0;
    pendingRecoveryRequest.reset();
    pendingLocalItemDrop.reset();
    pendingLocalExitGrid.reset();
    networkWorldLeave();
    agentJournalWriteWorldExit();
}

void networkRuntimeStop()
{
    smokeRosterHostReleased = false;
    initialHostWorldWaiting = initialSetupAnimationDrain = initialHostCanceled = false;
    initialWorldCheckpoint.reset();
    if (agentStartupProbe.liveProbeActive) engineExecutionProbeEnd();
    agentStartupProbe = {};
    set_background_processing_when_inactive(false);
    set_input_observer(nullptr);
    storyPlaying = storyFailed = false;
    playedStoryRevision = storyCompletionSent = 0;
    networkWorldLeave();
    discardPendingLoadedSave();
    agentJournalWriteWorldExit();
    if (backgroundProcessRegistered) {
        remove_bk_process(networkRuntimeBackgroundProcess);
        backgroundProcessRegistered = false;
    }
    const ProtocolDiagnosticCounters& protocol = lobby.diagnostics().counters();
    std::uint64_t sentMessages = 0;
    std::uint64_t receivedMessages = 0;
    for (std::size_t index = 0; index < protocol.sentByKind.size(); index++) {
        sentMessages += protocol.sentByKind[index];
        receivedMessages += protocol.receivedByKind[index];
    }
    if (sentMessages != 0 || receivedMessages != 0
        || protocol.rejectedPackets != 0
        || protocol.sentChecksums != 0 || protocol.receivedChecksums != 0) {
        std::fprintf(stderr,
            "MULTIPLAYER_PROTOCOL_DIAGNOSTICS sent=%llu received=%llu rejected=%llu checksums=%llu/%llu\n",
            static_cast<unsigned long long>(sentMessages),
            static_cast<unsigned long long>(receivedMessages),
            static_cast<unsigned long long>(protocol.rejectedPackets),
            static_cast<unsigned long long>(protocol.sentChecksums),
            static_cast<unsigned long long>(protocol.receivedChecksums));
    }
    lobby.stop();
    rosterLobby.stop();
    rosterBootstrap.stop();
    rosterPregameStarted = rosterGameplayStarted = false;
    rosterSheets.clear();
    pendingRosterRecoveryRequest.reset();
    bootstrap.stop();
    discardReconnectTransport();
    reconnectTokens.invalidateAll();
    lobbyStarted = false;
    pendingRecoveryRequest.reset();
    pendingLocalItemDrop.reset();
    pendingLocalExitGrid.reset();
    nextAuthoritativeState = {};
    nextAgentWorldReport = {};
    announcedWorldMapProposer.reset();
    announcedWorldMapReadyPlayers.clear();
    announcedLocalIdentity.clear();
    announcedExitGathering.clear();
}

} // namespace multiplayer
} // namespace fallout

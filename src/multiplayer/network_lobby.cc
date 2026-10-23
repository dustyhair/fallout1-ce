#include <type_traits>
#include "multiplayer/network_lobby.h"

#include <algorithm>
#include <limits>
#include <utility>
#include <variant>

#include "multiplayer/gameplay_wire.h"
#include "multiplayer/protocol.h"
#include "multiplayer/roster_network_lobby.h"

namespace fallout {
namespace multiplayer {
namespace {

constexpr std::size_t kLobbyHeaderSize = 4;
constexpr std::size_t kChatHeaderSize = 6;
constexpr std::size_t kMaxQueuedChatMessages = 32;
constexpr std::size_t kMaxPendingGameplayCommands = 64;
constexpr std::size_t kMaxQueuedStoryCompletionsPerPeer = 4;
constexpr std::uint16_t kRecoveryWireVersion = 4;
constexpr std::size_t kRecoveryHeaderSize = 4;

enum class RecoveryMessageType : std::uint8_t {
    Request = 1,
    Snapshot = 2,
    Complete = 3,
    Applied = 4,
    EndingApplied = 5,
    StoryCompleted = 6,
};

void appendUInt16(std::vector<std::uint8_t>& bytes, std::uint16_t value)
{
    bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

void appendUInt32(std::vector<std::uint8_t>& bytes, std::uint32_t value)
{
    bytes.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFF));
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFF));
}

void appendUInt64(std::vector<std::uint8_t>& bytes, std::uint64_t value)
{
    for (int shift = 56; shift >= 0; shift -= 8) {
        bytes.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFF));
    }
}

std::uint16_t readUInt16(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(bytes[offset]) << 8)
        | static_cast<std::uint16_t>(bytes[offset + 1]));
}

std::uint32_t readUInt32(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    return (static_cast<std::uint32_t>(bytes[offset]) << 24)
        | (static_cast<std::uint32_t>(bytes[offset + 1]) << 16)
        | (static_cast<std::uint32_t>(bytes[offset + 2]) << 8)
        | static_cast<std::uint32_t>(bytes[offset + 3]);
}

std::uint64_t readUInt64(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    std::uint64_t value = 0;
    for (int index = 0; index < 8; index++) {
        value = (value << 8) | bytes[offset + index];
    }
    return value;
}

bool isKnownCharacterLobbyError(CharacterLobbyError error)
{
    return error > CharacterLobbyError::None && error <= CharacterLobbyError::TrailingData;
}

bool isValidChatText(const std::string& text)
{
    if (text.empty() || text.size() > kMaxLobbyChatMessageLength) {
        return false;
    }
    for (unsigned char ch : text) {
        if (ch < 0x20 || ch > 0x7E) {
            return false;
        }
    }
    return true;
}

EntityId eventActorId(const GameEventPayload& payload)
{
    return std::visit([](const auto& event) {
        if constexpr (std::is_same_v<std::decay_t<decltype(event)>, NpcBarterStateChangedEvent>) return event.state.buyerId;
        else return event.actorId;
    }, payload);
}

bool isSupportedLiveEvent(const GameEventPayload& payload)
{
    return std::holds_alternative<EquipmentChangedEvent>(payload)
        || std::holds_alternative<CombatRequestedEvent>(payload)
        || std::holds_alternative<ActorMovementStartedEvent>(payload)
        || std::holds_alternative<ActorFacingChangedEvent>(payload)
        || std::holds_alternative<DoorUseStartedEvent>(payload)
        || std::holds_alternative<ItemPickupStartedEvent>(payload)
        || std::holds_alternative<ItemPickupCompletedEvent>(payload)
        || std::holds_alternative<LootStartedEvent>(payload)
        || std::holds_alternative<SkillUseStartedEvent>(payload)
        || std::holds_alternative<ItemUseStartedEvent>(payload)
        || std::holds_alternative<ElevatorTransitionedEvent>(payload)
        || std::holds_alternative<ExitGridTransitionedEvent>(payload)
        || std::holds_alternative<SceneryTransitionedEvent>(payload)
        || std::holds_alternative<RestStateChangedEvent>(payload)
        || std::holds_alternative<InventoryTransferredEvent>(payload)
        || std::holds_alternative<CapsDistributedEvent>(payload)
        || std::holds_alternative<NpcBarterStateChangedEvent>(payload)
        || std::holds_alternative<DirectTradeStateChangedEvent>(payload)
        || std::holds_alternative<ItemDroppedEvent>(payload)
        || std::holds_alternative<AttackStartedEvent>(payload)
        || std::holds_alternative<CombatTurnStateChangedEvent>(payload)
        || std::holds_alternative<CombatActionResolvedEvent>(payload)
        || std::holds_alternative<PartyExperienceAwardedEvent>(payload)
        || std::holds_alternative<SharedModalStateChangedEvent>(payload)
        || std::holds_alternative<WorldMapRouteSelectedEvent>(payload)
        || std::holds_alternative<WorldMapArrivedEvent>(payload)
        || std::holds_alternative<DialogueRequestedEvent>(payload)
        || std::holds_alternative<DialogueVoteRecordedEvent>(payload)
        || std::holds_alternative<DialoguePresentationEvent>(payload)
        || std::holds_alternative<SharedActivityPublishedEvent>(payload)
        || std::holds_alternative<PlayerFeedbackEvent>(payload);
}

} // namespace

void NetworkLobby::resetSession(NetworkLaunchMode mode, SessionId sessionId)
{
    stop();
    _mode = mode;
    _sessionId = sessionId;
    _error = NetworkLobbyError::None;
    _sheetError = CharacterLobbyError::None;
    _nextSendSequence = 2;
    _nextReceiveSequence = 2;
    _localSheet.reset();
    _peerSheet.reset();
    _startRequested = false;
    _nextLocalCommandSequence = 1;
    _nextEventSequence = 1;
    _nextExpectedEventSequence = 1;
    _lastAppliedEventSequence = {};
    _lastDeliveredEventSequence = {};
    _latestReceivedCheckpoint = {};
    _terminalCheckpointReceived = false;
    _acknowledgedEndingPhaseRevision = 0;
    _storyCompletions.clear();
    _acknowledgedEvents.clear();
    _pendingCommands.clear();
    _recoveryRequests.clear();
    _peerCommands.clear();
    _commandResults.clear();
    _peerEvents.clear();
    _chatMessages.clear();
    _peerSnapshots.clear();
    _authoritativeStates.clear();
    _recovering = false;
    _eventJournal.clear();
    _diagnostics.reset();
    _roster = false;
    _localPlayerId = mode == NetworkLaunchMode::Host ? kHostPlayerId : kGuestPlayerId;
    _incomingPlayer = {};
    _sendTarget = {};
    _lastCommandOrigin = {};
    _lastRecoveryOrigin = {};
    _endingAcknowledgements.clear();
    _rosterSheets = {};
    _playerActors = {};
}

bool NetworkLobby::start(NetworkLaunchMode mode, SessionId sessionId, std::unique_ptr<Transport> transport)
{
    resetSession(mode, sessionId);

    if ((mode != NetworkLaunchMode::Host && mode != NetworkLaunchMode::Join)
        || sessionId.value == 0
        || transport == nullptr
        || !transport->isConnected()) {
        _state = NetworkLobbyState::Failed;
        _error = NetworkLobbyError::InvalidStart;
        return false;
    }

    _transport = std::move(transport);
    _state = NetworkLobbyState::Waiting;
    return true;
}

bool NetworkLobby::initializeRoster(SessionId sessionId, PlayerId localPlayerId,
    const std::vector<CharacterCreationSheet>& sheets)
{
    resetSession(localPlayerId == kHostPlayerId ? NetworkLaunchMode::Host : NetworkLaunchMode::Join, sessionId);
    if (sessionId.value == 0 || sheets.size() < 2 || sheets.size() > kMaximumSessionPlayers
        || localPlayerId.value == 0 || localPlayerId.value > sheets.size()) {
        fail(NetworkLobbyError::InvalidStart);
        return false;
    }
    for (const auto& sheet : sheets) {
        if (validateCharacterSheet(sheet) != CharacterLobbyError::None
            || sheet.playerId.value > sheets.size()
            || _rosterSheets[sheet.playerId.value - 1].has_value()) {
            fail(NetworkLobbyError::InvalidStart);
            return false;
        }
        _rosterSheets[sheet.playerId.value - 1] = sheet;
        _playerActors[sheet.playerId.value - 1] = EntityId { sheet.playerId.value };
    }
    for (std::size_t index = 0; index < sheets.size(); index++) {
        if (!_rosterSheets[index].has_value()) {
            fail(NetworkLobbyError::InvalidStart);
            return false;
        }
    }
    _roster = true;
    _localPlayerId = localPlayerId;
    _localSheet = *_rosterSheets[localPlayerId.value - 1];
    _peerSheet = *_rosterSheets[localPlayerId == kHostPlayerId ? 1 : 0];
    _state = NetworkLobbyState::Ready;
    _startRequested = true;
    return true;
}

bool NetworkLobby::startRosterHost(SessionId sessionId,
    const std::vector<CharacterCreationSheet>& sheets, std::vector<NetworkPeerStream> peers)
{
    if (!initializeRoster(sessionId, kHostPlayerId, sheets)) return false;
    if (peers.size() != sheets.size() - 1) {
        fail(NetworkLobbyError::InvalidStart);
        return false;
    }
    for (auto& peer : peers) {
        if (peer.playerId.value < 2 || sheet(peer.playerId) == nullptr
            || peer.transport == nullptr || !peer.transport->isConnected()
            || peer.nextSendSequence < 2 || peer.nextReceiveSequence < 2
            || peer.nextSendSequence == std::numeric_limits<std::uint64_t>::max()
            || peer.nextReceiveSequence == std::numeric_limits<std::uint64_t>::max()
            || _rosterPeers[peer.playerId.value - 1].transport != nullptr) {
            fail(NetworkLobbyError::InvalidStart);
            return false;
        }
        auto& slot = _rosterPeers[peer.playerId.value - 1];
        slot.transport = std::move(peer.transport);
        slot.nextSend = peer.nextSendSequence;
        slot.nextReceive = peer.nextReceiveSequence;
    }
    return true;
}

bool NetworkLobby::startRosterGuest(SessionId sessionId, PlayerId localPlayerId,
    const std::vector<CharacterCreationSheet>& sheets, NetworkPeerStream host)
{
    if (!initializeRoster(sessionId, localPlayerId, sheets)) return false;
    if (localPlayerId == kHostPlayerId || host.playerId != kHostPlayerId
        || host.transport == nullptr || !host.transport->isConnected()
        || host.nextSendSequence < 2 || host.nextReceiveSequence < 2
        || host.nextSendSequence == std::numeric_limits<std::uint64_t>::max()
        || host.nextReceiveSequence == std::numeric_limits<std::uint64_t>::max()) {
        fail(NetworkLobbyError::InvalidStart);
        return false;
    }
    _transport = std::move(host.transport);
    _nextSendSequence = host.nextSendSequence;
    _nextReceiveSequence = host.nextReceiveSequence;
    return true;
}

bool NetworkLobby::rosterHost() const { return _roster && _mode == NetworkLaunchMode::Host; }
bool NetworkLobby::hasSendTransport() const { return rosterHost() || _transport != nullptr; }
PlayerId NetworkLobby::localPlayerId() const { return _localPlayerId; }

EntityId NetworkLobby::playerActorId(PlayerId playerId) const
{
    if (!_roster) return EntityId { playerId.value };
    return playerId.value > 0 && playerId.value <= _playerActors.size()
        ? _playerActors[playerId.value - 1] : EntityId {};
}

EntityId NetworkLobby::localActorId() const { return playerActorId(_localPlayerId); }

PlayerId NetworkLobby::incomingPlayerId() const
{
    return rosterHost() ? _incomingPlayer : (_mode == NetworkLaunchMode::Host ? kGuestPlayerId : kHostPlayerId);
}

bool NetworkLobby::setPlayerActor(PlayerId playerId, EntityId actorId)
{
    if (!_roster || sheet(playerId) == nullptr || !isValid(actorId)) return false;
    for (std::size_t index = 0; index < _playerActors.size(); index++) {
        if (index != playerId.value - 1 && _playerActors[index] == actorId) return false;
    }
    _playerActors[playerId.value - 1] = actorId;
    return true;
}

const CharacterCreationSheet* NetworkLobby::sheet(PlayerId playerId) const
{
    if (_roster) {
        if (playerId.value == 0 || playerId.value > _rosterSheets.size()) return nullptr;
        const auto& value = _rosterSheets[playerId.value - 1];
        return value.has_value() ? &*value : nullptr;
    }
    if (_localSheet && _localSheet->playerId == playerId) return &*_localSheet;
    if (_peerSheet && _peerSheet->playerId == playerId) return &*_peerSheet;
    return nullptr;
}

std::vector<PlayerId> NetworkLobby::connectedPeerIds() const
{
    std::vector<PlayerId> result;
    if (rosterHost()) {
        for (std::size_t index = 1; index < _rosterPeers.size(); index++) {
            if (_rosterPeers[index].transport && _rosterPeers[index].transport->isConnected())
                result.push_back(PlayerId { static_cast<std::uint32_t>(index + 1) });
        }
    } else if (_transport && _transport->isConnected()) {
        result.push_back(_mode == NetworkLaunchMode::Host ? kGuestPlayerId : kHostPlayerId);
    }
    return result;
}

bool NetworkLobby::peerConnected(PlayerId playerId) const
{
    const auto ids = connectedPeerIds();
    return std::find(ids.begin(), ids.end(), playerId) != ids.end();
}

NetworkLobbyError NetworkLobby::peerError(PlayerId playerId) const
{
    if (rosterHost() && playerId.value >= 2 && playerId.value <= _rosterPeers.size())
        return _rosterPeers[playerId.value - 1].error;
    return _error;
}

bool NetworkLobby::sendLocalMove(
    int destinationTile,
    int elevation,
    bool running,
    int startingTile,
    const std::vector<std::uint8_t>& path,
    std::uint32_t phaseRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        ActorMovementStartedEvent { actorId, destinationTile, elevation, running, startingTile, path },
        MoveCommand { destinationTile, elevation, running },
        phaseRevision);
}

bool NetworkLobby::sendLocalDoorUse(EntityId targetId, std::uint32_t phaseRevision, std::uint64_t turnRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        DoorUseStartedEvent { actorId, targetId },
        InteractCommand { targetId, turnRevision },
        phaseRevision, turnRevision == 0 ? SessionPhase::Exploration : SessionPhase::Combat);
}

bool NetworkLobby::sendLocalPickup(EntityId targetId, std::uint32_t phaseRevision, std::uint64_t turnRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        ItemPickupStartedEvent { actorId, targetId },
        PickupCommand { targetId, turnRevision },
        phaseRevision, turnRevision == 0 ? SessionPhase::Exploration : SessionPhase::Combat);
}

bool NetworkLobby::sendLocalLoot(EntityId targetId, std::uint32_t phaseRevision, std::uint64_t turnRevision, bool targetChange)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        LootStartedEvent { actorId, targetId, turnRevision },
        LootCommand { targetId, turnRevision, targetChange },
        phaseRevision, turnRevision == 0 ? SessionPhase::Exploration : SessionPhase::Combat);
}

bool NetworkLobby::sendLocalSkillUse(EntityId targetId, ExplorationSkill skill, std::uint32_t phaseRevision,
    std::uint64_t turnRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        SkillUseStartedEvent { actorId, targetId, skill },
        UseSkillCommand { targetId, skill, turnRevision },
        phaseRevision, turnRevision == 0 ? SessionPhase::Exploration : SessionPhase::Combat);
}

bool NetworkLobby::sendLocalItemUse(EntityId itemId, EntityId targetId, std::uint32_t phaseRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        ItemUseStartedEvent { actorId, itemId, targetId },
        UseItemOnCommand { itemId, targetId },
        phaseRevision);
}

bool NetworkLobby::sendLocalElevator(std::int32_t elevatorType, std::int32_t destinationLevel, std::uint32_t phaseRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        ElevatorTransitionedEvent { actorId, elevatorType, 0,
            { PlayerTransitionPlacement { playerId, actorId, 0, 0, 0 } }, phaseRevision },
        ElevatorCommand { elevatorType, destinationLevel },
        phaseRevision);
}

bool NetworkLobby::sendLocalExitGrid(EntityId exitId, std::uint32_t phaseRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        ExitGridTransitionedEvent {
            actorId,
            exitId,
            0,
            { PlayerTransitionPlacement { playerId, actorId, 0, 0, 0 } },
            phaseRevision,
        },
        ExitGridCommand { exitId },
        phaseRevision);
}

bool NetworkLobby::sendLocalSceneryTransition(EntityId transitionId, std::uint32_t phaseRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        SceneryTransitionedEvent {
            actorId,
            transitionId,
            0,
            { PlayerTransitionPlacement { playerId, actorId, 0, 0, 0 } },
            phaseRevision,
        },
        SceneryTransitionCommand { transitionId },
        phaseRevision);
}

bool NetworkLobby::sendLocalRest(std::int32_t minutes, std::uint32_t phaseRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        RestStateChangedEvent { actorId, minutes, false, 1, phaseRevision },
        RestCommand { minutes },
        phaseRevision);
}

bool NetworkLobby::sendLocalAttack(EntityId targetId, std::int32_t hitMode,
    std::int32_t hitLocation, std::uint64_t turnRevision, std::uint32_t phaseRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        AttackStartedEvent { actorId, targetId, hitMode, hitLocation },
        AttackCommand { targetId, hitMode, hitLocation, turnRevision },
        phaseRevision);
}

bool NetworkLobby::sendLocalEndTurn(std::uint64_t turnRevision, std::uint32_t phaseRevision)
{
    if (_mode != NetworkLaunchMode::Join) {
        return false;
    }
    EntityId actorId = localActorId();
    return sendLocalAction(
        CombatTurnStateChangedEvent { actorId, SessionPhase::Combat, phaseRevision, {} },
        EndTurnCommand { turnRevision }, phaseRevision, SessionPhase::Combat);
}

bool NetworkLobby::sendLocalCombatMove(std::int32_t tile,
    std::int32_t elevation, bool running, std::uint64_t turnRevision,
    std::uint32_t phaseRevision)
{
    EntityId actorId = localActorId();
    return _mode == NetworkLaunchMode::Join && sendLocalAction(
        CombatActionResolvedEvent { actorId, CombatActionKind::Move,
            {}, turnRevision, phaseRevision },
        CombatMoveCommand { turnRevision, tile, elevation, running },
        phaseRevision, SessionPhase::Combat);
}

bool NetworkLobby::sendLocalCombatItem(EntityId itemId, EntityId targetId,
    std::uint64_t turnRevision, std::uint32_t phaseRevision, std::int32_t timerSeconds)
{
    EntityId actorId = localActorId();
    return _mode == NetworkLaunchMode::Join && sendLocalAction(
        CombatActionResolvedEvent { actorId, CombatActionKind::UseItem,
            itemId, turnRevision, phaseRevision },
        CombatItemCommand { turnRevision, itemId, targetId, timerSeconds },
        phaseRevision, SessionPhase::Combat);
}

bool NetworkLobby::sendLocalCombatReload(EntityId weaponId,
    std::int32_t hitMode, std::uint64_t turnRevision,
    std::uint32_t phaseRevision)
{
    EntityId actorId = localActorId();
    return _mode == NetworkLaunchMode::Join && sendLocalAction(
        CombatActionResolvedEvent { actorId, CombatActionKind::Reload,
            weaponId, turnRevision, phaseRevision },
        CombatReloadCommand { turnRevision, weaponId, hitMode },
        phaseRevision, SessionPhase::Combat);
}

bool NetworkLobby::sendLocalInventoryAction(const InventoryActionCommand& command, std::uint32_t phaseRevision)
{
    return sendLocalAction(EquipmentChangedEvent { localActorId() },
        command, phaseRevision, command.turnRevision == 0
            ? SessionPhase::Exploration : SessionPhase::Combat);
}

bool NetworkLobby::sendLocalStartCombat(const StartCombatCommand& command, std::uint32_t phaseRevision)
{
    return sendLocalAction(CombatRequestedEvent { localActorId() },
        command, phaseRevision, SessionPhase::Exploration);
}

bool NetworkLobby::sendLocalCharacterAdvance(const CharacterAdvanceCommand& command, std::uint32_t phaseRevision)
{
    return sendLocalAction(EquipmentChangedEvent { localActorId() },
        command, phaseRevision, SessionPhase::Exploration);
}

bool NetworkLobby::sendLocalEquipment(const EquipmentCommand& equipment, std::uint32_t phaseRevision)
{
    return sendLocalAction(EquipmentChangedEvent { localActorId() },
        equipment, phaseRevision, equipment.turnRevision == 0
            ? SessionPhase::Exploration : SessionPhase::Combat);
}

bool NetworkLobby::sendLocalCombatFace(std::int32_t rotation,
    std::uint64_t turnRevision, std::uint32_t phaseRevision)
{
    EntityId actorId = localActorId();
    return _mode == NetworkLaunchMode::Join && sendLocalAction(
        CombatActionResolvedEvent { actorId, CombatActionKind::Face,
            {}, turnRevision, phaseRevision },
        CombatFaceCommand { turnRevision, rotation },
        phaseRevision, SessionPhase::Combat);
}

bool NetworkLobby::sendLocalTalk(EntityId targetId, std::uint32_t phaseRevision)
{
    return _mode == NetworkLaunchMode::Join && sendLocalAction(
        DialogueRequestedEvent { localActorId(), targetId, phaseRevision + 1 },
        TalkCommand { targetId }, phaseRevision);
}

bool NetworkLobby::sendLocalDialogueVote(std::uint64_t revision,
    std::uint8_t option, std::uint32_t phaseRevision)
{
    return _mode == NetworkLaunchMode::Join && sendLocalAction(
        DialogueVoteRecordedEvent { localActorId(), revision, option },
        DialogueVoteCommand { revision, option }, phaseRevision,
        SessionPhase::Dialogue);
}

bool NetworkLobby::sendLocalNpcBarter(const NpcBarterCommand& command, std::uint32_t phaseRevision)
{
    return _mode == NetworkLaunchMode::Join && sendLocalAction(
        NpcBarterStateChangedEvent {}, command, phaseRevision, SessionPhase::Dialogue);
}

bool NetworkLobby::sendLocalDirectTrade(const DirectTradeCommand& trade,
    std::uint32_t phaseRevision)
{
    if (_mode != NetworkLaunchMode::Join) return false;
    return sendLocalAction(DirectTradeStateChangedEvent {}, trade,
        phaseRevision,
        trade.action == DirectTradeAction::Begin
            ? SessionPhase::Exploration
            : SessionPhase::Dialogue);
}

bool NetworkLobby::sendLocalSharedModal(SharedModalKind kind, bool open, SessionPhase currentPhase, std::uint32_t phaseRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    SessionPhase phase = open ? sharedModalPhase(kind) : SessionPhase::Exploration;
    return sendLocalAction(
        SharedModalStateChangedEvent { actorId, kind, open, phase, phaseRevision },
        SharedModalCommand { kind, open },
        phaseRevision,
        kind == SharedModalKind::WorldMap && !open ? currentPhase : SessionPhase::Lobby);
}

bool NetworkLobby::sendLocalWorldMapRoute(const WorldMapRouteCommand& route, std::uint32_t phaseRevision)
{
    PlayerId playerId = _localPlayerId;
    return sendLocalAction(
        WorldMapRouteSelectedEvent { EntityId { playerId.value }, route.targetX, route.targetY, route.clear },
        route,
        phaseRevision,
        SessionPhase::Transition);
}

bool NetworkLobby::sendLocalInventoryTransfer(EntityId sourceId,
    EntityId destinationId,
    EntityId itemId,
    std::uint32_t quantity,
    std::uint32_t sourceQuantity,
    std::uint32_t phaseRevision,
    EntityId remainderItemId,
    ItemDescriptor itemDescriptor,
    std::uint64_t turnRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        InventoryTransferredEvent { actorId, sourceId, destinationId, itemId, quantity, sourceQuantity, remainderItemId, itemDescriptor },
        InventoryTransferCommand { sourceId, destinationId, itemId, quantity, sourceQuantity, itemDescriptor, turnRevision },
        phaseRevision, turnRevision == 0 ? SessionPhase::Exploration : SessionPhase::Combat);
}

bool NetworkLobby::sendLocalItemDrop(EntityId sourceId,
    EntityId itemId,
    std::uint32_t quantity,
    std::uint32_t sourceQuantity,
    std::uint32_t phaseRevision,
    EntityId remainderItemId,
    std::int32_t tile,
    std::int32_t elevation,
    ItemDescriptor itemDescriptor)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        ItemDroppedEvent { actorId, sourceId, itemId, quantity, sourceQuantity, remainderItemId, tile, elevation, itemDescriptor },
        ItemDropCommand { sourceId, itemId, quantity, sourceQuantity, itemDescriptor },
        phaseRevision);
}

bool NetworkLobby::sendLocalFacing(int rotation, std::uint32_t phaseRevision)
{
    PlayerId playerId = _localPlayerId;
    EntityId actorId = playerActorId(playerId);
    return sendLocalAction(
        ActorFacingChangedEvent { actorId, rotation },
        FaceCommand { rotation },
        phaseRevision);
}

bool NetworkLobby::sendLocalAction(
    GameEventPayload eventPayload,
    GameCommandPayload commandPayload,
    std::uint32_t phaseRevision,
    SessionPhase phaseOverride)
{
    bool connected = _state == NetworkLobbyState::Ready && hasSendTransport();
    bool hostContinuing = _mode == NetworkLaunchMode::Host && _state == NetworkLobbyState::Disconnected;
    if ((!connected && !hostContinuing) || !_startRequested) {
        return false;
    }
    if (_mode == NetworkLaunchMode::Join && _recovering) {
        return false;
    }

    PlayerId playerId = _localPlayerId;
    if (_mode == NetworkLaunchMode::Join) {
        if (_pendingCommands.size() >= kMaxPendingGameplayCommands) return false;
        GameCommand command;
        command.sequence.value = _nextLocalCommandSequence;
        command.playerId = playerId;
        command.actorId = playerActorId(playerId);
        const SharedModalCommand* modal = std::get_if<SharedModalCommand>(&commandPayload);
        command.expectedPhase = phaseOverride != SessionPhase::Lobby
            ? phaseOverride
            : (std::holds_alternative<AttackCommand>(commandPayload)
                || std::holds_alternative<CombatMoveCommand>(commandPayload)
                || std::holds_alternative<CombatItemCommand>(commandPayload)
                || std::holds_alternative<CombatReloadCommand>(commandPayload)
                || std::holds_alternative<CombatFaceCommand>(commandPayload)
                || std::holds_alternative<EndTurnCommand>(commandPayload))
            ? SessionPhase::Combat
            : std::holds_alternative<DialogueVoteCommand>(commandPayload)
            ? SessionPhase::Dialogue
            : modal != nullptr && !modal->open
            ? sharedModalPhase(modal->kind)
            : SessionPhase::Exploration;
        command.expectedPhaseRevision = phaseRevision;
        command.payload = std::move(commandPayload);

        ProtocolEnvelope envelope;
        envelope.sessionId = _sessionId;
        envelope.sequence = _nextSendSequence++;
        if (encodeGameCommand(command, envelope) != GameplayWireError::None) return false;
        // A nonblocking write can fail after releasing some bytes. Retain the
        // intent before sending so either side of that boundary can recover.
        _pendingCommands.push_back(std::move(command));
        _nextLocalCommandSequence++;
        bool sent = sendGameplayEnvelope(std::move(envelope));
        return sent || _state == NetworkLobbyState::Disconnected;
    }

    GameEvent event;
    event.sequence.value = _nextEventSequence;
    event.causedBy.value = _nextLocalCommandSequence;
    event.payload = std::move(eventPayload);
    if (!sendAuthoritativeEvent(std::move(event))) {
        return false;
    }
    _nextLocalCommandSequence++;
    return true;
}

bool NetworkLobby::sendCommandOutcome(AuthoritativeCommandResult outcome)
{
    if (rosterHost()) return sendCommandOutcome(_lastCommandOrigin, std::move(outcome));
    if (_mode != NetworkLaunchMode::Host
        || (_state != NetworkLobbyState::Ready && _state != NetworkLobbyState::Disconnected)
        || !_startRequested
        || (_state == NetworkLobbyState::Ready && !hasSendTransport())) {
        return false;
    }

    if (outcome.event.has_value() && !outcome.replayed) {
        outcome.event->sequence.value = _nextEventSequence;
        outcome.result.firstEventSequence = outcome.event->sequence;
        outcome.result.eventCount = 1;
    }

    if (_state == NetworkLobbyState::Ready) {
        ProtocolEnvelope envelope;
        envelope.sessionId = _sessionId;
        envelope.sequence = _nextSendSequence++;
        if (encodeCommandResult(outcome.result, envelope) != GameplayWireError::None
            || !sendGameplayEnvelope(std::move(envelope))) {
            if (_state != NetworkLobbyState::Disconnected) {
                return false;
            }
        }
    }
    return !outcome.event.has_value()
        || outcome.replayed
        || sendAuthoritativeEvent(std::move(*outcome.event));
}

bool NetworkLobby::sendCommandOutcome(PlayerId origin, AuthoritativeCommandResult outcome,
    std::uint64_t expectedStreamGeneration)
{
    if (!rosterHost()) {
        return origin == kGuestPlayerId && sendCommandOutcome(std::move(outcome));
    }
    if (_state != NetworkLobbyState::Ready || !_startRequested
        || origin.value < 2 || sheet(origin) == nullptr) return false;
    if (outcome.event.has_value() && !outcome.replayed) {
        outcome.event->sequence.value = _nextEventSequence;
        outcome.result.firstEventSequence = outcome.event->sequence;
        outcome.result.eventCount = 1;
    }
    // An old native action may finish after its origin replaces the stream.
    // Its retained intent will replay on that new stream in command order.
    if (expectedStreamGeneration == 0 || expectedStreamGeneration == peerStreamGeneration(origin)) {
        ProtocolEnvelope envelope;
        envelope.sessionId = _sessionId;
        envelope.sequence = nextSendSequence(origin);
        if (encodeCommandResult(outcome.result, envelope) != GameplayWireError::None) return false;
        if (peerConnected(origin)) sendToRosterPeer(origin, std::move(envelope));
    }
    // The authoritative effect belongs to the whole party even if its origin
    // disconnected before the result could be delivered.
    return !outcome.event.has_value() || outcome.replayed
        || sendAuthoritativeEvent(std::move(*outcome.event));
}

std::uint64_t NetworkLobby::peerStreamGeneration(PlayerId playerId) const
{
    return rosterHost() && playerId.value >= 2 && sheet(playerId) != nullptr
        ? _rosterPeers[playerId.value - 1].streamGeneration : 0;
}

bool NetworkLobby::publishLocalCommandOutcome(AuthoritativeCommandResult outcome)
{
    if (_mode != NetworkLaunchMode::Host
        || (_state != NetworkLobbyState::Ready && _state != NetworkLobbyState::Disconnected)
        || !_startRequested) {
        return false;
    }
    if (outcome.result.status == CommandStatus::Rejected) {
        return true;
    }
    if (outcome.replayed) {
        return true;
    }
    if (!outcome.event.has_value()) {
        return outcome.result.eventCount == 0;
    }
    outcome.event->sequence.value = _nextEventSequence;
    return sendAuthoritativeEvent(std::move(*outcome.event));
}

bool NetworkLobby::publishDeferredEvent(GameEvent event)
{
    if (_mode != NetworkLaunchMode::Host
        || (_state != NetworkLobbyState::Ready && _state != NetworkLobbyState::Disconnected)
        || !_startRequested) {
        return false;
    }
    event.sequence.value = _nextEventSequence;
    return sendAuthoritativeEvent(std::move(event));
}

bool NetworkLobby::sendAuthoritativeEvent(GameEvent event)
{
    if (_mode != NetworkLaunchMode::Host
        || (_state != NetworkLobbyState::Ready && _state != NetworkLobbyState::Disconnected)
        || event.sequence.value != _nextEventSequence) {
        return false;
    }

    ProtocolEnvelope envelope;
    envelope.sessionId = _sessionId;
    envelope.sequence = _nextSendSequence++;
    if (encodeGameEvent(event, envelope) != GameplayWireError::None
        || _eventJournal.append(event) != EventJournalError::None) {
        fail(NetworkLobbyError::EncodeFailed);
        return false;
    }
    if (rosterHost()) {
        for (PlayerId peer : connectedPeerIds()) notePublishedEvent(peer, event.sequence);
    }
    if (_state == NetworkLobbyState::Ready && !sendGameplayEnvelope(std::move(envelope))) {
        if (_state != NetworkLobbyState::Disconnected) {
            return false;
        }
    }
    _nextEventSequence++;
    _acknowledgedEvents[kHostPlayerId] = event.sequence;
    return true;
}

bool NetworkLobby::sendGameplayEnvelope(ProtocolEnvelope envelope)
{
    if (rosterHost()) {
        if (isValid(_sendTarget)) return sendToRosterPeer(_sendTarget, std::move(envelope));
        for (PlayerId peer : connectedPeerIds()) {
            sendToRosterPeer(peer, envelope);
        }
        return _state == NetworkLobbyState::Ready;
    }
    Packet packet;
    if (encodeEnvelope(envelope, packet) != ProtocolError::None) {
        fail(NetworkLobbyError::EncodeFailed);
        return false;
    }
    if (_transport == nullptr) {
        fail(NetworkLobbyError::SendFailed);
        return false;
    }
    TransportSendResult sent = _transport->send(std::move(packet));
    if (sent != TransportSendResult::Sent) {
        if (sent == TransportSendResult::Disconnected
            && _state == NetworkLobbyState::Ready
            && _startRequested) {
            markDisconnected();
        } else {
            fail(NetworkLobbyError::SendFailed);
        }
        return false;
    }
    _diagnostics.recordEnvelope(ProtocolDiagnosticDirection::Sent, envelope);
    return true;
}

bool NetworkLobby::sendToRosterPeer(PlayerId playerId, ProtocolEnvelope envelope)
{
    if (!rosterHost() || playerId.value < 2 || sheet(playerId) == nullptr) return false;
    RosterPeer& peer = _rosterPeers[playerId.value - 1];
    if (peer.transport == nullptr) return false;
    if (peer.nextSend == std::numeric_limits<std::uint64_t>::max()) {
        closeRosterPeer(playerId, NetworkLobbyError::ProtocolError);
        return false;
    }
    envelope.sequence = peer.nextSend;
    Packet packet;
    if (encodeEnvelope(envelope, packet) != ProtocolError::None) {
        fail(NetworkLobbyError::EncodeFailed);
        return false;
    }
    peer.nextSend++;
    if (peer.transport->send(std::move(packet)) != TransportSendResult::Sent) {
        closeRosterPeer(playerId, NetworkLobbyError::Disconnected);
        return false;
    }
    _diagnostics.recordEnvelope(ProtocolDiagnosticDirection::Sent, envelope);
    return true;
}

void NetworkLobby::closeRosterPeer(PlayerId playerId, NetworkLobbyError error)
{
    if (playerId.value < 2 || playerId.value > _rosterPeers.size()) return;
    RosterPeer& peer = _rosterPeers[playerId.value - 1];
    if (peer.transport != nullptr) peer.transport->close();
    peer.transport.reset();
    peer.error = error;
    _recoveryRequests.erase(std::remove_if(_recoveryRequests.begin(), _recoveryRequests.end(),
        [playerId](const PeerRecoveryRequest& request) { return request.playerId == playerId; }), _recoveryRequests.end());
    // A replacement stream resends its unconfirmed intent. Retaining the old
    // stream's queued copy would return the same result twice after reattach.
    _peerCommands.erase(std::remove_if(_peerCommands.begin(), _peerCommands.end(),
        [playerId](const GameCommand& command) { return command.playerId == playerId; }), _peerCommands.end());
}

bool NetworkLobby::disconnectPeer(PlayerId playerId)
{
    if (!peerConnected(playerId)) return false;
    if (rosterHost()) closeRosterPeer(playerId, NetworkLobbyError::Disconnected);
    else markDisconnected();
    return true;
}

std::optional<GameCommand> NetworkLobby::takePeerCommand()
{
    if (_peerCommands.empty()) {
        return std::nullopt;
    }
    GameCommand command = std::move(_peerCommands.front());
    _peerCommands.pop_front();
    _lastCommandOrigin = command.playerId;
    return command;
}

std::optional<CommandResult> NetworkLobby::takeCommandResult()
{
    if (_commandResults.empty()) {
        return std::nullopt;
    }
    CommandResult result = _commandResults.front();
    _commandResults.pop_front();
    return result;
}

std::optional<GameEvent> NetworkLobby::takePeerEvent()
{
    if (_peerEvents.empty()) {
        return std::nullopt;
    }

    // The engine drains events before checkpoints. Let it apply a queued
    // complete state first when that state covers a missing application
    // boundary before this event. Receiving the event alone is not proof
    // that the earlier native state has been applied.
    std::uint64_t deliveredBoundary = std::max(_lastAppliedEventSequence.value,
        _lastDeliveredEventSequence.value);
    auto establishesBoundary = [&](const WorldSnapshot& snapshot) {
        return _peerEvents.front().sequence.value > deliveredBoundary + 1
            && snapshot.lastIncludedEvent.value > _lastAppliedEventSequence.value
            && snapshot.lastIncludedEvent.value >= _peerEvents.front().sequence.value - 1;
    };
    if (std::any_of(_authoritativeStates.begin(), _authoritativeStates.end(), establishesBoundary)
        || std::any_of(_peerSnapshots.begin(), _peerSnapshots.end(), establishesBoundary)) {
        return std::nullopt;
    }

    GameEvent event = std::move(_peerEvents.front());
    _peerEvents.pop_front();
    _lastDeliveredEventSequence.value = std::max(_lastDeliveredEventSequence.value,
        event.sequence.value);
    return event;
}

bool NetworkLobby::confirmPeerEventApplied(EventSequence sequence)
{
    if (_mode != NetworkLaunchMode::Join
        || sequence.value == 0
        || _lastAppliedEventSequence.value == std::numeric_limits<std::uint64_t>::max()
        || sequence.value != _lastAppliedEventSequence.value + 1) {
        return false;
    }
    _lastAppliedEventSequence = sequence;
    if (_state != NetworkLobbyState::Ready) return true;
    std::vector<std::uint8_t> body;
    appendUInt32(body, _localPlayerId.value);
    appendUInt64(body, sequence.value);
    return sendRecoveryMessage(static_cast<std::uint8_t>(RecoveryMessageType::Applied), body);
}

bool NetworkLobby::confirmSnapshotApplied(EventSequence sequence)
{
    if (_mode != NetworkLaunchMode::Join
        || sequence.value == std::numeric_limits<std::uint64_t>::max()
        || sequence.value < _lastAppliedEventSequence.value
        || sequence.value > _latestReceivedCheckpoint.value) {
        return false;
    }
    _lastAppliedEventSequence = sequence;
    _nextExpectedEventSequence = std::max(_nextExpectedEventSequence, sequence.value + 1);
    _lastDeliveredEventSequence.value = std::max(_lastDeliveredEventSequence.value, sequence.value);
    _peerEvents.erase(std::remove_if(_peerEvents.begin(), _peerEvents.end(),
        [sequence](const GameEvent& event) { return event.sequence.value <= sequence.value; }),
        _peerEvents.end());
    if (_state != NetworkLobbyState::Ready) return true;
    std::vector<std::uint8_t> body;
    appendUInt32(body, _localPlayerId.value);
    appendUInt64(body, sequence.value);
    return sendRecoveryMessage(static_cast<std::uint8_t>(RecoveryMessageType::Applied), body);
}

EventReplay NetworkLobby::replayAfter(EventSequence lastApplied) const
{
    return _eventJournal.replayAfter(lastApplied);
}

bool NetworkLobby::requestRecovery(EventSequence lastApplied)
{
    if (_mode != NetworkLaunchMode::Join
        || _state != NetworkLobbyState::Ready
        || !_startRequested
        || !hasSendTransport()
        || lastApplied.value > _lastAppliedEventSequence.value
        || lastApplied.value == std::numeric_limits<std::uint64_t>::max()) {
        return false;
    }

    std::vector<std::uint8_t> body;
    appendUInt64(body, lastApplied.value);
    if (!sendRecoveryMessage(static_cast<std::uint8_t>(RecoveryMessageType::Request), body)) {
        return false;
    }
    _recovering = true;
    _nextExpectedEventSequence = lastApplied.value + 1;
    _latestReceivedCheckpoint = lastApplied;
    _lastDeliveredEventSequence = lastApplied;
    _peerEvents.clear();
    _authoritativeStates.clear();
    _peerSnapshots.clear();
    return true;
}

bool NetworkLobby::beginReconnectRecovery(EventSequence lastApplied)
{
    if (_mode != NetworkLaunchMode::Join
        || _state != NetworkLobbyState::Ready
        || !_startRequested
        || lastApplied.value > _lastAppliedEventSequence.value
        || lastApplied.value == std::numeric_limits<std::uint64_t>::max()) {
        return false;
    }
    _recovering = true;
    _nextExpectedEventSequence = lastApplied.value + 1;
    _latestReceivedCheckpoint = lastApplied;
    _lastDeliveredEventSequence = lastApplied;
    _peerEvents.clear();
    _authoritativeStates.clear();
    _peerSnapshots.clear();
    return true;
}

std::optional<EventSequence> NetworkLobby::takeRecoveryRequest()
{
    auto request = takePeerRecoveryRequest();
    return request.has_value() ? std::optional<EventSequence>(request->lastApplied) : std::nullopt;
}

std::optional<PeerRecoveryRequest> NetworkLobby::takePeerRecoveryRequest()
{
    while (!_recoveryRequests.empty()) {
        PeerRecoveryRequest request = _recoveryRequests.front();
        _recoveryRequests.pop_front();
        if (rosterHost() && !peerConnected(request.playerId)) continue;
        _lastRecoveryOrigin = request.playerId;
        return request;
    }
    return std::nullopt;
}

bool NetworkLobby::sendRecovery(EventSequence lastApplied, const WorldSnapshot& snapshot)
{
    if (rosterHost() && !isValid(_sendTarget))
        return sendRecovery(_lastRecoveryOrigin, lastApplied, snapshot);
    if (_mode != NetworkLaunchMode::Host
        || _state != NetworkLobbyState::Ready
        || !_startRequested
        || !hasSendTransport()) {
        return false;
    }

    EventReplay replay = _eventJournal.replayAfter(lastApplied);
    if (replay.status == EventReplayStatus::InvalidFutureSequence) {
        fail(NetworkLobbyError::ProtocolError);
        return false;
    }
    bool combatEffectsRequireSnapshot = replay.status == EventReplayStatus::Available
        && std::any_of(replay.events.begin(), replay.events.end(), [](const GameEvent& event) {
            return std::holds_alternative<EquipmentChangedEvent>(event.payload)
                || std::holds_alternative<AttackStartedEvent>(event.payload)
                || std::holds_alternative<CombatTurnStateChangedEvent>(event.payload)
                || std::holds_alternative<CombatActionResolvedEvent>(event.payload)
                || std::holds_alternative<PartyExperienceAwardedEvent>(event.payload);
        });
    bool completeStateRequired = rosterHost() && (snapshot.phase == SessionPhase::Ending
        || snapshot.story.active || (isValid(_sendTarget)
            && _rosterPeers[_sendTarget.value - 1].checkpointRequired));
    if (replay.status == EventReplayStatus::SnapshotRequired
        || combatEffectsRequireSnapshot || completeStateRequired) {
        if (snapshot.lastIncludedEvent != _eventJournal.latestSequence()) {
            return false;
        }
        std::vector<std::uint8_t> encodedSnapshot;
        if (encodeSnapshot(snapshot, encodedSnapshot) != SnapshotError::None) return false;
        if (!sendRecoveryMessage(static_cast<std::uint8_t>(RecoveryMessageType::Snapshot), encodedSnapshot)) {
            return false;
        }
        if (rosterHost()) notePublishedSnapshot(_sendTarget, snapshot);
        SnapshotDigestResult digest = computeSnapshotDigest(snapshot);
        if (digest) {
            _diagnostics.recordStateChecksum(ProtocolDiagnosticDirection::ChecksumSent,
                snapshot.lastIncludedEvent, digest.digest);
        }
    } else if (replay.status == EventReplayStatus::Available) {
        for (const GameEvent& event : replay.events) {
            ProtocolEnvelope envelope;
            envelope.sessionId = _sessionId;
            envelope.sequence = _nextSendSequence++;
            if (encodeGameEvent(event, envelope) != GameplayWireError::None) return false;
            if (rosterHost()) notePublishedEvent(_sendTarget, event.sequence);
            if (!sendGameplayEnvelope(std::move(envelope))) {
                return false;
            }
        }
    }

    std::vector<std::uint8_t> completeBody;
    appendUInt64(completeBody, _eventJournal.latestSequence().value);
    bool sent = sendRecoveryMessage(static_cast<std::uint8_t>(RecoveryMessageType::Complete), completeBody);
    if (sent && rosterHost() && isValid(_sendTarget))
        _rosterPeers[_sendTarget.value - 1].checkpointRequired = false;
    return sent;
}

bool NetworkLobby::sendRecovery(PlayerId playerId, EventSequence lastApplied, const WorldSnapshot& snapshot)
{
    if (!rosterHost()) return playerId == kGuestPlayerId && sendRecovery(lastApplied, snapshot);
    if (!peerConnected(playerId)) return false;
    PlayerId previousTarget = _sendTarget;
    _sendTarget = playerId;
    bool sent = sendRecovery(lastApplied, snapshot);
    _sendTarget = previousTarget;
    return sent;
}

std::optional<WorldSnapshot> NetworkLobby::takePeerSnapshot()
{
    if (_peerSnapshots.empty()) {
        return std::nullopt;
    }
    WorldSnapshot snapshot = std::move(_peerSnapshots.front());
    _peerSnapshots.pop_front();
    return snapshot;
}

bool NetworkLobby::sendAuthoritativeState(const WorldSnapshot& snapshot)
{
    if (_mode != NetworkLaunchMode::Host
        || _state != NetworkLobbyState::Ready
        || !_startRequested
        || !hasSendTransport()) {
        return false;
    }
    std::vector<std::uint8_t> payload;
    if (encodeSnapshot(snapshot, payload) != SnapshotError::None) {
        return false;
    }
    ProtocolEnvelope envelope;
    envelope.kind = MessageKind::Combat;
    envelope.sessionId = _sessionId;
    envelope.sequence = _nextSendSequence++;
    envelope.payload = std::move(payload);
    SnapshotDigestResult digest = computeSnapshotDigest(snapshot);
    if (digest) {
        _diagnostics.recordStateChecksum(ProtocolDiagnosticDirection::ChecksumSent,
            snapshot.lastIncludedEvent, digest.digest);
    }
    if (rosterHost()) {
        for (PlayerId peer : connectedPeerIds()) {
            if (sendToRosterPeer(peer, envelope)) notePublishedSnapshot(peer, snapshot);
        }
        return _state == NetworkLobbyState::Ready;
    }
    return sendGameplayEnvelope(std::move(envelope));
}

void NetworkLobby::notePublishedSnapshot(PlayerId playerId, const WorldSnapshot& snapshot)
{
    if (!rosterHost() || playerId.value < 2 || sheet(playerId) == nullptr) return;
    RosterPeer& peer = _rosterPeers[playerId.value - 1];
    if (!peer.initialCheckpointPublished) {
        peer.initialCheckpointPublished = true;
        peer.initialCheckpointBoundary = snapshot.lastIncludedEvent;
    }
    notePublishedEvent(playerId, snapshot.lastIncludedEvent);
    peer.publishedEndingRevision = snapshot.phase == SessionPhase::Ending ? snapshot.phaseRevision : 0;
    if (snapshot.story.active) peer.publishedStoryRevision = snapshot.story.revision;
}

void NetworkLobby::notePublishedEvent(PlayerId playerId, EventSequence sequence)
{
    if (!rosterHost() || playerId.value < 2 || sheet(playerId) == nullptr) return;
    EventSequence& published = _rosterPeers[playerId.value - 1].publishedApplicationBoundary;
    published.value = std::max(published.value, sequence.value);
}

std::optional<WorldSnapshot> NetworkLobby::takeAuthoritativeState()
{
    if (_authoritativeStates.empty()) {
        return std::nullopt;
    }
    WorldSnapshot snapshot = std::move(_authoritativeStates.front());
    _authoritativeStates.pop_front();
    return snapshot;
}

bool NetworkLobby::confirmStoryPresentationCompleted(std::uint64_t revision)
{
    if (_mode != NetworkLaunchMode::Join || _state != NetworkLobbyState::Ready
        || !_startRequested || !_localSheet.has_value() || _recovering || revision == 0) return false;
    std::vector<std::uint8_t> body;
    appendUInt32(body, _localSheet->playerId.value);
    appendUInt64(body, revision);
    return sendRecoveryMessage(static_cast<std::uint8_t>(RecoveryMessageType::StoryCompleted), body);
}

std::optional<StoryPresentationCompletion> NetworkLobby::takeStoryPresentationCompleted()
{
    if (_storyCompletions.empty()) return std::nullopt;
    auto revision = _storyCompletions.front();
    _storyCompletions.pop_front();
    return revision;
}

bool NetworkLobby::confirmSessionEndingApplied(std::uint32_t phaseRevision)
{
    if (_mode != NetworkLaunchMode::Join
        || _state != NetworkLobbyState::Ready
        || !_startRequested
        || phaseRevision == 0) {
        return false;
    }
    std::vector<std::uint8_t> body;
    appendUInt32(body, phaseRevision);
    return sendRecoveryMessage(
        static_cast<std::uint8_t>(RecoveryMessageType::EndingApplied), body);
}

std::uint32_t NetworkLobby::acknowledgedEndingPhaseRevision() const
{
    if (rosterHost()) {
        std::uint32_t minimum = std::numeric_limits<std::uint32_t>::max();
        // A disconnected reserved player still owes its terminal application
        // proof. The runtime bounds how long it waits for recovery.
        for (std::uint32_t id = 2; id <= kMaximumSessionPlayers; id++) {
            if (sheet(PlayerId { id }) != nullptr)
                minimum = std::min(minimum, acknowledgedEndingPhaseRevision(PlayerId { id }));
        }
        return minimum == std::numeric_limits<std::uint32_t>::max() ? 0 : minimum;
    }
    return _acknowledgedEndingPhaseRevision;
}

std::uint32_t NetworkLobby::acknowledgedEndingPhaseRevision(PlayerId playerId) const
{
    auto found = _endingAcknowledgements.find(playerId);
    return found == _endingAcknowledgements.end() ? 0 : found->second;
}

EventSequence NetworkLobby::latestAuthoritativeEvent() const
{
    return _eventJournal.latestSequence();
}

bool NetworkLobby::recoveryInProgress() const
{
    return _recovering;
}

void NetworkLobby::abortRecovery()
{
    // A failed Applied ACK can already have disconnected the stream. Preserve
    // its reconstructed cursor and reconnectable state instead of replacing
    // that transport failure with a fatal protocol error.
    if (_mode == NetworkLaunchMode::Join && _state == NetworkLobbyState::Ready) {
        _recovering = false;
        fail(NetworkLobbyError::ProtocolError);
    }
}

void NetworkLobby::abortSnapshotCapacity()
{
    if (_mode != NetworkLaunchMode::Host) return;
    if (_transport != nullptr) _transport->close();
    if (rosterHost()) {
        for (PlayerId peer : connectedPeerIds()) closeRosterPeer(peer, NetworkLobbyError::SnapshotCapacityExceeded);
    }
    _peerCommands.clear();
    _recoveryRequests.clear();
    _recovering = false;
    fail(NetworkLobbyError::SnapshotCapacityExceeded);
}

bool NetworkLobby::reattachTransport(std::unique_ptr<Transport> transport)
{
    if (rosterHost()) {
        PlayerId missing;
        for (std::uint32_t id = 2; id <= kMaximumSessionPlayers; id++) {
            if (sheet(PlayerId { id }) != nullptr && !peerConnected(PlayerId { id })) {
                if (isValid(missing)) return false;
                missing = PlayerId { id };
            }
        }
        return isValid(missing) && reattachPeerTransport(NetworkPeerStream { missing, std::move(transport) });
    }
    if (_state != NetworkLobbyState::Disconnected
        || transport == nullptr
        || !transport->isConnected()) {
        return false;
    }
    if (_transport != nullptr) {
        _transport->close();
    }
    _transport = std::move(transport);
    _terminalCheckpointReceived = false;
    _nextSendSequence = 2;
    _nextReceiveSequence = 2;
    _error = NetworkLobbyError::None;
    if (_mode == NetworkLaunchMode::Join) {
        _nextExpectedEventSequence = _lastAppliedEventSequence.value + 1;
        _latestReceivedCheckpoint = _lastAppliedEventSequence;
        _lastDeliveredEventSequence = _lastAppliedEventSequence;
    }
    _commandResults.clear();
    _recovering = false;
    _state = NetworkLobbyState::Ready;
    if (_mode == NetworkLaunchMode::Join) {
        for (const GameCommand& command : _pendingCommands) {
            ProtocolEnvelope envelope;
            envelope.sessionId = _sessionId;
            envelope.sequence = _nextSendSequence++;
            if (encodeGameCommand(command, envelope) != GameplayWireError::None
                || !sendGameplayEnvelope(std::move(envelope))) return false;
        }
    }
    return true;
}

bool NetworkLobby::reattachPeerTransport(NetworkPeerStream peer)
{
    if (!rosterHost()) return peer.playerId == kHostPlayerId && reattachTransport(std::move(peer.transport));
    if (_state != NetworkLobbyState::Ready || peer.playerId.value < 2
        || sheet(peer.playerId) == nullptr || peerConnected(peer.playerId)
        || peer.transport == nullptr || !peer.transport->isConnected()
        || peer.nextSendSequence < 2 || peer.nextReceiveSequence < 2
        || peer.nextSendSequence == std::numeric_limits<std::uint64_t>::max()
        || peer.nextReceiveSequence == std::numeric_limits<std::uint64_t>::max()) return false;
    RosterPeer& slot = _rosterPeers[peer.playerId.value - 1];
    if (slot.streamGeneration == std::numeric_limits<std::uint64_t>::max()) return false;
    ++slot.streamGeneration;
    slot.transport = std::move(peer.transport);
    slot.nextSend = peer.nextSendSequence;
    slot.nextReceive = peer.nextReceiveSequence;
    slot.error = NetworkLobbyError::None;
    slot.checkpointRequired = true;
    slot.initialCheckpointPublished = false;
    slot.initialCheckpointApplied = false;
    slot.initialCheckpointBoundary = {};
    slot.publishedApplicationBoundary = acknowledgedEvent(peer.playerId);
    // Presentation metadata is outside the event journal. The replacement
    // stream must receive its recovery checkpoint before confirming it.
    slot.publishedEndingRevision = 0;
    slot.publishedStoryRevision = 0;
    return true;
}

bool NetworkLobby::queueRecovery(EventSequence lastApplied)
{
    return queueRecovery(kGuestPlayerId, lastApplied);
}

bool NetworkLobby::queueRecovery(PlayerId playerId, EventSequence lastApplied)
{
    if (_mode != NetworkLaunchMode::Host
        || _state != NetworkLobbyState::Ready
        || _eventJournal.replayAfter(lastApplied).status == EventReplayStatus::InvalidFutureSequence) {
        return false;
    }
    if (rosterHost() && !peerConnected(playerId)) return false;
    if (rosterHost()) {
        for (auto& request : _recoveryRequests) {
            if (request.playerId == playerId) {
                request.lastApplied.value = std::min(request.lastApplied.value, lastApplied.value);
                return true;
            }
        }
    }
    _recoveryRequests.push_back({ playerId, lastApplied });
    return true;
}

EventSequence NetworkLobby::lastAppliedEvent() const
{
    if (_mode != NetworkLaunchMode::Join) {
        return {};
    }
    return _lastAppliedEventSequence;
}

EventSequence NetworkLobby::acknowledgedEvent(PlayerId playerId) const
{
    auto found = _acknowledgedEvents.find(playerId);
    return found != _acknowledgedEvents.end() ? found->second : EventSequence {};
}

bool NetworkLobby::terminalCheckpointReceived() const { return _terminalCheckpointReceived; }

bool NetworkLobby::peerInitialCheckpointApplied(PlayerId playerId) const
{
    return rosterHost() && peerConnected(playerId)
        && _rosterPeers[playerId.value - 1].initialCheckpointApplied;
}

std::size_t NetworkLobby::queuedPeerEventCount() const { return _peerEvents.size(); }
std::size_t NetworkLobby::queuedAuthoritativeStateCount() const { return _authoritativeStates.size(); }
std::size_t NetworkLobby::queuedRecoverySnapshotCount() const { return _peerSnapshots.size(); }

CharacterLobbyError NetworkLobby::submitLocalSheet(const CharacterCreationSheet& sheet)
{
    CharacterLobbyError error = validateCharacterSheet(sheet);
    PlayerId expectedPlayer = _localPlayerId;
    if (_state != NetworkLobbyState::Waiting) {
        error = CharacterLobbyError::WrongPhase;
    } else if (sheet.playerId != expectedPlayer) {
        error = CharacterLobbyError::InvalidPlayerId;
    }
    if (error != CharacterLobbyError::None) {
        _sheetError = error;
        return error;
    }
    if (_localSheet.has_value()) {
        if (*_localSheet == sheet) {
            return CharacterLobbyError::None;
        }
        _sheetError = CharacterLobbyError::WrongPhase;
        return _sheetError;
    }

    std::vector<std::uint8_t> body;
    error = encodeCharacterSheet(sheet, body);
    if (error != CharacterLobbyError::None) {
        _sheetError = error;
        return error;
    }
    if (!sendMessage(MessageType::CharacterSheet, body)) {
        return CharacterLobbyError::SessionInactive;
    }

    _localSheet = sheet;
    tryReadyHost();
    return CharacterLobbyError::None;
}

bool NetworkLobby::sendChatMessage(const std::string& text)
{
    if ((_state != NetworkLobbyState::Waiting && _state != NetworkLobbyState::Ready)
        || !hasSendTransport()
        || !isValidChatText(text)) {
        return false;
    }

    PlayerId playerId = _localPlayerId;
    std::vector<std::uint8_t> body;
    body.reserve(kChatHeaderSize + text.size());
    appendUInt32(body, playerId.value);
    appendUInt16(body, static_cast<std::uint16_t>(text.size()));
    body.insert(body.end(), text.begin(), text.end());
    return sendMessage(MessageType::Chat, body);
}

std::optional<LobbyChatMessage> NetworkLobby::takeChatMessage()
{
    if (_chatMessages.empty()) {
        return std::nullopt;
    }
    LobbyChatMessage message = std::move(_chatMessages.front());
    _chatMessages.pop_front();
    return message;
}

bool NetworkLobby::requestStart()
{
    if (_mode != NetworkLaunchMode::Host || _state != NetworkLobbyState::Ready) {
        return false;
    }
    if (_startRequested) {
        return true;
    }
    if (!sendMessage(MessageType::Start)) {
        return false;
    }

    _startRequested = true;
    return true;
}

void NetworkLobby::poll()
{
    if (rosterHost()) {
        pollRosterPeers();
        return;
    }
    if (_transport == nullptr) {
        return;
    }
    if (_state == NetworkLobbyState::Rejected) {
        _transport->poll();
        return;
    }
    if (_state != NetworkLobbyState::Waiting && _state != NetworkLobbyState::Ready) {
        return;
    }

    for (int packetCount = 0; packetCount < 16; packetCount++) {
        std::optional<Packet> packet = _transport->receive();
        if (!packet.has_value()) {
            if (!_transport->isConnected()) {
                if (_state == NetworkLobbyState::Ready && _startRequested) {
                    markDisconnected();
                } else {
                    fail(NetworkLobbyError::Disconnected);
                }
            }
            return;
        }
        handlePacket(*packet);
        if (_state != NetworkLobbyState::Waiting && _state != NetworkLobbyState::Ready) {
            return;
        }
    }
}

void NetworkLobby::pollRosterPeers()
{
    if (_state != NetworkLobbyState::Ready) return;
    for (std::size_t index = 1; index < _rosterPeers.size(); index++) {
        RosterPeer& peer = _rosterPeers[index];
        if (peer.transport == nullptr) continue;
        PlayerId playerId { static_cast<std::uint32_t>(index + 1) };
        for (int packetCount = 0; packetCount < 16; packetCount++) {
            auto packet = peer.transport->receive();
            if (!packet.has_value()) {
                if (!peer.transport->isConnected()) closeRosterPeer(playerId, NetworkLobbyError::Disconnected);
                break;
            }
            _incomingPlayer = playerId;
            _nextReceiveSequence = peer.nextReceive;
            handlePacket(*packet);
            peer.nextReceive = _nextReceiveSequence;
            _incomingPlayer = {};
            if (peer.transport == nullptr || _state != NetworkLobbyState::Ready) break;
        }
        if (_state != NetworkLobbyState::Ready) return;
    }
}

bool NetworkLobby::disconnectForReconnect()
{
    if (rosterHost()) return false;
    if (_state != NetworkLobbyState::Ready || !_startRequested || !hasSendTransport()) {
        return false;
    }
    markDisconnected();
    return true;
}

void NetworkLobby::stop()
{
    if (_transport != nullptr) {
        _transport->close();
        _transport.reset();
    }
    for (RosterPeer& peer : _rosterPeers) {
        if (peer.transport != nullptr) peer.transport->close();
        peer = {};
    }
    _roster = false;
    _localPlayerId = {};
    _incomingPlayer = {};
    _sendTarget = {};
    _rosterSheets = {};
    _playerActors = {};
    _startRequested = false;
    _pendingCommands.clear();
    _recoveryRequests.clear();
    _peerCommands.clear();
    _commandResults.clear();
    _peerEvents.clear();
    _chatMessages.clear();
    _peerSnapshots.clear();
    _authoritativeStates.clear();
    _latestReceivedCheckpoint = {};
    _terminalCheckpointReceived = false;
    _lastDeliveredEventSequence = {};
    _recovering = false;
    _eventJournal.clear();
    _state = NetworkLobbyState::Stopped;
}

NetworkLobbyState NetworkLobby::state() const
{
    return _state;
}

NetworkLobbyError NetworkLobby::error() const
{
    return _error;
}

CharacterLobbyError NetworkLobby::sheetError() const
{
    return _sheetError;
}

const CharacterCreationSheet* NetworkLobby::localSheet() const
{
    return _localSheet.has_value() ? &*_localSheet : nullptr;
}

const CharacterCreationSheet* NetworkLobby::peerSheet() const
{
    return _peerSheet.has_value() ? &*_peerSheet : nullptr;
}

bool NetworkLobby::startRequested() const
{
    return _startRequested;
}

CommandSequence NetworkLobby::nextLocalCommandSequence() const
{
    return CommandSequence { _nextLocalCommandSequence };
}

std::uint64_t NetworkLobby::nextSendSequence() const
{
    return _nextSendSequence;
}

std::uint64_t NetworkLobby::nextSendSequence(PlayerId playerId) const
{
    return rosterHost() && playerId.value >= 2 && sheet(playerId) != nullptr
        ? _rosterPeers[playerId.value - 1].nextSend : _nextSendSequence;
}

std::uint64_t NetworkLobby::nextReceiveSequence() const
{
    return _nextReceiveSequence;
}

std::uint64_t NetworkLobby::nextReceiveSequence(PlayerId playerId) const
{
    return rosterHost() && playerId.value >= 2 && sheet(playerId) != nullptr
        ? _rosterPeers[playerId.value - 1].nextReceive : _nextReceiveSequence;
}

const ProtocolDiagnostics& NetworkLobby::diagnostics() const
{
    return _diagnostics;
}

std::unique_ptr<Transport> NetworkLobby::takeTransport()
{
    if (_state != NetworkLobbyState::Ready) {
        return nullptr;
    }
    return std::move(_transport);
}

std::optional<NetworkPeerStream> NetworkLobby::takePeerStream(PlayerId playerId)
{
    if (_state != NetworkLobbyState::Ready || !peerConnected(playerId)) return std::nullopt;
    if (rosterHost()) {
        RosterPeer& peer = _rosterPeers[playerId.value - 1];
        return NetworkPeerStream { playerId, std::move(peer.transport), peer.nextSend, peer.nextReceive };
    }
    return NetworkPeerStream { playerId, std::move(_transport), _nextSendSequence, _nextReceiveSequence };
}

bool NetworkLobby::sendMessage(MessageType type, const std::vector<std::uint8_t>& body)
{
    ProtocolEnvelope envelope;
    envelope.kind = MessageKind::Lobby;
    envelope.sessionId = _sessionId;
    envelope.sequence = _nextSendSequence++;
    appendUInt16(envelope.payload, kNetworkLobbyVersion);
    envelope.payload.push_back(static_cast<std::uint8_t>(type));
    envelope.payload.push_back(0);
    envelope.payload.insert(envelope.payload.end(), body.begin(), body.end());

    if (_roster) return sendGameplayEnvelope(std::move(envelope));

    Packet packet;
    if (encodeEnvelope(envelope, packet) != ProtocolError::None) {
        fail(NetworkLobbyError::EncodeFailed);
        return false;
    }
    if (_transport == nullptr || _transport->send(std::move(packet)) != TransportSendResult::Sent) {
        fail(NetworkLobbyError::SendFailed);
        return false;
    }
    _diagnostics.recordEnvelope(ProtocolDiagnosticDirection::Sent, envelope);
    return true;
}

bool NetworkLobby::sendRecoveryMessage(std::uint8_t type, const std::vector<std::uint8_t>& body)
{
    ProtocolEnvelope envelope;
    envelope.kind = MessageKind::Snapshot;
    envelope.sessionId = _sessionId;
    envelope.sequence = _nextSendSequence++;
    appendUInt16(envelope.payload, kRecoveryWireVersion);
    envelope.payload.push_back(type);
    envelope.payload.push_back(0);
    envelope.payload.insert(envelope.payload.end(), body.begin(), body.end());
    return sendGameplayEnvelope(std::move(envelope));
}

void NetworkLobby::handlePacket(const Packet& packet)
{
    ProtocolDecodeResult decoded = decodeEnvelope(packet);
    if (!decoded) {
        _diagnostics.recordRejected(decoded.error, packet.size());
        fail(NetworkLobbyError::ProtocolError);
        return;
    }
    if (decoded.envelope.sessionId != _sessionId
        || decoded.envelope.sequence != _nextReceiveSequence) {
        _diagnostics.recordRejected(ProtocolError::None, packet.size());
        fail(NetworkLobbyError::ProtocolError);
        return;
    }
    _diagnostics.recordEnvelope(ProtocolDiagnosticDirection::Received, decoded.envelope);
    _nextReceiveSequence++;

    if (decoded.envelope.kind == MessageKind::Snapshot) {
        if (_state != NetworkLobbyState::Ready
            || !_startRequested
            || decoded.envelope.payload.size() < kRecoveryHeaderSize
            || readUInt16(decoded.envelope.payload, 0) != kRecoveryWireVersion
            || decoded.envelope.payload[3] != 0) {
            fail(NetworkLobbyError::ProtocolError);
            return;
        }

        RecoveryMessageType type = static_cast<RecoveryMessageType>(decoded.envelope.payload[2]);
        std::vector<std::uint8_t> body(
            decoded.envelope.payload.begin() + kRecoveryHeaderSize,
            decoded.envelope.payload.end());
        if (type == RecoveryMessageType::Request) {
            if (_mode != NetworkLaunchMode::Host || body.size() != sizeof(std::uint64_t)) {
                fail(NetworkLobbyError::UnexpectedMessage);
                return;
            }
            EventSequence lastApplied { readUInt64(body, 0) };
            if (rosterHost() && !queueRecovery(incomingPlayerId(), lastApplied)) {
                fail(NetworkLobbyError::ProtocolError);
            } else if (!rosterHost()) {
                _recoveryRequests.push_back({ kGuestPlayerId, lastApplied });
            }
            return;
        }
        if (type == RecoveryMessageType::Applied) {
            if (_mode != NetworkLaunchMode::Host || body.size() != 12
                || readUInt32(body, 0) != incomingPlayerId().value) {
                fail(NetworkLobbyError::UnexpectedMessage);
                return;
            }
            EventSequence applied { readUInt64(body, 4) };
            PlayerId sender = incomingPlayerId();
            EventSequence previous = acknowledgedEvent(sender);
            if (applied.value > _eventJournal.latestSequence().value
                || (rosterHost() && applied.value > _rosterPeers[sender.value - 1].publishedApplicationBoundary.value)
                || applied.value < previous.value) {
                fail(NetworkLobbyError::ProtocolError);
                return;
            }
            _acknowledgedEvents[sender] = applied;
            if (rosterHost()) {
                auto& peer = _rosterPeers[sender.value - 1];
                if (peer.initialCheckpointPublished && applied.value >= peer.initialCheckpointBoundary.value)
                    peer.initialCheckpointApplied = true;
            }
            return;
        }
        if (type == RecoveryMessageType::StoryCompleted) {
            if (_mode != NetworkLaunchMode::Host || body.size() != 12 || sheet(incomingPlayerId()) == nullptr
                || readUInt32(body, 0) != incomingPlayerId().value || readUInt64(body, 4) == 0
                || (!_roster && _storyCompletions.size() >= kMaxSnapshotActors)) {
                fail(NetworkLobbyError::UnexpectedMessage);
                return;
            }
            PlayerId sender = incomingPlayerId();
            std::uint64_t revision = readUInt64(body, 4);
            if (rosterHost()) {
                RosterPeer& peer = _rosterPeers[sender.value - 1];
                // Old duplicates can remain queued when the host advances to
                // the next presentation after every player's first completion.
                if (revision == peer.acknowledgedStoryRevision) return;
                if (revision != peer.publishedStoryRevision) {
                    fail(NetworkLobbyError::ProtocolError);
                    return;
                }
                if (std::count_if(_storyCompletions.begin(), _storyCompletions.end(),
                        [sender](const auto& completed) { return completed.playerId == sender; })
                        >= static_cast<std::ptrdiff_t>(kMaxQueuedStoryCompletionsPerPeer)) {
                    fail(NetworkLobbyError::UnexpectedMessage);
                    return;
                }
                peer.acknowledgedStoryRevision = revision;
            }
            _storyCompletions.push_back({ sender, revision });
            return;
        }
        if (type == RecoveryMessageType::EndingApplied) {
            if (_mode != NetworkLaunchMode::Host || body.size() != sizeof(std::uint32_t)) {
                fail(NetworkLobbyError::UnexpectedMessage);
                return;
            }
            std::uint32_t phaseRevision = readUInt32(body, 0);
            if (phaseRevision == 0
                || (rosterHost() && phaseRevision != _rosterPeers[incomingPlayerId().value - 1].publishedEndingRevision)
                || phaseRevision < (_roster ? acknowledgedEndingPhaseRevision(incomingPlayerId())
                                           : _acknowledgedEndingPhaseRevision)) {
                fail(NetworkLobbyError::ProtocolError);
                return;
            }
            _acknowledgedEndingPhaseRevision = phaseRevision;
            _endingAcknowledgements[incomingPlayerId()] = phaseRevision;
            return;
        }
        if (type == RecoveryMessageType::Snapshot) {
            if (_mode != NetworkLaunchMode::Join || !_recovering) {
                fail(NetworkLobbyError::UnexpectedMessage);
                return;
            }
            SnapshotDecodeResult snapshot = decodeSnapshot(body);
            if (!snapshot) {
                fail(NetworkLobbyError::ProtocolError);
                return;
            }
            if (snapshot.snapshot.lastIncludedEvent.value == std::numeric_limits<std::uint64_t>::max()) {
                fail(NetworkLobbyError::ProtocolError);
                return;
            }
            if (snapshot.snapshot.phase == SessionPhase::Ending) _terminalCheckpointReceived = true;
            _nextExpectedEventSequence = snapshot.snapshot.lastIncludedEvent.value + 1;
            _latestReceivedCheckpoint = snapshot.snapshot.lastIncludedEvent;
            SnapshotDigestResult digest = computeSnapshotDigest(snapshot.snapshot);
            if (digest) {
                _diagnostics.recordStateChecksum(ProtocolDiagnosticDirection::ChecksumReceived,
                    snapshot.snapshot.lastIncludedEvent, digest.digest);
            }
            _peerSnapshots.push_back(std::move(snapshot.snapshot));
            return;
        }
        if (type == RecoveryMessageType::Complete) {
            if (_mode != NetworkLaunchMode::Join || !_recovering || body.size() != sizeof(std::uint64_t)) {
                fail(NetworkLobbyError::UnexpectedMessage);
                return;
            }
            EventSequence latest { readUInt64(body, 0) };
            if (_nextExpectedEventSequence == 0
                || latest.value == std::numeric_limits<std::uint64_t>::max()
                || latest.value + 1 != _nextExpectedEventSequence) {
                fail(NetworkLobbyError::ProtocolError);
                return;
            }
            _recovering = false;
            return;
        }
        fail(NetworkLobbyError::UnexpectedMessage);
        return;
    }

    if (decoded.envelope.kind == MessageKind::Combat) {
        SnapshotDecodeResult state = decodeSnapshot(decoded.envelope.payload);
        if (_mode != NetworkLaunchMode::Join
            || _state != NetworkLobbyState::Ready
            || !_startRequested
            || !state) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        if (state.snapshot.lastIncludedEvent.value == std::numeric_limits<std::uint64_t>::max()) {
            fail(NetworkLobbyError::ProtocolError);
            return;
        }
        if (state.snapshot.phase == SessionPhase::Ending) _terminalCheckpointReceived = true;
        // Receiving a complete state establishes the covered receive boundary,
        // but application and its acknowledgement still belong to the engine.
        _latestReceivedCheckpoint.value = std::max(_latestReceivedCheckpoint.value,
            state.snapshot.lastIncludedEvent.value);
        _nextExpectedEventSequence = std::max(_nextExpectedEventSequence,
            state.snapshot.lastIncludedEvent.value + 1);
        if (_authoritativeStates.size() >= 2) {
            _authoritativeStates.pop_front();
        }
        SnapshotDigestResult digest = computeSnapshotDigest(state.snapshot);
        if (digest) {
            _diagnostics.recordStateChecksum(ProtocolDiagnosticDirection::ChecksumReceived,
                state.snapshot.lastIncludedEvent, digest.digest);
        }
        _authoritativeStates.push_back(std::move(state.snapshot));
        return;
    }

    if (decoded.envelope.kind == MessageKind::Command) {
        GameCommandDecodeResult command = decodeGameCommand(decoded.envelope);
        if (_mode != NetworkLaunchMode::Host
            || _state != NetworkLobbyState::Ready
            || !_startRequested
            || !command
            || command.command.playerId != incomingPlayerId()
            || command.command.actorId != playerActorId(incomingPlayerId())) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        if (rosterHost() && std::count_if(_peerCommands.begin(), _peerCommands.end(),
                [&](const GameCommand& queued) { return queued.playerId == incomingPlayerId(); })
                >= static_cast<std::ptrdiff_t>(kMaxPendingGameplayCommands)) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        _peerCommands.push_back(std::move(command.command));
        return;
    }

    if (decoded.envelope.kind == MessageKind::CommandResult) {
        CommandResultDecodeResult result = decodeCommandResult(decoded.envelope);
        if (_mode != NetworkLaunchMode::Join
            || _state != NetworkLobbyState::Ready
            || !_startRequested
            || !result
            || _pendingCommands.empty()
            || result.result.commandSequence != _pendingCommands.front().sequence) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        _pendingCommands.pop_front();
        _commandResults.push_back(result.result);
        return;
    }

    if (decoded.envelope.kind == MessageKind::Event) {
        GameEventDecodeResult event = decodeGameEvent(decoded.envelope);
        EntityId actorId = event ? eventActorId(event.event.payload) : EntityId {};
        if (_mode != NetworkLaunchMode::Join
            || _state != NetworkLobbyState::Ready
            || !_startRequested
            || !event
            || !isSupportedLiveEvent(event.event.payload)
            || !isValid(actorId)
            || (_roster
                    ? std::find(_playerActors.begin(), _playerActors.end(), actorId) == _playerActors.end()
                    : (actorId != EntityId { kHostPlayerId.value } && actorId != EntityId { kGuestPlayerId.value }))) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        if (event.event.sequence.value <= _latestReceivedCheckpoint.value) {
            return;
        }
        if (event.event.sequence.value != _nextExpectedEventSequence) {
            if (!_recovering
                && event.event.sequence.value > _nextExpectedEventSequence
                && _nextExpectedEventSequence > 0
                && requestRecovery(_lastAppliedEventSequence)) {
                return;
            }
            if (!_recovering) {
                fail(NetworkLobbyError::UnexpectedMessage);
            }
            return;
        }
        _nextExpectedEventSequence++;
        _peerEvents.push_back(std::move(event.event));
        return;
    }

    bool queuedRosterChat = rosterHost() && decoded.envelope.kind == MessageKind::Lobby
        && decoded.envelope.payload.size() >= kLobbyHeaderSize
        && readUInt16(decoded.envelope.payload, 0) == kRosterNetworkLobbyVersion
        && decoded.envelope.payload[2] == static_cast<std::uint8_t>(MessageType::Chat)
        && decoded.envelope.payload[3] == std::count_if(_rosterSheets.begin(), _rosterSheets.end(),
            [](const auto& sheet) { return sheet.has_value(); });
    if (decoded.envelope.kind != MessageKind::Lobby
        || decoded.envelope.payload.size() < kLobbyHeaderSize
        || (!queuedRosterChat && (readUInt16(decoded.envelope.payload, 0) != kNetworkLobbyVersion
            || decoded.envelope.payload[3] != 0))) {
        fail(NetworkLobbyError::ProtocolError);
        return;
    }

    MessageType type = static_cast<MessageType>(decoded.envelope.payload[2]);
    std::vector<std::uint8_t> body(decoded.envelope.payload.begin() + kLobbyHeaderSize, decoded.envelope.payload.end());
    if (_roster && type != MessageType::Chat) {
        fail(NetworkLobbyError::UnexpectedMessage);
        return;
    }
    switch (type) {
    case MessageType::CharacterSheet:
        handleCharacterSheet(body);
        return;
    case MessageType::Ready:
        if (_mode != NetworkLaunchMode::Join || !body.empty() || !_localSheet.has_value() || !_peerSheet.has_value()) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        _state = NetworkLobbyState::Ready;
        return;
    case MessageType::Rejected:
        if (body.size() != 2) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        _sheetError = static_cast<CharacterLobbyError>(readUInt16(body, 0));
        if (!isKnownCharacterLobbyError(_sheetError)) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        _error = NetworkLobbyError::PeerSheetRejected;
        _state = NetworkLobbyState::Rejected;
        return;
    case MessageType::Start:
        if (_mode != NetworkLaunchMode::Join
            || _state != NetworkLobbyState::Ready
            || !body.empty()
            || !_localSheet.has_value()
            || !_peerSheet.has_value()) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        _startRequested = true;
        return;
    case MessageType::Chat: {
        if (body.size() < kChatHeaderSize) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        PlayerId sender { readUInt32(body, 0) };
        PlayerId expectedSender = incomingPlayerId();
        std::size_t textLength = readUInt16(body, 4);
        if ((_roster && _mode == NetworkLaunchMode::Join ? sheet(sender) == nullptr : sender != expectedSender)
            || body.size() != kChatHeaderSize + textLength) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        std::string text(body.begin() + kChatHeaderSize, body.end());
        if (!isValidChatText(text)) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        if (_chatMessages.size() == kMaxQueuedChatMessages) {
            _chatMessages.pop_front();
        }
        _chatMessages.push_back(LobbyChatMessage { sender, std::move(text) });
        if (rosterHost()) sendMessage(MessageType::Chat, body);
        return;
    }
    }
    fail(NetworkLobbyError::UnexpectedMessage);
}

void NetworkLobby::handleCharacterSheet(const std::vector<std::uint8_t>& body)
{
    CharacterSheetDecodeResult decoded = decodeCharacterSheet(body);
    PlayerId expectedPlayer = _mode == NetworkLaunchMode::Host ? kGuestPlayerId : kHostPlayerId;
    CharacterLobbyError error = decoded.error;
    if (decoded && decoded.sheet.playerId != expectedPlayer) {
        error = CharacterLobbyError::InvalidPlayerId;
    }
    if (error != CharacterLobbyError::None) {
        reject(error);
        return;
    }
    if (_peerSheet.has_value()) {
        if (*_peerSheet == decoded.sheet) {
            return;
        }
        reject(CharacterLobbyError::WrongPhase);
        return;
    }

    _peerSheet = decoded.sheet;
    tryReadyHost();
}

void NetworkLobby::tryReadyHost()
{
    if (_mode != NetworkLaunchMode::Host
        || _state != NetworkLobbyState::Waiting
        || !_localSheet.has_value()
        || !_peerSheet.has_value()) {
        return;
    }
    if (sendMessage(MessageType::Ready)) {
        _state = NetworkLobbyState::Ready;
    }
}

void NetworkLobby::reject(CharacterLobbyError error)
{
    _sheetError = error;
    std::vector<std::uint8_t> body;
    appendUInt16(body, static_cast<std::uint16_t>(error));
    if (sendMessage(MessageType::Rejected, body)) {
        _error = NetworkLobbyError::PeerSheetRejected;
        _state = NetworkLobbyState::Rejected;
    }
}

void NetworkLobby::markDisconnected()
{
    if (_transport != nullptr) {
        _transport->close();
        _transport.reset();
    }
    _recoveryRequests.clear();
    _peerCommands.clear();
    _commandResults.clear();
    _peerEvents.clear();
    _peerSnapshots.clear();
    _authoritativeStates.clear();
    _latestReceivedCheckpoint = _lastAppliedEventSequence;
    _lastDeliveredEventSequence = _lastAppliedEventSequence;
    _recovering = false;
    _error = NetworkLobbyError::Disconnected;
    _state = NetworkLobbyState::Disconnected;
}

void NetworkLobby::fail(NetworkLobbyError error)
{
    if (rosterHost() && isValid(_incomingPlayer)) {
        closeRosterPeer(_incomingPlayer, error);
        return;
    }
    _error = error;
    _state = NetworkLobbyState::Failed;
}

const char* networkLobbyErrorMessage(NetworkLobbyError error)
{
    switch (error) {
    case NetworkLobbyError::None:
        return "no error";
    case NetworkLobbyError::SnapshotCapacityExceeded:
        return "world checkpoint exceeds supported capacity; load the last successful save";
    case NetworkLobbyError::InvalidStart:
        return "the network lobby could not start";
    case NetworkLobbyError::EncodeFailed:
        return "the lobby message could not be encoded";
    case NetworkLobbyError::SendFailed:
        return "the lobby message could not be sent";
    case NetworkLobbyError::ProtocolError:
        return "the lobby received an invalid packet";
    case NetworkLobbyError::UnexpectedMessage:
        return "the lobby received an unexpected message";
    case NetworkLobbyError::PeerSheetRejected:
        return "a character sheet was rejected";
    case NetworkLobbyError::Disconnected:
        return "the multiplayer peer disconnected";
    }
    return "unknown lobby error";
}

const char* characterLobbyErrorMessage(CharacterLobbyError error)
{
    switch (error) {
    case CharacterLobbyError::None:
        return "no error";
    case CharacterLobbyError::SessionInactive:
        return "the multiplayer session is not active";
    case CharacterLobbyError::WrongPhase:
        return "the lobby is no longer accepting characters";
    case CharacterLobbyError::UnsupportedVersion:
        return "the character format version is unsupported";
    case CharacterLobbyError::InvalidPlayerId:
        return "the character belongs to the wrong player";
    case CharacterLobbyError::PlayerMissing:
        return "the character player is missing";
    case CharacterLobbyError::EmptyName:
        return "the character needs a name";
    case CharacterLobbyError::NameTooLong:
        return "the character name is too long";
    case CharacterLobbyError::InvalidName:
        return "the character name contains invalid text";
    case CharacterLobbyError::PrimaryStatOutOfRange:
        return "a SPECIAL stat is out of range";
    case CharacterLobbyError::InvalidPrimaryStatTotal:
        return "the SPECIAL total must be 40";
    case CharacterLobbyError::AgeOutOfRange:
        return "the character age is out of range";
    case CharacterLobbyError::InvalidGender:
        return "the character gender is invalid";
    case CharacterLobbyError::InvalidTaggedSkill:
        return "a tagged skill is invalid";
    case CharacterLobbyError::DuplicateTaggedSkill:
        return "tagged skills must be distinct";
    case CharacterLobbyError::InvalidTrait:
        return "a trait is invalid";
    case CharacterLobbyError::DuplicateTrait:
        return "traits must be distinct";
    case CharacterLobbyError::NonCanonicalTraits:
        return "the trait slots are malformed";
    case CharacterLobbyError::PacketTooShort:
        return "the character packet is too short";
    case CharacterLobbyError::TruncatedPacket:
        return "the character packet is truncated";
    case CharacterLobbyError::TrailingData:
        return "the character packet has trailing data";
    }
    return "unknown character error";
}

} // namespace multiplayer
} // namespace fallout

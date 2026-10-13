#include "multiplayer/local_session.h"

#include "multiplayer/local_player_context.h"

namespace fallout {
namespace multiplayer {

LocalSession::~LocalSession()
{
    stop();
}

LocalSessionError LocalSession::start(Object* hostActor, Object* guestActor)
{
    return start({ { kHostPlayerId, hostActor }, { kGuestPlayerId, guestActor } });
}

LocalSessionError LocalSession::start(const std::vector<std::pair<PlayerId, Object*>>& actors)
{
    if (_active) return LocalSessionError::AlreadyActive;
    if (actors.size() < 2 || actors.size() > kMaximumSessionPlayers) {
        return LocalSessionError::InvalidPlayer;
    }
    std::vector<PlayerId> roster;
    for (std::size_t index = 0; index < actors.size(); ++index) {
        const auto& entry = actors[index];
        if (entry.first.value != index + 1) return LocalSessionError::InvalidPlayer;
        if (entry.second == nullptr) return LocalSessionError::NullActor;
        for (std::size_t previous = 0; previous < index; ++previous) {
            if (actors[previous].second == entry.second) return LocalSessionError::SameActor;
        }
        roster.push_back(entry.first);
    }

    _players.clear();
    _entities.clear();
    _characterLobby.reset();
    if (!_characterLobby.setPlayers(roster)) return LocalSessionError::InvalidPlayer;
    _restoredPlayersReady = false;
    for (const auto& entry : actors) {
        EntityRegistrationResult registered = _entities.registerObject(entry.second, entry.first);
        PlayerCharacterState state;
        state.id = entry.first;
        state.actorId = registered.entityId;
        state.ownership = PlayerOwnership::LocalControl;
        state.connection = ConnectionState::Local;
        if (!registered || _players.registerPlayer(state, _entities) != PlayerStateError::None) {
            _players.clear();
            _entities.clear();
            return LocalSessionError::RegistryFailure;
        }
    }
    _transports.clear();
    for (std::size_t index = 1; index < actors.size(); ++index) {
        _transports.emplace(actors[index].first.value, createLoopbackTransportPair());
    }
    _phase = SessionPhase::Lobby;
    _phaseRevision = 1;
    _active = true;
    return LocalSessionError::None;
}

void LocalSession::stop()
{
    clearLocalPlayerIfBoundTo(*this);

    for (auto& entry : _transports) {
        if (entry.second.first != nullptr) entry.second.first->close();
        if (entry.second.second != nullptr) entry.second.second->close();
    }
    _transports.clear();
    _players.clear();
    _characterLobby.reset();
    _restoredPlayersReady = false;
    _entities.clear();
    _phase = SessionPhase::Lobby;
    _phaseRevision = 0;
    _active = false;
}

bool LocalSession::isActive() const
{
    return _active;
}

SessionPhase LocalSession::phase() const
{
    return _phase;
}

std::uint32_t LocalSession::phaseRevision() const
{
    return _phaseRevision;
}

LocalSessionError LocalSession::transitionTo(SessionPhase phase)
{
    if (!_active) {
        return LocalSessionError::NotActive;
    }

    if (phase == _phase) {
        return LocalSessionError::None;
    }

    if (_phase == SessionPhase::Lobby
        && phase == SessionPhase::Loading
        && !_characterLobby.allPlayersReady()
        && !_restoredPlayersReady) {
        return LocalSessionError::LobbyNotReady;
    }

    if (!isTransitionAllowed(_phase, phase)) {
        return LocalSessionError::InvalidTransition;
    }

    _phase = phase;
    _phaseRevision++;
    return LocalSessionError::None;
}

LocalSessionError LocalSession::applyAuthoritativePhase(SessionPhase phase, std::uint32_t revision)
{
    if (!_active) {
        return LocalSessionError::NotActive;
    }
    if (phase < SessionPhase::Lobby || phase > SessionPhase::Ending || revision == 0) {
        return LocalSessionError::InvalidTransition;
    }
    if (revision < _phaseRevision
        || (revision == _phaseRevision && phase != _phase)) {
        return LocalSessionError::InvalidTransition;
    }
    _phase = phase;
    _phaseRevision = revision;
    return LocalSessionError::None;
}

CharacterLobbyError LocalSession::submitCharacterSheet(const CharacterCreationSheet& sheet)
{
    if (!_active) {
        return CharacterLobbyError::SessionInactive;
    }
    if (_phase != SessionPhase::Lobby) {
        return CharacterLobbyError::WrongPhase;
    }
    return _characterLobby.submit(sheet, _players);
}

LocalSessionError LocalSession::restorePlayerCharacters(const MultiplayerSaveSidecar& sidecar)
{
    if (!_active) {
        return LocalSessionError::NotActive;
    }
    if (_phase != SessionPhase::Lobby
        && _phase != SessionPhase::Transition
        && _phase != SessionPhase::Exploration) {
        return LocalSessionError::InvalidTransition;
    }
    if (validateMultiplayerSave(sidecar) != MultiplayerSaveError::None) {
        return LocalSessionError::InvalidSaveState;
    }

    const auto roster = _players.playerIds();
    if (sidecar.players.size() != roster.size()) return LocalSessionError::InvalidSaveState;
    for (std::size_t index = 0; index < roster.size(); ++index) {
        if (sidecar.players[index].playerId != roster[index]) {
            return LocalSessionError::InvalidSaveState;
        }
    }
    for (const auto& saved : sidecar.players) {
        if (_players.setName(saved.playerId, saved.name) != PlayerStateError::None
            || _players.setBuild(saved.playerId, saved.build) != PlayerStateError::None) {
            return LocalSessionError::InvalidSaveState;
        }
    }
    _restoredPlayersReady = true;
    return LocalSessionError::None;
}

bool LocalSession::characterLobbyReady() const
{
    return _characterLobby.allPlayersReady() || _restoredPlayersReady;
}

EntityId LocalSession::playerActorId(PlayerId playerId) const
{
    const PlayerCharacterState* player = _players.find(playerId);
    return player != nullptr ? player->actorId : EntityId {};
}

LocalSessionError LocalSession::rebindPlayerActor(PlayerId playerId, Object* replacement)
{
    if (!_active) {
        return LocalSessionError::NotActive;
    }

    EntityId entityId = playerActorId(playerId);
    if (!isValid(entityId)) {
        return LocalSessionError::InvalidPlayer;
    }

    if (_entities.rebindObject(entityId, replacement) != EntityRegistryError::None) {
        return LocalSessionError::RegistryFailure;
    }

    return LocalSessionError::None;
}

EntityRegistrationResult LocalSession::registerWorldObject(Object* object)
{
    if (!_active) {
        return { EntityRegistryError::EntityNotFound, {} };
    }

    std::optional<EntityId> existing = _entities.findEntity(object);
    if (existing.has_value()) {
        return { EntityRegistryError::None, *existing };
    }

    return _entities.registerObject(object);
}

void LocalSession::clearWorldEntities()
{
    _entities.removeUnowned();
}

bool LocalSession::owns(PlayerId playerId, EntityId entityId) const
{
    return _active && _entities.isOwnedBy(entityId, playerId);
}

Transport* LocalSession::transportFor(PlayerId playerId)
{
    return const_cast<Transport*>(static_cast<const LocalSession&>(*this).transportFor(playerId));
}

const Transport* LocalSession::transportFor(PlayerId playerId) const
{
    if (!_active) return nullptr;
    // The original two-player host endpoint remains available to existing callers.
    // Multiple streams must be addressed with hostTransportForPeer instead.
    if (playerId == kHostPlayerId) {
        return _transports.size() == 1 ? hostTransportForPeer(kGuestPlayerId) : nullptr;
    }
    auto entry = _transports.find(playerId.value);
    return entry != _transports.end() ? entry->second.second.get() : nullptr;
}

Transport* LocalSession::hostTransportForPeer(PlayerId playerId)
{
    return const_cast<Transport*>(static_cast<const LocalSession&>(*this).hostTransportForPeer(playerId));
}

const Transport* LocalSession::hostTransportForPeer(PlayerId playerId) const
{
    if (!_active) return nullptr;
    auto entry = _transports.find(playerId.value);
    return entry != _transports.end() ? entry->second.first.get() : nullptr;
}

EntityRegistry& LocalSession::entities()
{
    return _entities;
}

const EntityRegistry& LocalSession::entities() const
{
    return _entities;
}

PlayerCharacterStateStore& LocalSession::players()
{
    return _players;
}

const PlayerCharacterStateStore& LocalSession::players() const
{
    return _players;
}

const CharacterLobby& LocalSession::characterLobby() const
{
    return _characterLobby;
}

bool LocalSession::isTransitionAllowed(SessionPhase from, SessionPhase to)
{
    switch (from) {
    case SessionPhase::Lobby:
        return to == SessionPhase::Loading || to == SessionPhase::Ending;
    case SessionPhase::Loading:
        return to == SessionPhase::Exploration || to == SessionPhase::Ending;
    case SessionPhase::Exploration:
        return to == SessionPhase::Combat
            || to == SessionPhase::Dialogue
            || to == SessionPhase::Transition
            || to == SessionPhase::Ending;
    case SessionPhase::Combat:
        return to == SessionPhase::Exploration || to == SessionPhase::Ending;
    case SessionPhase::Dialogue:
        return to == SessionPhase::Exploration
            || to == SessionPhase::Combat
            || to == SessionPhase::Ending;
    case SessionPhase::Transition:
        return to == SessionPhase::Exploration || to == SessionPhase::Ending;
    case SessionPhase::Ending:
        return false;
    }

    return false;
}

} // namespace multiplayer
} // namespace fallout

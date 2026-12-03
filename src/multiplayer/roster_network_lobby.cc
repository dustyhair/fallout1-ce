#include "multiplayer/roster_network_lobby.h"

#include <algorithm>
#include <cctype>

#include "multiplayer/protocol.h"

namespace fallout {
namespace multiplayer {
namespace {

void append16(Packet& bytes, std::uint16_t value)
{
    bytes.push_back(static_cast<std::uint8_t>(value >> 8));
    bytes.push_back(static_cast<std::uint8_t>(value));
}

void append32(Packet& bytes, std::uint32_t value)
{
    bytes.push_back(static_cast<std::uint8_t>(value >> 24));
    bytes.push_back(static_cast<std::uint8_t>(value >> 16));
    bytes.push_back(static_cast<std::uint8_t>(value >> 8));
    bytes.push_back(static_cast<std::uint8_t>(value));
}

std::uint16_t read16(const Packet& bytes, std::size_t offset)
{
    return static_cast<std::uint16_t>((bytes[offset] << 8) | bytes[offset + 1]);
}

std::uint32_t read32(const Packet& bytes, std::size_t offset)
{
    return (static_cast<std::uint32_t>(bytes[offset]) << 24)
        | (static_cast<std::uint32_t>(bytes[offset + 1]) << 16)
        | (static_cast<std::uint32_t>(bytes[offset + 2]) << 8)
        | bytes[offset + 3];
}

bool validChat(const std::string& text)
{
    return !text.empty() && text.size() <= kMaxLobbyChatMessageLength
        && std::all_of(text.begin(), text.end(), [](unsigned char ch) { return ch >= 32 && ch <= 126; })
        && std::any_of(text.begin(), text.end(), [](unsigned char ch) { return !std::isspace(ch); });
}

} // namespace

bool RosterNetworkLobby::initialize(SessionId sessionId, PlayerId localPlayerId, std::size_t playerCount)
{
    stop();
    _error = NetworkLobbyError::None;
    _sessionId = sessionId;
    _playerCount = playerCount;
    _localPlayerId = localPlayerId;
    _startRequested = false;
    _submittedSheet.reset();
    _sheets = {};
    _peers = {};
    _chatMessages.clear();
    if (sessionId.value == 0 || playerCount < 2 || playerCount > kMaximumSessionPlayers || !contains(localPlayerId)) {
        fail(NetworkLobbyError::InvalidStart);
        return false;
    }
    _state = NetworkLobbyState::Waiting;
    return true;
}

bool RosterNetworkLobby::startHost(SessionId sessionId, std::size_t playerCount)
{
    return initialize(sessionId, kHostPlayerId, playerCount);
}

bool RosterNetworkLobby::startGuest(SessionId sessionId, PlayerId localPlayerId, std::size_t playerCount,
    std::unique_ptr<Transport> transport)
{
    if (!initialize(sessionId, localPlayerId, playerCount)) return false;
    if (localPlayerId == kHostPlayerId || transport == nullptr || !transport->isConnected()
        || transport->peerIdentityMismatch()) {
        fail(NetworkLobbyError::InvalidStart);
        return false;
    }
    _peers[0].identity = transport->peerIdentity();
    _peers[0].transport = std::move(transport);
    return true;
}

bool RosterNetworkLobby::contains(PlayerId id) const
{
    return isSessionPlayerId(id) && id.value <= _playerCount;
}

bool RosterNetworkLobby::attachPeer(PlayerId playerId, std::unique_ptr<Transport> transport)
{
    if (_localPlayerId != kHostPlayerId || _state != NetworkLobbyState::Waiting || _startRequested
        || !contains(playerId) || playerId == kHostPlayerId || transport == nullptr
        || !transport->isConnected() || transport->peerIdentityMismatch()
        || _peers[playerId.value - 1].transport != nullptr) {
        return false;
    }
    Peer& peer = _peers[playerId.value - 1];
    peer.identity = transport->peerIdentity();
    peer.transport = std::move(transport);
    // Late admissions receive every accepted sheet in roster order.
    for (const auto& accepted : _sheets) {
        if (!accepted.has_value()) continue;
        Packet body;
        if (encodeCharacterSheet(*accepted, body) != CharacterLobbyError::None
            || !send(playerId, MessageType::CanonicalSheet, body)) return false;
    }
    tryReady();
    return _state == NetworkLobbyState::Waiting || _state == NetworkLobbyState::Ready;
}

CharacterLobbyError RosterNetworkLobby::submitLocalSheet(const CharacterCreationSheet& submitted)
{
    if (_state != NetworkLobbyState::Waiting) return CharacterLobbyError::WrongPhase;
    if (submitted.playerId != _localPlayerId) return CharacterLobbyError::InvalidPlayerId;
    CharacterLobbyError error = validateCharacterSheet(submitted);
    if (error != CharacterLobbyError::None) return error;
    if (_submittedSheet.has_value()) {
        return *_submittedSheet == submitted ? CharacterLobbyError::None : CharacterLobbyError::WrongPhase;
    }
    Packet body;
    error = encodeCharacterSheet(submitted, body);
    if (error != CharacterLobbyError::None) return error;
    _submittedSheet = submitted;
    if (_localPlayerId == kHostPlayerId) {
        _sheets[0] = submitted;
        if (!broadcast(MessageType::CanonicalSheet, body)) return CharacterLobbyError::SessionInactive;
        tryReady();
    } else if (!send(kHostPlayerId, MessageType::SubmitSheet, body)) {
        return CharacterLobbyError::SessionInactive;
    }
    return CharacterLobbyError::None;
}

bool RosterNetworkLobby::peerConnected(PlayerId playerId) const
{
    if (!contains(playerId)) return false;
    const auto& transport = _peers[playerId.value - 1].transport;
    return transport != nullptr && transport->isConnected();
}

const CharacterCreationSheet* RosterNetworkLobby::sheet(PlayerId playerId) const
{
    if (!contains(playerId)) return nullptr;
    const auto& accepted = _sheets[playerId.value - 1];
    return accepted.has_value() ? &*accepted : nullptr;
}

bool RosterNetworkLobby::allSheetsPresent() const
{
    return std::all_of(_sheets.begin(), _sheets.begin() + _playerCount,
        [](const auto& accepted) { return accepted.has_value(); });
}

void RosterNetworkLobby::tryReady()
{
    if (_localPlayerId != kHostPlayerId || _state != NetworkLobbyState::Waiting || !allSheetsPresent()) return;
    for (std::size_t index = 1; index < _playerCount; index++) {
        if (_peers[index].transport == nullptr || !_peers[index].transport->isConnected()) return;
    }
    if (broadcast(MessageType::Ready)) _state = NetworkLobbyState::Ready;
}

bool RosterNetworkLobby::send(PlayerId peerId, MessageType type, const Packet& body)
{
    Peer& peer = _peers[peerId.value - 1];
    ProtocolEnvelope envelope;
    envelope.kind = MessageKind::Lobby;
    envelope.sessionId = _sessionId;
    envelope.sequence = peer.nextSend;
    append16(envelope.payload, kRosterNetworkLobbyVersion);
    envelope.payload.push_back(static_cast<std::uint8_t>(type));
    envelope.payload.push_back(static_cast<std::uint8_t>(_playerCount));
    envelope.payload.insert(envelope.payload.end(), body.begin(), body.end());
    Packet packet;
    if (encodeEnvelope(envelope, packet) != ProtocolError::None) {
        fail(NetworkLobbyError::EncodeFailed);
        return false;
    }
    if (peer.transport == nullptr || peer.transport->send(std::move(packet)) != TransportSendResult::Sent) {
        fail(NetworkLobbyError::SendFailed);
        return false;
    }
    peer.nextSend++;
    return true;
}

bool RosterNetworkLobby::broadcast(MessageType type, const Packet& body)
{
    for (std::size_t index = 1; index < _playerCount; index++) {
        if (_peers[index].transport != nullptr && !send(PlayerId { static_cast<std::uint32_t>(index + 1) }, type, body)) return false;
    }
    return true;
}

bool RosterNetworkLobby::sendChatMessage(const std::string& text)
{
    if ((_state != NetworkLobbyState::Waiting && _state != NetworkLobbyState::Ready) || _startRequested || !validChat(text)) return false;
    Packet body;
    append32(body, _localPlayerId.value);
    append16(body, static_cast<std::uint16_t>(text.size()));
    body.insert(body.end(), text.begin(), text.end());
    if (_localPlayerId != kHostPlayerId) return send(kHostPlayerId, MessageType::Chat, body);
    if (!canQueueChat()) return false;
    if (!broadcast(MessageType::Chat, body)) return false;
    _chatMessages.push_back(LobbyChatMessage { _localPlayerId, text });
    return true;
}

bool RosterNetworkLobby::canQueueChat()
{
    if (_chatMessages.size() < kMaximumQueuedRosterChatMessages) return true;
    fail(NetworkLobbyError::ProtocolError);
    return false;
}

std::optional<LobbyChatMessage> RosterNetworkLobby::takeChatMessage()
{
    if (_chatMessages.empty()) return std::nullopt;
    LobbyChatMessage message = std::move(_chatMessages.front());
    _chatMessages.pop_front();
    return message;
}

bool RosterNetworkLobby::requestStart()
{
    if (_localPlayerId != kHostPlayerId || _state != NetworkLobbyState::Ready) return false;
    if (_startRequested) return true;
    // Detect a disconnected slot before sending any start messages.
    for (std::size_t index = 1; index < _playerCount; index++) {
        if (_peers[index].transport == nullptr || !_peers[index].transport->isConnected()) {
            fail(NetworkLobbyError::Disconnected);
            return false;
        }
    }
    if (!broadcast(MessageType::Start)) return false;
    _startRequested = true;
    return true;
}

void RosterNetworkLobby::handlePacket(PlayerId senderId, const Packet& packet)
{
    auto decoded = decodeEnvelope(packet);
    Peer& peer = _peers[senderId.value - 1];
    if (!decoded || decoded.envelope.kind != MessageKind::Lobby || decoded.envelope.sessionId != _sessionId
        || decoded.envelope.sequence != peer.nextReceive || decoded.envelope.payload.size() < 4
        || read16(decoded.envelope.payload, 0) != kRosterNetworkLobbyVersion
        || decoded.envelope.payload[3] != _playerCount) {
        fail(NetworkLobbyError::ProtocolError);
        return;
    }
    peer.nextReceive++;
    MessageType type = static_cast<MessageType>(decoded.envelope.payload[2]);
    Packet body(decoded.envelope.payload.begin() + 4, decoded.envelope.payload.end());
    bool host = _localPlayerId == kHostPlayerId;
    if (type == MessageType::SubmitSheet || type == MessageType::CanonicalSheet) {
        if (_state != NetworkLobbyState::Waiting || (host ? type != MessageType::SubmitSheet : type != MessageType::CanonicalSheet)) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        auto result = decodeCharacterSheet(body);
        if (!result || !contains(result.sheet.playerId) || (host && result.sheet.playerId != senderId)) {
            fail(NetworkLobbyError::PeerSheetRejected);
            return;
        }
        auto& accepted = _sheets[result.sheet.playerId.value - 1];
        if ((accepted.has_value() && !(*accepted == result.sheet))
            || (!host && result.sheet.playerId == _localPlayerId
                && (!_submittedSheet.has_value() || !(*_submittedSheet == result.sheet)))) {
            fail(NetworkLobbyError::PeerSheetRejected);
            return;
        }
        accepted = result.sheet;
        if (host) {
            if (!broadcast(MessageType::CanonicalSheet, body)) return;
            tryReady();
        }
        return;
    }
    if (type == MessageType::Ready || type == MessageType::Start) {
        if (host || !body.empty() || !allSheetsPresent()
            || (type == MessageType::Ready ? _state != NetworkLobbyState::Waiting : _state != NetworkLobbyState::Ready)) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        if (type == MessageType::Ready) _state = NetworkLobbyState::Ready;
        else _startRequested = true;
        return;
    }
    if (type == MessageType::Chat && !_startRequested && body.size() >= 6) {
        PlayerId origin { read32(body, 0) };
        std::string text(body.begin() + 6, body.end());
        if (!contains(origin) || (host && origin != senderId) || read16(body, 4) != text.size() || !validChat(text)) {
            fail(NetworkLobbyError::UnexpectedMessage);
            return;
        }
        if (!canQueueChat() || (host && !broadcast(type, body))) return;
        _chatMessages.push_back(LobbyChatMessage { origin, std::move(text) });
        return;
    }
    fail(NetworkLobbyError::UnexpectedMessage);
}

void RosterNetworkLobby::poll()
{
    if (_startRequested) return;
    if (_state != NetworkLobbyState::Waiting && _state != NetworkLobbyState::Ready) return;
    for (std::size_t index = 0; index < _playerCount; index++) {
        Peer& peer = _peers[index];
        if (peer.transport == nullptr) continue;
        peer.transport->poll();
        if (!peer.transport->isConnected() || peer.transport->peerIdentityMismatch()
            || peer.transport->peerIdentity() != peer.identity) {
            fail(NetworkLobbyError::Disconnected);
            return;
        }
        for (std::size_t processed = 0; processed < kMaximumRosterPacketsPerPeerPoll; processed++) {
            auto packet = peer.transport->receive();
            if (!packet.has_value()) break;
            handlePacket(PlayerId { static_cast<std::uint32_t>(index + 1) }, *packet);
            if (_startRequested) return;
            if (_state != NetworkLobbyState::Waiting && _state != NetworkLobbyState::Ready) return;
        }
    }
}

std::unique_ptr<Transport> RosterNetworkLobby::takeTransport(PlayerId playerId)
{
    if (!_startRequested || _state != NetworkLobbyState::Ready || !contains(playerId)) return nullptr;
    return std::move(_peers[playerId.value - 1].transport);
}

std::optional<NetworkPeerStream> RosterNetworkLobby::takePeerStream(PlayerId playerId)
{
    if (!_startRequested || _state != NetworkLobbyState::Ready || !contains(playerId)) return std::nullopt;
    Peer& peer = _peers[playerId.value - 1];
    if (peer.transport == nullptr) return std::nullopt;
    return NetworkPeerStream { playerId, std::move(peer.transport), peer.nextSend, peer.nextReceive };
}

void RosterNetworkLobby::fail(NetworkLobbyError error)
{
    _error = error;
    _state = error == NetworkLobbyError::Disconnected ? NetworkLobbyState::Disconnected : NetworkLobbyState::Failed;
    _startRequested = false;
    for (auto& peer : _peers) {
        if (peer.transport != nullptr) peer.transport->close();
    }
}

void RosterNetworkLobby::stop()
{
    for (auto& peer : _peers) {
        if (peer.transport != nullptr) peer.transport->close();
        peer.transport.reset();
    }
    _state = NetworkLobbyState::Stopped;
    _startRequested = false;
}

} // namespace multiplayer
} // namespace fallout

#include "multiplayer/host_roster_bootstrap.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace fallout {
namespace multiplayer {

HostRosterBootstrap::~HostRosterBootstrap()
{
    stop();
}

bool HostRosterBootstrap::start(std::uint16_t port, std::uint64_t contentDigest,
    SessionId sessionId, std::uint32_t handshakeTimeoutMilliseconds, std::uint32_t maximumPlayers)
{
    stop();
    _error = NetworkBootstrapError::None;
    _lastAdmissionError = HostRosterAdmissionError::None;
    _lastRejection = HandshakeRejection::None;
    if (contentDigest == 0 || sessionId.value == 0 || handshakeTimeoutMilliseconds == 0
        || maximumPlayers < 2 || maximumPlayers > kMaximumHandshakePlayers) {
        _error = NetworkBootstrapError::InvalidOptions;
        return false;
    }

    TcpListenResult listening = listenTcp(port, kMaximumRosterPendingConnections);
    if (!listening || !listening.listener->identity().has_value()) {
        _error = NetworkBootstrapError::ListenFailed;
        return false;
    }
    _listener = std::move(listening.listener);
    _identity = _listener->identity();
    _contentDigest = contentDigest;
    _sessionId = sessionId;
    _handshakeTimeoutMilliseconds = handshakeTimeoutMilliseconds;
    _maximumPlayers = maximumPlayers;
    return true;
}

void HostRosterBootstrap::poll()
{
    if (!isListening()) {
        return;
    }

    // A silent connection occupies one pending entry, never a player slot.
    // Work and retained streams are both bounded per poll.
    for (PendingConnection& pending : _pending) {
        if (pending.transport != nullptr) {
            pollPending(pending);
        }
    }
    for (PendingConnection& pending : _pending) {
        if (pending.transport != nullptr) {
            continue;
        }
        pending.transport = _listener->accept();
        if (pending.transport == nullptr) {
            break;
        }
        pending.deadline = Clock::now() + std::chrono::milliseconds(_handshakeTimeoutMilliseconds);
        pending.rejecting = false;
        pollPending(pending);
    }
    for (PeerSlot& slot : _peers) {
        if (slot.transport != nullptr) {
            slot.transport->poll();
            if (!slot.transport->isConnected()) {
                slot.transport->close();
                slot.transport.reset();
                slot.peer.transportAvailable = false;
            }
        }
        if (slot.reconnectTransport != nullptr) {
            slot.reconnectTransport->poll();
            if (!slot.reconnectTransport->isConnected()) {
                slot.reconnectTransport->close();
                slot.reconnectTransport.reset();
                slot.reconnectAllowed = true;
            }
        }
    }
}

void HostRosterBootstrap::stop()
{
    if (_listener != nullptr) {
        _listener->close();
        _listener.reset();
    }
    for (PendingConnection& pending : _pending) {
        if (pending.transport != nullptr) {
            pending.transport->close();
        }
        pending = {};
    }
    for (PeerSlot& slot : _peers) {
        if (slot.transport != nullptr) {
            slot.transport->close();
        }
        if (slot.reconnectTransport != nullptr) slot.reconnectTransport->close();
        slot = {};
    }
    _identity.reset();
    _sessionId = {};
    _latestEvent = {};
    _contentDigest = 0;
}

bool HostRosterBootstrap::isListening() const
{
    return _listener != nullptr && _listener->isOpen();
}

NetworkBootstrapError HostRosterBootstrap::error() const { return _error; }
HostRosterAdmissionError HostRosterBootstrap::lastAdmissionError() const { return _lastAdmissionError; }
HandshakeRejection HostRosterBootstrap::lastRejection() const { return _lastRejection; }
std::uint16_t HostRosterBootstrap::port() const { return _listener != nullptr ? _listener->port() : 0; }
SessionId HostRosterBootstrap::sessionId() const { return _sessionId; }
std::optional<TransportPeerIdentity> HostRosterBootstrap::identity() const { return _identity; }

std::size_t HostRosterBootstrap::pendingCount() const
{
    return static_cast<std::size_t>(std::count_if(_pending.begin(), _pending.end(),
        [](const PendingConnection& pending) { return pending.transport != nullptr; }));
}

std::vector<HostRosterPeer> HostRosterBootstrap::peers() const
{
    std::vector<HostRosterPeer> result;
    for (const PeerSlot& slot : _peers) {
        if (isValid(slot.peer.playerId)) {
            result.push_back(slot.peer);
        }
    }
    return result;
}

std::optional<HostRosterPeerConnection> HostRosterBootstrap::takePeer(PlayerId playerId)
{
    for (PeerSlot& slot : _peers) {
        if (slot.peer.playerId == playerId && slot.transport != nullptr
            && slot.transport->isConnected() && _identity.has_value()) {
            slot.peer.transportAvailable = false;
            return HostRosterPeerConnection { slot.peer.playerId, slot.peer.reconnectToken,
                *_identity, slot.peer.peerIdentity, std::move(slot.transport) };
        }
    }
    return std::nullopt;
}

bool HostRosterBootstrap::markPeerDisconnected(PlayerId playerId)
{
    if (!isListening() || playerId.value < 2 || playerId.value > _maximumPlayers) return false;
    PeerSlot& slot = _peers[playerId.value - 2];
    if (slot.peer.playerId != playerId || slot.transport != nullptr || slot.reconnectTransport != nullptr) return false;
    slot.reconnectAllowed = true;
    return true;
}

bool HostRosterBootstrap::setLatestEvent(EventSequence latestEvent)
{
    if (!isListening() || latestEvent.value < _latestEvent.value
        || latestEvent.value == std::numeric_limits<std::uint64_t>::max()) return false;
    _latestEvent = latestEvent;
    return true;
}

std::optional<HostRosterReconnectConnection> HostRosterBootstrap::takeReconnectPeer()
{
    for (PeerSlot& slot : _peers) {
        if (slot.reconnectTransport != nullptr && slot.reconnectTransport->isConnected() && _identity.has_value()) {
            return HostRosterReconnectConnection { slot.peer.playerId, slot.peer.reconnectToken,
                *_identity, slot.reconnectTransport->peerIdentity(), slot.reconnectLastApplied,
                std::move(slot.reconnectTransport) };
        }
    }
    return std::nullopt;
}

bool HostRosterBootstrap::sendHandshake(Transport& transport, const HandshakeMessage& message)
{
    ProtocolEnvelope envelope;
    envelope.sequence = 1;
    Packet packet;
    return encodeHandshakeMessage(message, envelope) == HandshakeError::None
        && encodeEnvelope(envelope, packet) == ProtocolError::None
        && transport.send(std::move(packet)) == TransportSendResult::Sent;
}

void HostRosterBootstrap::pollPending(PendingConnection& pending)
{
    pending.transport->poll();
    if (!pending.transport->isConnected()) {
        failAdmission(pending, pending.rejecting
                ? HostRosterAdmissionError::None
                : HostRosterAdmissionError::Disconnected);
        return;
    }
    if (Clock::now() >= pending.deadline) {
        failAdmission(pending, pending.rejecting
                ? HostRosterAdmissionError::None
                : HostRosterAdmissionError::TimedOut);
        return;
    }
    if (pending.rejecting) {
        return;
    }
    std::optional<Packet> packet = pending.transport->receive();
    if (!packet.has_value()) {
        return;
    }
    ProtocolDecodeResult envelope = decodeEnvelope(*packet);
    if (!envelope || envelope.envelope.sequence != 1) {
        failAdmission(pending, HostRosterAdmissionError::ProtocolError);
        return;
    }
    HandshakeDecodeResult handshake = decodeHandshakeMessage(envelope.envelope);
    if (!handshake) {
        failAdmission(pending, HostRosterAdmissionError::HandshakeError);
        return;
    }
    const HandshakeHello* hello = std::get_if<HandshakeHello>(&handshake.message);
    if (hello == nullptr) {
        if (const auto* reconnect = std::get_if<ReconnectHello>(&handshake.message)) {
            handleReconnect(pending, *reconnect);
        } else {
            failAdmission(pending, HostRosterAdmissionError::UnexpectedHandshake);
        }
        return;
    }
    if (hello->contentDigest != _contentDigest) {
        reject(pending, HandshakeRejection::ContentMismatch);
        return;
    }

    for (std::size_t index = 0; index + 1 < _maximumPlayers; index++) {
        PeerSlot& slot = _peers[index];
        if (isValid(slot.peer.playerId)) {
            continue;
        }
        ReconnectToken token;
        bool uniqueToken = false;
        for (int attempt = 0; attempt < 4 && !uniqueToken; attempt++) {
            if (!generateReconnectToken(token)) {
                break;
            }
            uniqueToken = std::none_of(_peers.begin(), _peers.end(), [&token](const PeerSlot& peer) {
                return isValid(peer.peer.playerId) && reconnectTokensEqual(peer.peer.reconnectToken, token);
            });
        }
        if (!uniqueToken) {
            failAdmission(pending, HostRosterAdmissionError::TokenGenerationFailed);
            return;
        }
        PlayerId playerId { static_cast<std::uint32_t>(index + 2) };
        if (!sendHandshake(*pending.transport, HandshakeWelcome { _sessionId, playerId, token })) {
            failAdmission(pending, HostRosterAdmissionError::SendFailed);
            return;
        }
        slot.peer = { playerId, token, pending.transport->peerIdentity(), true };
        slot.transport = std::move(pending.transport);
        _lastAdmissionError = HostRosterAdmissionError::None;
        _lastRejection = HandshakeRejection::None;
        return;
    }
    reject(pending, HandshakeRejection::SessionFull);
}

void HostRosterBootstrap::handleReconnect(PendingConnection& pending, const ReconnectHello& reconnect)
{
    if (reconnect.sessionId != _sessionId || reconnect.playerId.value < 2
        || reconnect.playerId.value > _maximumPlayers || reconnect.lastAppliedEvent.value > _latestEvent.value) {
        reject(pending, HandshakeRejection::InvalidReconnect);
        return;
    }
    PeerSlot& slot = _peers[reconnect.playerId.value - 2];
    if (slot.peer.playerId != reconnect.playerId || !slot.reconnectAllowed
        || slot.transport != nullptr || slot.reconnectTransport != nullptr
        || !reconnectTokensEqual(slot.peer.reconnectToken, reconnect.reconnectToken)) {
        reject(pending, HandshakeRejection::InvalidReconnect);
        return;
    }
    if (!sendHandshake(*pending.transport, ReconnectWelcome { _sessionId, _latestEvent })) {
        failAdmission(pending, HostRosterAdmissionError::SendFailed);
        return;
    }
    slot.reconnectAllowed = false;
    slot.reconnectLastApplied = reconnect.lastAppliedEvent;
    slot.reconnectTransport = std::move(pending.transport);
    _lastAdmissionError = HostRosterAdmissionError::None;
    _lastRejection = HandshakeRejection::None;
}

void HostRosterBootstrap::reject(PendingConnection& pending, HandshakeRejection reason)
{
    if (!sendHandshake(*pending.transport, HandshakeRejected { reason })) {
        failAdmission(pending, HostRosterAdmissionError::SendFailed);
        return;
    }
    _lastRejection = reason;
    _lastAdmissionError = HostRosterAdmissionError::None;
    pending.rejecting = true;
    // Allow queued rejection bytes to drain without holding an admission entry
    // for the full handshake timeout after a known-invalid hello.
    pending.deadline = Clock::now() + std::chrono::milliseconds(250);
}

void HostRosterBootstrap::failAdmission(PendingConnection& pending, HostRosterAdmissionError error)
{
    if (error != HostRosterAdmissionError::None) {
        _lastAdmissionError = error;
        _lastRejection = HandshakeRejection::None;
    }
    pending.transport->close();
    pending.transport.reset();
    pending.rejecting = false;
}

} // namespace multiplayer
} // namespace fallout

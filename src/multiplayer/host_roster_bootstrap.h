#ifndef FALLOUT_MULTIPLAYER_HOST_ROSTER_BOOTSTRAP_H_
#define FALLOUT_MULTIPLAYER_HOST_ROSTER_BOOTSTRAP_H_

#include <array>
#include <chrono>
#include <memory>
#include <optional>
#include <vector>

#include "multiplayer/network_bootstrap.h"

namespace fallout {
namespace multiplayer {

constexpr std::size_t kMaximumRosterGuests = 3;
constexpr std::size_t kMaximumRosterPendingConnections = 4;

enum class HostRosterAdmissionError {
    None,
    ProtocolError,
    HandshakeError,
    UnexpectedHandshake,
    SendFailed,
    Disconnected,
    TimedOut,
    TokenGenerationFailed,
};

struct HostRosterPeer {
    PlayerId playerId;
    ReconnectToken reconnectToken;
    std::optional<TransportPeerIdentity> peerIdentity;
    bool transportAvailable = false;
};

struct HostRosterPeerConnection {
    PlayerId playerId;
    ReconnectToken reconnectToken;
    TransportPeerIdentity hostIdentity;
    std::optional<TransportPeerIdentity> peerIdentity;
    std::unique_ptr<Transport> transport;
};

// An opt-in four-player admission layer. Native two-player launch paths keep
// using NetworkBootstrap. Slots remain reserved until stop(), including after
// their stream is handed to a lobby or disconnects. Reconnect is not supported.
class HostRosterBootstrap {
public:
    ~HostRosterBootstrap();

    bool start(std::uint16_t port, std::uint64_t contentDigest,
        SessionId sessionId, std::uint32_t handshakeTimeoutMilliseconds = 5000);
    void poll();
    void stop();

    bool isListening() const;
    NetworkBootstrapError error() const;
    HostRosterAdmissionError lastAdmissionError() const;
    HandshakeRejection lastRejection() const;
    std::uint16_t port() const;
    SessionId sessionId() const;
    std::optional<TransportPeerIdentity> identity() const;
    std::size_t pendingCount() const;
    std::vector<HostRosterPeer> peers() const;
    std::optional<HostRosterPeerConnection> takePeer(PlayerId playerId);

private:
    using Clock = std::chrono::steady_clock;

    struct PendingConnection {
        std::unique_ptr<Transport> transport;
        Clock::time_point deadline;
        bool rejecting = false;
    };

    struct PeerSlot {
        HostRosterPeer peer;
        std::unique_ptr<Transport> transport;
    };

    void pollPending(PendingConnection& pending);
    bool sendHandshake(Transport& transport, const HandshakeMessage& message);
    void reject(PendingConnection& pending, HandshakeRejection reason);
    void failAdmission(PendingConnection& pending, HostRosterAdmissionError error);

    std::unique_ptr<TcpListener> _listener;
    std::array<PendingConnection, kMaximumRosterPendingConnections> _pending;
    std::array<PeerSlot, kMaximumRosterGuests> _peers;
    std::optional<TransportPeerIdentity> _identity;
    SessionId _sessionId;
    std::uint64_t _contentDigest = 0;
    std::uint32_t _handshakeTimeoutMilliseconds = 5000;
    NetworkBootstrapError _error = NetworkBootstrapError::None;
    HostRosterAdmissionError _lastAdmissionError = HostRosterAdmissionError::None;
    HandshakeRejection _lastRejection = HandshakeRejection::None;
};

} // namespace multiplayer
} // namespace fallout

#endif /* FALLOUT_MULTIPLAYER_HOST_ROSTER_BOOTSTRAP_H_ */

#ifndef FALLOUT_MULTIPLAYER_ROSTER_NETWORK_LOBBY_H_
#define FALLOUT_MULTIPLAYER_ROSTER_NETWORK_LOBBY_H_

#include <array>

#include "multiplayer/network_lobby.h"

namespace fallout {
namespace multiplayer {

// Separate pre-game protocol while the native gameplay runtime remains two-player.
constexpr std::uint16_t kRosterNetworkLobbyVersion = 1;
constexpr std::size_t kMaximumQueuedRosterChatMessages = 128;
constexpr std::size_t kMaximumRosterPacketsPerPeerPoll = 32;

class RosterNetworkLobby {
public:
    ~RosterNetworkLobby() { stop(); }
    bool startHost(SessionId sessionId, std::size_t playerCount = kMaximumSessionPlayers);
    bool startGuest(SessionId sessionId, PlayerId localPlayerId, std::size_t playerCount,
        std::unique_ptr<Transport> transport);
    // The host bootstrap must assign this ID after completing admission.
    bool attachPeer(PlayerId playerId, std::unique_ptr<Transport> transport);
    CharacterLobbyError submitLocalSheet(const CharacterCreationSheet& sheet);
    bool sendChatMessage(const std::string& text);
    std::optional<LobbyChatMessage> takeChatMessage();
    bool requestStart();
    // Poll work is bounded per stream. A malformed packet, chat queue overflow,
    // or disconnected slot closes the whole pre-game lobby. Recovery comes later.
    void poll();
    void stop();

    NetworkLobbyState state() const { return _state; }
    NetworkLobbyError error() const { return _error; }
    PlayerId localPlayerId() const { return _localPlayerId; }
    std::size_t playerCount() const { return _playerCount; }
    const CharacterCreationSheet* sheet(PlayerId playerId) const;
    bool peerConnected(PlayerId playerId) const;
    bool startRequested() const { return _startRequested; }
    // Handoff is allowed only after the host's start broadcast.
    std::unique_ptr<Transport> takeTransport(PlayerId playerId);
    std::optional<NetworkPeerStream> takePeerStream(PlayerId playerId);

private:
    enum class MessageType : std::uint8_t {
        SubmitSheet = 1,
        CanonicalSheet = 2,
        Ready = 3,
        Start = 4,
        Chat = 5,
    };
    struct Peer {
        std::unique_ptr<Transport> transport;
        std::optional<TransportPeerIdentity> identity;
        std::uint64_t nextSend = 2;
        std::uint64_t nextReceive = 2;
    };

    bool initialize(SessionId sessionId, PlayerId localPlayerId, std::size_t playerCount);
    bool send(PlayerId peerId, MessageType type, const Packet& body = {});
    bool broadcast(MessageType type, const Packet& body = {});
    void handlePacket(PlayerId senderId, const Packet& packet);
    bool allSheetsPresent() const;
    void tryReady();
    bool canQueueChat();
    void fail(NetworkLobbyError error);
    bool contains(PlayerId id) const;

    SessionId _sessionId;
    PlayerId _localPlayerId;
    std::size_t _playerCount = 0;
    NetworkLobbyState _state = NetworkLobbyState::Disabled;
    NetworkLobbyError _error = NetworkLobbyError::None;
    bool _startRequested = false;
    std::optional<CharacterCreationSheet> _submittedSheet;
    std::array<std::optional<CharacterCreationSheet>, kMaximumSessionPlayers> _sheets;
    std::array<Peer, kMaximumSessionPlayers> _peers;
    std::deque<LobbyChatMessage> _chatMessages;
};

} // namespace multiplayer
} // namespace fallout

#endif

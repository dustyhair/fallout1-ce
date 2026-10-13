#include <array>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>

#include "multiplayer/host_roster_bootstrap.h"
#include "multiplayer/roster_network_lobby.h"

using namespace fallout::multiplayer;

namespace {
int failures = 0;
void expect(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

template <typename Predicate, typename Poll>
bool waitUntil(Predicate predicate, Poll poll)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!predicate() && std::chrono::steady_clock::now() < deadline) {
        poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return predicate();
}

CharacterCreationSheet sheet(PlayerId id)
{
    CharacterCreationSheet value;
    value.playerId = id;
    value.name = "Player " + std::to_string(id.value);
    value.primaryStats = { 5, 5, 5, 5, 5, 5, 10 };
    value.taggedSkills = { fallout::SKILL_SMALL_GUNS, fallout::SKILL_FIRST_AID, fallout::SKILL_SPEECH };
    return value;
}
} // namespace

int main()
{
    constexpr std::uint64_t digest = 123456;
    const SessionId session { 987654 };
    HostRosterBootstrap host;
    if (!host.start(0, digest, session)) {
        expect(false, "TLS roster host listens");
        return 1;
    }
    const auto identity = host.identity();
    expect(identity.has_value(), "host certificate fingerprint available");
    NetworkLaunchOptions options;
    options.mode = NetworkLaunchMode::Join;
    options.address = "127.0.0.1";
    options.port = host.port();
    options.expectedHostIdentity = identity;

    NetworkBootstrap incompatible;
    expect(incompatible.start(options, digest + 1, {}, 5000, 4), "incompatible guest connects");
    expect(waitUntil([&] { return incompatible.state() == NetworkBootstrapState::Rejected; }, [&] {
        host.poll();
        incompatible.poll();
    }), "content mismatch rejected before slot assignment");
    expect(incompatible.rejection() == HandshakeRejection::ContentMismatch && host.peers().empty(), "mismatch consumes no roster slot");
    incompatible.stop();

    std::array<NetworkBootstrap, 3> guests;
    for (auto& guest : guests) expect(guest.start(options, digest, {}, 5000, 4), "pinned guest connection begins");
    const auto pollAdmission = [&] {
        host.poll();
        for (auto& guest : guests) guest.poll();
    };
    const auto allConnected = [&] {
        for (auto& guest : guests) if (guest.state() != NetworkBootstrapState::Connected) return false;
        return true;
    };
    if (!waitUntil(allConnected, pollAdmission)) {
        expect(false, "three independent guests finish TLS admission");
        return 1;
    }
    const auto peers = host.peers();
    expect(peers.size() == 3, "host retains three roster slots");
    std::array<bool, 5> assigned {};
    for (auto& guest : guests) {
        const auto id = guest.localPlayerId();
        expect(id.value >= 2 && id.value <= 4 && !assigned[id.value], "guest assigned unique bounded player ID");
        if (id.value >= 2 && id.value <= 4) assigned[id.value] = true;
        expect(guest.sessionId() == session && guest.peerIdentity() == identity, "all guests share session and pinned host identity");
        expect(isValid(guest.reconnectToken()), "guest receives nonzero reconnect credential");
        for (const auto& peer : peers) {
            if (peer.playerId == id) expect(reconnectTokensEqual(peer.reconnectToken, guest.reconnectToken()), "host credential matches its assigned player");
        }
    }
    for (std::size_t first = 0; first < guests.size(); ++first) {
        for (std::size_t second = first + 1; second < guests.size(); ++second) {
            expect(!reconnectTokensEqual(guests[first].reconnectToken(), guests[second].reconnectToken()), "reconnect credentials differ between players");
        }
    }

    NetworkBootstrap extra;
    expect(extra.start(options, digest, {}, 5000, 4), "fourth guest reaches admission");
    expect(waitUntil([&] { return extra.state() == NetworkBootstrapState::Rejected; }, [&] {
        pollAdmission();
        extra.poll();
    }), "fifth player rejected");
    expect(extra.rejection() == HandshakeRejection::SessionFull && host.peers().size() == 3, "full rejection retains existing guests");

    RosterNetworkLobby lobby;
    std::array<RosterNetworkLobby, 3> guestLobbies;
    expect(lobby.startHost(session, 4), "host roster lobby starts");
    expect(lobby.submitLocalSheet(sheet(kHostPlayerId)) == CharacterLobbyError::None, "host submits sheet before guest handoff");
    for (std::size_t index = 0; index < guests.size(); ++index) {
        const auto id = guests[index].localPlayerId();
        auto peer = host.takePeer(id);
        if (!peer.has_value()) {
            expect(false, "admitted host stream available for handoff");
            return 1;
        }
        expect(peer->hostIdentity == *identity && peer->playerId == id, "handoff retains assigned identity");
        expect(!host.takePeer(id).has_value(), "host stream handed off exactly once");
        expect(lobby.attachPeer(id, std::move(peer->transport)), "host lobby attaches assigned peer stream");
        expect(guestLobbies[index].startGuest(session, id, 4, guests[index].takeTransport()), "guest lobby accepts admitted stream");
    }
    const auto pollLobby = [&] {
        lobby.poll();
        for (auto& guest : guestLobbies) guest.poll();
    };
    for (std::size_t index = 0; index < guestLobbies.size(); ++index) {
        expect(guestLobbies[index].submitLocalSheet(sheet(guests[index].localPlayerId())) == CharacterLobbyError::None, "guest submits its own sheet");
    }
    expect(waitUntil([&] {
        if (lobby.state() != NetworkLobbyState::Ready) return false;
        for (auto& guest : guestLobbies) if (guest.state() != NetworkLobbyState::Ready) return false;
        return true;
    }, pollLobby), "all four players receive complete ready roster over TLS");
    for (std::uint32_t id = 1; id <= 4; ++id) {
        const auto expected = sheet(PlayerId { id });
        expect(lobby.sheet(PlayerId { id }) != nullptr && *lobby.sheet(PlayerId { id }) == expected, "host has canonical roster sheet");
        for (auto& guest : guestLobbies) {
            expect(guest.sheet(PlayerId { id }) != nullptr && *guest.sheet(PlayerId { id }) == expected, "guest has every canonical roster sheet");
        }
    }

    expect(guestLobbies[2].sendChatMessage("Ready for four players"), "third guest sends lobby chat");
    std::array<std::optional<LobbyChatMessage>, 4> received;
    expect(waitUntil([&] {
        for (const auto& message : received) if (!message.has_value()) return false;
        return true;
    }, [&] {
        pollLobby();
        if (!received[0].has_value()) received[0] = lobby.takeChatMessage();
        for (std::size_t index = 0; index < guestLobbies.size(); ++index) {
            if (!received[index + 1].has_value()) received[index + 1] = guestLobbies[index].takeChatMessage();
        }
    }), "chat relayed to every player over independent TLS streams");
    for (const auto& message : received) {
        expect(message.has_value() && message->playerId == guests[2].localPlayerId()
            && message->text == "Ready for four players", "chat attributed to authenticated stream assignment");
    }
    expect(!guestLobbies[0].requestStart() && lobby.requestStart(), "host alone starts complete party");
    expect(waitUntil([&] {
        for (auto& guest : guestLobbies) if (!guest.startRequested()) return false;
        return true;
    }, pollLobby), "host start reaches every guest");
    lobby.stop();
    for (auto& guest : guestLobbies) guest.stop();
    host.stop();
    expect(!host.isListening() && host.peers().empty(), "shutdown releases all host admission state");
    return failures == 0 ? 0 : 1;
}

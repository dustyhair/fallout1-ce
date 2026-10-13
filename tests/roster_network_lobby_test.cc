#include <array>
#include <iostream>
#include <string>

#include "multiplayer/loopback_transport.h"
#include "multiplayer/protocol.h"
#include "multiplayer/roster_network_lobby.h"

using namespace fallout::multiplayer;

namespace {

int failures = 0;

void expect(bool condition, const std::string& message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        failures++;
    }
}

CharacterCreationSheet makeSheet(std::uint32_t id)
{
    CharacterCreationSheet sheet;
    sheet.playerId = PlayerId { id };
    sheet.name = "Player " + std::to_string(id);
    sheet.primaryStats = { 5, 5, 5, 5, 5, 5, 10 };
    sheet.taggedSkills = { 0, 6, 14 };
    return sheet;
}

Packet message(std::uint8_t type, const Packet& body, std::uint64_t sequence = 2,
    SessionId sessionId = SessionId { 42 }, std::uint8_t playerCount = 4)
{
    ProtocolEnvelope envelope;
    envelope.kind = MessageKind::Lobby;
    envelope.sessionId = sessionId;
    envelope.sequence = sequence;
    envelope.payload = { 0, static_cast<std::uint8_t>(kRosterNetworkLobbyVersion), type, playerCount };
    envelope.payload.insert(envelope.payload.end(), body.begin(), body.end());
    Packet packet;
    expect(encodeEnvelope(envelope, packet) == ProtocolError::None, "test message encodes");
    return packet;
}

struct Party {
    RosterNetworkLobby host;
    std::array<RosterNetworkLobby, 3> guests;
    std::size_t count;

    explicit Party(std::size_t playerCount)
        : count(playerCount)
    {
        expect(host.startHost(SessionId { 42 }, count), "host starts");
        for (std::size_t index = 0; index < count - 1; index++) {
            auto pair = createLoopbackTransportPair();
            PlayerId id { static_cast<std::uint32_t>(index + 2) };
            expect(host.attachPeer(id, std::move(pair.first)), "assigned peer attaches");
            expect(guests[index].startGuest(SessionId { 42 }, id, count, std::move(pair.second)), "guest starts");
        }
    }

    void poll()
    {
        host.poll();
        for (std::size_t index = 0; index < count - 1; index++) guests[index].poll();
    }

    void submit()
    {
        expect(host.submitLocalSheet(makeSheet(1)) == CharacterLobbyError::None, "host sheet accepted");
        for (std::size_t index = 0; index < count - 1; index++) {
            expect(guests[index].submitLocalSheet(makeSheet(static_cast<std::uint32_t>(index + 2))) == CharacterLobbyError::None, "guest sheet submitted");
        }
        poll();
    }
};

void testCompleteParty(std::size_t count)
{
    Party party(count);
    expect(!party.host.requestStart(), "host cannot start before sheets");
    expect(!party.host.takeTransport(PlayerId { 2 }), "transport cannot leave before start");
    expect(party.guests[0].submitLocalSheet(makeSheet(1)) == CharacterLobbyError::InvalidPlayerId, "guest cannot submit another player's sheet locally");
    expect(party.host.submitLocalSheet(makeSheet(1)) == CharacterLobbyError::None, "host first submission");
    auto changed = makeSheet(1);
    changed.name = "Edited";
    expect(party.host.submitLocalSheet(changed) == CharacterLobbyError::WrongPhase, "accepted host sheet immutable");
    party.submit();
    expect(party.host.state() == NetworkLobbyState::Ready, "host ready with every expected sheet");
    for (std::size_t index = 0; index < count - 1; index++) {
        expect(party.guests[index].state() == NetworkLobbyState::Ready, "guest receives ready");
        for (std::uint32_t id = 1; id <= count; id++) {
            const auto* accepted = party.guests[index].sheet(PlayerId { id });
            expect(accepted != nullptr && *accepted == makeSheet(id), "guest receives full canonical roster");
        }
        expect(!party.guests[index].requestStart(), "guest cannot start party");
    }
    expect(party.guests[count - 2].sendChatMessage("Ready to leave the vault"), "last guest chat sent");
    party.poll();
    auto chat = party.host.takeChatMessage();
    expect(chat.has_value() && chat->playerId == PlayerId { static_cast<std::uint32_t>(count) }, "host attributes chat to last guest");
    for (std::size_t index = 0; index < count - 1; index++) {
        chat = party.guests[index].takeChatMessage();
        expect(chat.has_value() && chat->playerId == PlayerId { static_cast<std::uint32_t>(count) }
            && chat->text == "Ready to leave the vault", "chat relayed to every guest including sender");
        expect(!party.guests[index].takeChatMessage().has_value(), "chat echoed once");
    }
    expect(!party.host.sendChatMessage(std::string(65, 'x')), "oversized chat rejected");
    expect(!party.host.sendChatMessage("   "), "blank chat rejected");
    expect(party.host.sendChatMessage("Host ready"), "host chat sent");
    party.poll();
    for (std::size_t index = 0; index < count - 1; index++) {
        chat = party.guests[index].takeChatMessage();
        expect(chat.has_value() && chat->playerId == kHostPlayerId, "host chat reaches all peers");
    }
    expect(party.host.requestStart(), "host broadcasts start");
    party.poll();
    for (std::size_t index = 0; index < count - 1; index++) {
        expect(party.guests[index].startRequested(), "guest receives start");
    }
    expect(party.host.takeTransport(PlayerId { 2 }) != nullptr, "host hands off independent peer stream");
    expect(!party.host.takeTransport(PlayerId { 2 }), "stream handoff one-shot");
}

void testLateAttachAndMissingSheet()
{
    RosterNetworkLobby host;
    expect(host.startHost(SessionId { 42 }), "late admission host starts");
    expect(host.submitLocalSheet(makeSheet(1)) == CharacterLobbyError::None, "host sheet before admissions");
    std::array<RosterNetworkLobby, 3> guests;
    for (std::uint32_t id = 2; id <= 4; id++) {
        auto pair = createLoopbackTransportPair();
        expect(host.attachPeer(PlayerId { id }, std::move(pair.first)), "late guest admitted");
        expect(guests[id - 2].startGuest(SessionId { 42 }, PlayerId { id }, 4, std::move(pair.second)), "late guest starts");
        guests[id - 2].poll();
        expect(guests[id - 2].sheet(kHostPlayerId) != nullptr, "late guest receives existing sheet");
        if (id < 4) {
            expect(guests[id - 2].submitLocalSheet(makeSheet(id)) == CharacterLobbyError::None, "early guests submit");
            host.poll();
        }
    }
    expect(host.state() == NetworkLobbyState::Waiting && !host.requestStart(), "fourth missing sheet blocks readiness");
    auto duplicate = createLoopbackTransportPair();
    expect(!host.attachPeer(PlayerId { 2 }, std::move(duplicate.first)), "cannot replace admitted ID");
    expect(guests[2].submitLocalSheet(makeSheet(4)) == CharacterLobbyError::None, "last sheet completes roster");
    host.poll();
    for (auto& guest : guests) guest.poll();
    expect(host.state() == NetworkLobbyState::Ready, "late final sheet makes host ready");
    guests[1].stop();
    expect(!host.requestStart() && host.state() == NetworkLobbyState::Disconnected, "disconnected player blocks start before host poll");
}

void testHostRejectsPackets()
{
    Packet forgedSheet;
    encodeCharacterSheet(makeSheet(3), forgedSheet);
    std::array<Packet, 7> badPackets {
        message(1, forgedSheet), // Slot 2 impersonates slot 3.
        message(3, {}), // Guest supplies ready.
        message(4, {}), // Guest supplies start.
        message(5, { 0, 0, 0, 3, 0, 2, 'h', 'i' }), // Guest forges chat origin.
        message(5, { 0, 0, 0, 2, 0, 3, 'h', 'i' }), // Invalid chat length.
        message(1, forgedSheet, 3), // Sequence gap.
        message(1, forgedSheet, 2, SessionId { 43 }), // Wrong session.
    };
    for (const auto& packet : badPackets) {
        RosterNetworkLobby host;
        host.startHost(SessionId { 42 });
        auto pair = createLoopbackTransportPair();
        host.attachPeer(PlayerId { 2 }, std::move(pair.first));
        pair.second->send(packet);
        host.poll();
        expect(host.state() == NetworkLobbyState::Failed, "host rejects forged or malformed guest packet");
        expect(!pair.second->isConnected(), "host closes rejected stream");
    }
    RosterNetworkLobby host;
    host.startHost(SessionId { 42 });
    auto pair = createLoopbackTransportPair();
    host.attachPeer(PlayerId { 2 }, std::move(pair.first));
    Packet sheet;
    encodeCharacterSheet(makeSheet(2), sheet);
    auto packet = message(1, sheet);
    pair.second->send(packet);
    host.poll();
    expect(host.sheet(PlayerId { 2 }) != nullptr, "authentic sheet accepted");
    pair.second->send(packet);
    host.poll();
    expect(host.state() == NetworkLobbyState::Failed && host.error() == NetworkLobbyError::ProtocolError, "replayed stream sequence rejected");
}

void testGuestRejectsInvalidHostState()
{
    std::array<Packet, 4> packets { message(3, {}), message(4, {}), message(3, {}, 2, SessionId { 42 }, 3), message(5, { 0, 0, 0, 5, 0, 2, 'h', 'i' }) };
    for (const auto& packet : packets) {
        auto pair = createLoopbackTransportPair();
        RosterNetworkLobby guest;
        guest.startGuest(SessionId { 42 }, PlayerId { 2 }, 4, std::move(pair.second));
        pair.first->send(packet);
        guest.poll();
        expect(guest.state() == NetworkLobbyState::Failed, "guest rejects premature or malformed canonical state");
    }
}

void testMembershipLimits()
{
    RosterNetworkLobby lobby;
    expect(!lobby.startHost(SessionId { 42 }, 5), "fifth player unsupported");
    expect(!lobby.startHost(SessionId { 42 }, 1), "one-player network party unsupported");
    expect(!lobby.startHost(SessionId {}, 4), "zero session unsupported");
    CharacterLobby characterLobby;
    expect(characterLobby.setPlayers({ PlayerId { 1 }, PlayerId { 2 }, PlayerId { 3 }, PlayerId { 4 } }), "character lobby supports four IDs");
    expect(!characterLobby.setPlayers({ PlayerId { 1 }, PlayerId { 2 }, PlayerId { 2 } }), "duplicate roster IDs rejected");
    expect(!characterLobby.setPlayers({ PlayerId { 2 }, PlayerId { 3 } }), "character roster requires host");
    expect(!characterLobby.setPlayers({ PlayerId { 1 }, PlayerId { 5 } }), "character roster rejects fifth ID");
    Packet bytes;
    expect(encodeCharacterSheet(makeSheet(4), bytes) == CharacterLobbyError::None && decodeCharacterSheet(bytes), "fourth-player character sheet round-trips");
    expect(validateCharacterSheet(makeSheet(5)) == CharacterLobbyError::InvalidPlayerId, "fifth-player character sheet rejected");
}

void testChatLimitsAndPollFairness()
{
    RosterNetworkLobby host;
    host.startHost(SessionId { 42 });
    auto first = createLoopbackTransportPair();
    auto second = createLoopbackTransportPair();
    host.attachPeer(PlayerId { 2 }, std::move(first.first));
    host.attachPeer(PlayerId { 3 }, std::move(second.first));
    for (std::size_t index = 0; index <= kMaximumRosterPacketsPerPeerPoll; index++) {
        first.second->send(message(5, { 0, 0, 0, 2, 0, 2, 'h', 'i' }, index + 2));
    }
    second.second->send(message(5, { 0, 0, 0, 3, 0, 2, 'h', 'i' }));
    host.poll();
    for (std::size_t index = 0; index < kMaximumRosterPacketsPerPeerPoll; index++) {
        auto chat = host.takeChatMessage();
        expect(chat.has_value() && chat->playerId == PlayerId { 2 }, "one peer receives bounded poll work");
    }
    auto chat = host.takeChatMessage();
    expect(chat.has_value() && chat->playerId == PlayerId { 3 }, "busy peer does not prevent another peer's chat");
    expect(!host.takeChatMessage(), "busy stream leaves excess packet for next poll");
    host.poll();
    chat = host.takeChatMessage();
    expect(chat.has_value() && chat->playerId == PlayerId { 2 }, "next poll processes deferred packet");

    auto pair = createLoopbackTransportPair();
    RosterNetworkLobby guest;
    guest.startGuest(SessionId { 42 }, PlayerId { 2 }, 4, std::move(pair.second));
    for (std::size_t index = 0; index <= kMaximumQueuedRosterChatMessages; index++) {
        pair.first->send(message(5, { 0, 0, 0, 1, 0, 2, 'h', 'i' }, index + 2));
    }
    for (std::size_t index = 0; index <= kMaximumQueuedRosterChatMessages / kMaximumRosterPacketsPerPeerPoll; index++) guest.poll();
    expect(guest.state() == NetworkLobbyState::Failed && !pair.first->isConnected(), "undrained chat overflow closes lobby");
    std::size_t queued = 0;
    while (guest.takeChatMessage()) queued++;
    expect(queued == kMaximumQueuedRosterChatMessages, "received chat queue is capped");

    RosterNetworkLobby local;
    local.startHost(SessionId { 42 });
    for (std::size_t index = 0; index < kMaximumQueuedRosterChatMessages; index++) {
        expect(local.sendChatMessage("hi"), "host chat queues within cap");
    }
    expect(!local.sendChatMessage("hi") && local.state() == NetworkLobbyState::Failed, "local chat cannot exceed queue cap");
}

} // namespace

int main()
{
    for (std::size_t count = 2; count <= 4; count++) testCompleteParty(count);
    testLateAttachAndMissingSheet();
    testHostRejectsPackets();
    testGuestRejectsInvalidHostState();
    testMembershipLimits();
    testChatLimitsAndPollFairness();
    if (failures != 0) return 1;
    std::cout << "Roster network lobby tests passed\n";
    return 0;
}

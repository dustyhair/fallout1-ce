#include <chrono>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <thread>

#include "multiplayer/host_roster_bootstrap.h"

using namespace fallout::multiplayer;

namespace {

constexpr std::uint64_t kDigest = 0x1020304050607080ULL;
constexpr SessionId kSession { 77 };

void expect(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

bool runUntil(const std::function<void()>& poll, const std::function<bool()>& done)
{
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    do {
        poll();
        if (done()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}

Packet handshakePacket(const HandshakeMessage& message, std::uint64_t sequence = 1)
{
    ProtocolEnvelope envelope;
    envelope.sequence = sequence;
    expect(encodeHandshakeMessage(message, envelope) == HandshakeError::None, "handshake fixture encodes");
    Packet packet;
    expect(encodeEnvelope(envelope, packet) == ProtocolError::None, "envelope fixture encodes");
    return packet;
}

std::unique_ptr<Transport> connectTls(HostRosterBootstrap& host)
{
    auto client = connectTcp("127.0.0.1", host.port(), 5000, host.identity());
    expect(static_cast<bool>(client), "negative fixture connects");
    expect(runUntil([&] { host.poll(); client.transport->poll(); },
               [&] { return client.transport->peerIdentity().has_value(); }),
        "negative fixture authenticates host TLS identity");
    return std::move(client.transport);
}

void testInvalidOptionsAndPendingBound()
{
    expect(listenTcp(0, 0).error == TcpError::InvalidArgument, "zero listen backlog rejects");
    expect(listenTcp(0, 17).error == TcpError::InvalidArgument, "oversized listen backlog rejects");
    HostRosterBootstrap host;
    expect(!host.start(0, 0, kSession), "zero digest rejects");
    expect(!host.start(0, kDigest, {}), "zero session rejects");
    expect(!host.start(0, kDigest, kSession, 0), "unbounded handshake timeout rejects");
    expect(host.start(0, kDigest, kSession, 250), "bounded pending fixture listens");
    std::array<std::unique_ptr<Transport>, kMaximumRosterPendingConnections> stalled;
    for (auto& transport : stalled) {
        auto client = connectTcp("127.0.0.1", host.port());
        expect(static_cast<bool>(client), "stalled TLS client connects");
        transport = std::move(client.transport);
        host.poll();
    }
    host.poll();
    expect(host.pendingCount() == kMaximumRosterPendingConnections, "pending TLS streams have a fixed bound");
    expect(host.peers().empty(), "silent TLS clients reserve no player IDs");
    expect(runUntil([&] { host.poll(); }, [&] { return host.pendingCount() == 0; }),
        "stalled TLS streams expire");
    expect(host.lastAdmissionError() == HostRosterAdmissionError::TimedOut && host.isListening(),
        "stalled TLS timeout leaves listener available");

    NetworkLaunchOptions options;
    options.mode = NetworkLaunchMode::Join;
    options.address = "127.0.0.1";
    options.port = host.port();
    options.expectedHostIdentity = host.identity();
    NetworkBootstrap guest;
    expect(guest.start(options, kDigest, {}, 5000, 4), "valid guest joins after stalled streams expire");
    expect(runUntil([&] { host.poll(); guest.poll(); },
               [&] { return guest.state() == NetworkBootstrapState::Connected; }),
        "stalled streams do not block later valid admission");
    expect(guest.localPlayerId() == kGuestPlayerId, "stalled streams do not consume guest slot two");
}

void testSilentApplicationPeer()
{
    HostRosterBootstrap host;
    expect(host.start(0, kDigest, kSession, 250), "silent hello fixture listens");
    auto client = connectTls(host);
    expect(host.peers().empty(), "completed TLS alone reserves no player ID");
    expect(runUntil([&] { host.poll(); client->poll(); },
               [&] { return host.pendingCount() == 0; }),
        "authenticated transport without application hello expires");
    expect(host.lastAdmissionError() == HostRosterAdmissionError::TimedOut && host.isListening(),
        "silent application timeout affects only that stream");
}

void testSlotRetentionAndPeerIsolation()
{
    HostRosterBootstrap host;
    expect(host.start(0, kDigest, kSession), "slot retention fixture listens");
    auto silent = connectTls(host);
    NetworkLaunchOptions options;
    options.mode = NetworkLaunchMode::Join;
    options.address = "127.0.0.1";
    options.port = host.port();
    options.expectedHostIdentity = host.identity();
    std::array<NetworkBootstrap, 3> guests;
    for (std::size_t index = 0; index < guests.size(); index++) {
        expect(guests[index].start(options, kDigest, {}, 5000, 4), "guest joins alongside silent application peer");
        expect(runUntil([&] { host.poll(); guests[index].poll(); silent->poll(); },
                   [&] { return guests[index].state() == NetworkBootstrapState::Connected; }),
            "silent pending hello does not block other admissions");
        expect(guests[index].localPlayerId().value == index + 2, "valid guests get consecutive stable IDs");
    }
    guests[0].stop();
    expect(runUntil([&] { host.poll(); }, [&] { return !host.peers()[0].transportAvailable; }),
        "host observes first guest disconnection");
    auto handedOff = host.takePeer(PlayerId { 3 });
    expect(handedOff.has_value(), "second guest stream can be handed off");
    expect(!host.takePeer(PlayerId { 3 }).has_value(), "second guest stream cannot be handed off twice");
    expect(host.peers().size() == 3, "disconnect and handoff both retain their slots");

    NetworkBootstrap replacement;
    expect(replacement.start(options, kDigest, {}, 5000, 4), "new guest reaches retained full roster");
    expect(runUntil([&] { host.poll(); replacement.poll(); guests[2].poll(); handedOff->transport->poll(); },
               [&] { return replacement.state() == NetworkBootstrapState::Rejected; }),
        "new guest cannot steal disconnected or handed-off slots");
    expect(replacement.rejection() == HandshakeRejection::SessionFull,
        "retained roster reports full until explicit shutdown");
    expect(guests[2].state() == NetworkBootstrapState::Connected && handedOff->transport->isConnected(),
        "one disconnected guest leaves other streams connected");
    host.stop();
    expect(host.peers().empty() && !host.identity().has_value() && host.pendingCount() == 0,
        "shutdown clears reserved slots and pending admissions");
}

void testMalformedPeerAndReconnect()
{
    HostRosterBootstrap host;
    expect(host.start(0, kDigest, kSession), "malformed peer fixture listens");
    auto malformed = connectTls(host);
    expect(malformed->send(Packet { 1, 2, 3 }) == TransportSendResult::Sent, "malformed peer sends bytes");
    expect(runUntil([&] { host.poll(); malformed->poll(); },
               [&] { return host.lastAdmissionError() == HostRosterAdmissionError::ProtocolError; }),
        "malformed envelope fails only its admission");
    expect(host.isListening() && host.peers().empty(), "malformed envelope leaves all slots free");

    auto stale = connectTls(host);
    expect(stale->send(handshakePacket(HandshakeHello { kDigest }, 2)) == TransportSendResult::Sent,
        "stale handshake fixture sends");
    expect(runUntil([&] { host.poll(); stale->poll(); }, [&] { return host.pendingCount() == 0; }),
        "noninitial handshake sequence closes its stream");
    expect(host.lastAdmissionError() == HostRosterAdmissionError::ProtocolError && host.peers().empty(),
        "handshake sequence cannot reserve a player slot");

    auto reconnect = connectTls(host);
    ReconnectToken token;
    expect(generateReconnectToken(token), "reconnect fixture token generates");
    expect(reconnect->send(handshakePacket(ReconnectHello { kSession, kGuestPlayerId, token, {} }))
            == TransportSendResult::Sent,
        "reconnect fixture sends");
    std::optional<Packet> response;
    expect(runUntil([&] { host.poll(); response = reconnect->receive(); }, [&] { return response.has_value(); }),
        "unsupported reconnect gets a response");
    auto envelope = decodeEnvelope(*response);
    expect(static_cast<bool>(envelope), "reconnect rejection envelope decodes");
    auto message = decodeHandshakeMessage(envelope.envelope);
    auto rejection = std::get_if<HandshakeRejected>(&message.message);
    expect(message && rejection != nullptr && rejection->reason == HandshakeRejection::InvalidReconnect,
        "reconnect credential never becomes a new player admission");
    expect(host.isListening() && host.peers().empty(), "unsupported reconnect leaves session intact");
}

void testHostIdentityMismatch()
{
    HostRosterBootstrap host;
    expect(host.start(0, kDigest, kSession), "identity mismatch fixture listens");
    NetworkLaunchOptions options;
    options.mode = NetworkLaunchMode::Join;
    options.address = "127.0.0.1";
    options.port = host.port();
    options.expectedHostIdentity = host.identity();
    (*options.expectedHostIdentity)[0] ^= 1;
    NetworkBootstrap guest;
    expect(guest.start(options, kDigest, {}, 5000, 4), "mismatched pinned guest starts TLS");
    expect(runUntil([&] { host.poll(); guest.poll(); },
               [&] { return guest.state() == NetworkBootstrapState::Failed; }),
        "mismatched host fingerprint fails guest handshake");
    expect(guest.error() == NetworkBootstrapError::HostIdentityMismatch,
        "guest reports host authentication failure");
    expect(host.isListening() && host.peers().empty(), "mismatched pin never sends an admitted hello");
}

void testWelcomeBoundsAndTwoPlayerDefault()
{
    ReconnectToken token;
    expect(generateReconnectToken(token), "welcome fixture token generates");
    ProtocolEnvelope welcome;
    welcome.sequence = 1;
    expect(encodeHandshakeMessage(HandshakeWelcome { kSession, PlayerId { 5 }, token }, welcome)
            == HandshakeError::InvalidPlayerId,
        "welcome encoder bounds player IDs at four");
    expect(encodeHandshakeMessage(HandshakeWelcome { kSession, PlayerId { 4 }, token }, welcome)
            == HandshakeError::None,
        "welcome encoder admits player four");
    welcome.payload[7] = 5;
    expect(decodeHandshakeMessage(welcome).error == HandshakeError::InvalidPlayerId,
        "welcome decoder bounds player IDs at four");

    auto listener = listenTcp(0);
    expect(static_cast<bool>(listener), "two-player default fixture listens");
    NetworkLaunchOptions options;
    options.mode = NetworkLaunchMode::Join;
    options.address = "127.0.0.1";
    options.port = listener.listener->port();
    options.expectedHostIdentity = listener.listener->identity();
    NetworkBootstrap guest;
    expect(!guest.start(options, kDigest, {}, 5000, 5), "join rejects unsupported roster size");
    expect(guest.start(options, kDigest), "default guest starts with two-player bound");
    std::unique_ptr<Transport> server;
    std::optional<Packet> hello;
    expect(runUntil([&] {
        if (server == nullptr) server = listener.listener->accept();
        guest.poll();
        if (server != nullptr) hello = server->receive();
    }, [&] { return hello.has_value(); }), "default guest sends hello");
    expect(server->send(handshakePacket(HandshakeWelcome { kSession, PlayerId { 3 }, token }))
            == TransportSendResult::Sent,
        "mock server sends third-player welcome");
    expect(runUntil([&] { server->poll(); guest.poll(); },
               [&] { return guest.state() == NetworkBootstrapState::Failed; }),
        "native default guest rejects third-player assignment");
    expect(guest.error() == NetworkBootstrapError::UnexpectedHandshake,
        "native guest preserves explicit two-player bound");
}

HandshakeMessage receiveHandshake(HostRosterBootstrap& host, Transport& guest)
{
    std::optional<Packet> packet;
    expect(runUntil([&] { host.poll(); packet = guest.receive(); }, [&] { return packet.has_value(); }),
        "reconnect handshake response arrives");
    auto envelope = decodeEnvelope(*packet);
    expect(envelope && envelope.envelope.sequence == 1, "reconnect response preserves handshake envelope boundary");
    auto decoded = decodeHandshakeMessage(envelope.envelope);
    expect(static_cast<bool>(decoded), "reconnect response decodes");
    return decoded.message;
}

void testPinnedPerPeerReconnect()
{
    HostRosterBootstrap host;
    expect(host.start(0, kDigest, kSession), "reconnect roster fixture listens");
    NetworkLaunchOptions options;
    options.mode = NetworkLaunchMode::Join;
    options.address = "127.0.0.1";
    options.port = host.port();
    options.expectedHostIdentity = host.identity();
    std::array<NetworkBootstrap, 3> guests;
    std::vector<HostRosterPeerConnection> hostStreams;
    for (auto& guest : guests) {
        expect(guest.start(options, kDigest, {}, 5000, 4), "reconnect roster guest begins admission");
        expect(runUntil([&] { host.poll(); guest.poll(); },
                   [&] { return guest.state() == NetworkBootstrapState::Connected; }),
            "reconnect roster guest finishes admission");
        auto peer = host.takePeer(guest.localPlayerId());
        expect(peer.has_value(), "reconnect fixture hands off original stream");
        hostStreams.push_back(std::move(*peer));
    }
    expect(host.setLatestEvent(EventSequence { 9 }), "host supplies current authority cursor");
    expect(!host.setLatestEvent(EventSequence { 8 }), "authority cursor cannot move backward");

    auto liveSlot = connectTls(host);
    expect(liveSlot->send(handshakePacket(ReconnectHello { kSession, PlayerId { 4 }, guests[2].reconnectToken(), EventSequence { 7 } }))
            == TransportSendResult::Sent,
        "live slot credential sends reconnect request");
    auto response = receiveHandshake(host, *liveSlot);
    auto rejected = std::get_if<HandshakeRejected>(&response);
    expect(rejected != nullptr && rejected->reason == HandshakeRejection::InvalidReconnect,
        "a valid credential cannot replace a live reserved stream");
    liveSlot->close();

    hostStreams[2].transport->close();
    guests[2].stop();
    expect(host.markPeerDisconnected(PlayerId { 4 }), "gameplay explicitly opens disconnected fourth slot for recovery");
    auto wrongCredential = connectTls(host);
    expect(wrongCredential->send(handshakePacket(ReconnectHello { kSession, PlayerId { 4 }, guests[1].reconnectToken(), EventSequence { 7 } }))
            == TransportSendResult::Sent,
        "other guest attempts credential substitution");
    response = receiveHandshake(host, *wrongCredential);
    rejected = std::get_if<HandshakeRejected>(&response);
    expect(rejected != nullptr && rejected->reason == HandshakeRejection::InvalidReconnect,
        "third player's credential cannot recover fourth player's slot");
    wrongCredential->close();

    const ReconnectToken credential = hostStreams[2].reconnectToken;
    auto futureCursor = connectTls(host);
    expect(futureCursor->send(handshakePacket(ReconnectHello { kSession, PlayerId { 4 }, credential, EventSequence { 10 } }))
            == TransportSendResult::Sent,
        "future cursor reconnect fixture sends");
    response = receiveHandshake(host, *futureCursor);
    rejected = std::get_if<HandshakeRejected>(&response);
    expect(rejected != nullptr && rejected->reason == HandshakeRejection::InvalidReconnect,
        "valid credential cannot claim unproduced authority events");
    futureCursor->close();

    auto resumed = connectTls(host);
    expect(resumed->send(handshakePacket(ReconnectHello { kSession, PlayerId { 4 }, credential, EventSequence { 7 } }))
            == TransportSendResult::Sent,
        "fourth slot sends valid reconnect credential");
    response = receiveHandshake(host, *resumed);
    auto welcome = std::get_if<ReconnectWelcome>(&response);
    expect(welcome != nullptr && welcome->sessionId == kSession && welcome->latestEvent.value == 9,
        "valid fourth slot gets canonical authority boundary");
    auto accepted = host.takeReconnectPeer();
    expect(accepted.has_value() && accepted->playerId == PlayerId { 4 }
            && accepted->lastAppliedEvent.value == 7 && accepted->hostIdentity == *options.expectedHostIdentity
            && resumed->peerIdentity() == options.expectedHostIdentity
            && reconnectTokensEqual(accepted->reconnectToken, credential),
        "reconnect handoff preserves slot, credential, cursor and pinned host identity");
    expect(!host.takeReconnectPeer().has_value(), "reconnected stream hands off once");
    expect(hostStreams[0].transport->isConnected() && hostStreams[1].transport->isConnected()
            && host.peers().size() == 3,
        "fourth slot recovery preserves other live streams and reserved roster");
    expect(accepted->transport->send(Packet { 4, 9 }) == TransportSendResult::Sent,
        "reconnected fourth slot has an independent working stream");
    std::optional<Packet> application;
    expect(runUntil([&] { accepted->transport->poll(); application = resumed->receive(); },
               [&] { return application.has_value(); }) && *application == Packet({ 4, 9 }),
        "reconnected fourth slot carries application packets");
}

void testThreePlayerCapacityAndReconnect()
{
    HostRosterBootstrap host;
    expect(!host.start(0, kDigest, kSession, 5000, 5), "host refuses more than four total players");
    expect(host.start(0, kDigest, kSession, 5000, 3), "three-player host starts with two guest slots");
    NetworkLaunchOptions options;
    options.mode = NetworkLaunchMode::Join;
    options.address = "127.0.0.1";
    options.port = host.port();
    options.expectedHostIdentity = host.identity();
    std::array<NetworkBootstrap, 2> guests;
    for (std::size_t index = 0; index < guests.size(); index++) {
        expect(guests[index].start(options, kDigest, {}, 5000, 3), "guest joins explicit three-player bound");
        expect(runUntil([&] { host.poll(); guests[index].poll(); },
                   [&] { return guests[index].state() == NetworkBootstrapState::Connected; }),
            "three-player roster guest finishes admission");
        expect(guests[index].localPlayerId().value == index + 2, "three-player admission assigns only IDs two and three");
    }
    NetworkBootstrap extra;
    expect(extra.start(options, kDigest, {}, 5000, 3), "third guest reaches bounded three-player host");
    expect(runUntil([&] { host.poll(); extra.poll(); },
               [&] { return extra.state() == NetworkBootstrapState::Rejected; }),
        "three-player host rejects an extra guest");
    expect(extra.rejection() == HandshakeRejection::SessionFull && host.peers().size() == 2,
        "configured player limit controls actual reserved roster capacity");
    extra.stop();
    auto peer = host.takePeer(PlayerId { 3 });
    expect(peer.has_value(), "third player's original stream hands off");
    peer->transport->close();
    guests[1].stop();
    expect(host.markPeerDisconnected(PlayerId { 3 }) && host.setLatestEvent(EventSequence { 1 }),
        "third slot can reconnect inside configured three-player session");
    auto resumed = connectTls(host);
    expect(resumed->send(handshakePacket(ReconnectHello { kSession, PlayerId { 3 }, peer->reconnectToken, {} }))
            == TransportSendResult::Sent,
        "third player sends valid reconnect credential");
    auto response = receiveHandshake(host, *resumed);
    expect(std::holds_alternative<ReconnectWelcome>(response), "third player reconnect handshake welcomes");
    auto accepted = host.takeReconnectPeer();
    expect(accepted.has_value() && accepted->playerId == PlayerId { 3 }
            && accepted->hostIdentity == *host.identity() && host.peers().size() == 2,
        "third-slot recovery preserves configured capacity and host identity");
}

} // namespace

int main()
{
    try {
        testInvalidOptionsAndPendingBound();
        testSilentApplicationPeer();
        testSlotRetentionAndPeerIsolation();
        testMalformedPeerAndReconnect();
        testHostIdentityMismatch();
        testWelcomeBoundsAndTwoPlayerDefault();
        testPinnedPerPeerReconnect();
        testThreePlayerCapacityAndReconnect();
        std::cout << "Host roster bootstrap tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Host roster bootstrap test failed: " << error.what() << '\n';
        return 1;
    }
}

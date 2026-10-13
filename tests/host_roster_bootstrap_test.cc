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
        std::cout << "Host roster bootstrap tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Host roster bootstrap test failed: " << error.what() << '\n';
        return 1;
    }
}

#include <algorithm>
#include <array>
#include <chrono>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <thread>

#include "multiplayer/gameplay_wire.h"
#include "multiplayer/initial_world_clock.h"
#include "multiplayer/combat_turn_controller.h"
#include "multiplayer/dialogue_vote_controller.h"
#include "multiplayer/host_roster_bootstrap.h"
#include "multiplayer/roster_network_lobby.h"

using namespace fallout::multiplayer;

namespace {

void expect(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

bool waitUntil(const std::function<void()>& poll, const std::function<bool()>& done)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    do {
        poll();
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    } while (std::chrono::steady_clock::now() < deadline);
    return false;
}

CharacterCreationSheet character(PlayerId id)
{
    CharacterCreationSheet result;
    result.playerId = id;
    result.name = "Player " + std::to_string(id.value);
    result.primaryStats = { 5, 5, 5, 5, 5, 5, 10 };
    result.taggedSkills = { fallout::SKILL_SMALL_GUNS, fallout::SKILL_FIRST_AID, fallout::SKILL_SPEECH };
    return result;
}

struct Party {
    SessionId session { 987654321 };
    HostRosterBootstrap admission;
    std::array<NetworkBootstrap, 3> joining;
    RosterNetworkLobby pregameHost;
    std::array<RosterNetworkLobby, 3> pregameGuests;
    NetworkLobby host;
    std::array<NetworkLobby, 3> guests;
    std::array<Transport*, 3> guestWires {};

    explicit Party(bool queueChatAtHandoff = false)
    {
        constexpr std::uint64_t digest = 7654321;
        expect(admission.start(0, digest, session), "real TLS gameplay admission listens");
        NetworkLaunchOptions options;
        options.mode = NetworkLaunchMode::Join;
        options.address = "127.0.0.1";
        options.port = admission.port();
        options.expectedHostIdentity = admission.identity();
        for (auto& guest : joining) {
            expect(guest.start(options, digest, {}, 5000, 4), "guest begins pinned TLS admission");
            admission.poll();
        }
        expect(waitUntil([&] {
            admission.poll();
            for (auto& guest : joining) guest.poll();
        }, [&] {
            for (auto& guest : joining) if (guest.state() != NetworkBootstrapState::Connected) return false;
            return true;
        }), "all guests admitted over independent TLS streams");
        expect(pregameHost.startHost(session, 4), "canonical pregame host starts");
        expect(pregameHost.submitLocalSheet(character(kHostPlayerId)) == CharacterLobbyError::None,
            "pregame host submits canonical character");
        for (std::size_t index = 0; index < joining.size(); index++) {
            PlayerId id = joining[index].localPlayerId();
            auto peer = admission.takePeer(id);
            expect(peer.has_value() && pregameHost.attachPeer(id, std::move(peer->transport)),
                "pregame host attaches admitted stream");
            expect(pregameGuests[index].startGuest(session, id, 4, joining[index].takeTransport()),
                "pregame guest attaches admitted stream");
            expect(pregameGuests[index].submitLocalSheet(character(id)) == CharacterLobbyError::None,
                "pregame guest submits its canonical character");
        }
        auto pollPregame = [&] {
            pregameHost.poll();
            for (auto& guest : pregameGuests) guest.poll();
        };
        expect(waitUntil(pollPregame, [&] {
            if (pregameHost.state() != NetworkLobbyState::Ready) return false;
            for (auto& guest : pregameGuests) if (guest.state() != NetworkLobbyState::Ready) return false;
            return true;
        }), "canonical four-player pregame becomes ready");
        if (queueChatAtHandoff)
            expect(pregameGuests[2].sendChatMessage("Chat before host start"), "guest queues chat at gameplay handoff boundary");
        expect(pregameHost.requestStart(), "pregame host broadcasts start");
        expect(waitUntil(pollPregame, [&] {
            for (auto& guest : pregameGuests) if (!guest.startRequested()) return false;
            return true;
        }), "every guest consumes pregame start before gameplay handoff");

        std::vector<CharacterCreationSheet> sheets;
        std::vector<NetworkPeerStream> streams;
        for (std::uint32_t id = 1; id <= 4; id++) sheets.push_back(*pregameHost.sheet(PlayerId { id }));
        for (std::size_t index = 0; index < joining.size(); index++) {
            auto peer = pregameHost.takePeerStream(joining[index].localPlayerId());
            auto server = pregameGuests[index].takePeerStream(kHostPlayerId);
            expect(peer.has_value() && server.has_value(), "pregame handoff preserves stream metadata");
            expect(peer->nextSendSequence > 2 && server->nextReceiveSequence == peer->nextSendSequence,
                "pregame envelope counters continue into gameplay");
            guestWires[index] = server->transport.get();
            expect(guests[index].startRosterGuest(session, joining[index].localPlayerId(), sheets, std::move(*server)),
                "gameplay guest starts from canonical roster and existing stream");
            streams.push_back(std::move(*peer));
        }
        expect(host.startRosterHost(session, sheets, std::move(streams)),
            "gameplay host starts with three independent admitted streams");
    }

    void poll()
    {
        host.poll();
        for (auto& guest : guests) guest.poll();
    }

    NetworkLobby& guest(PlayerId id)
    {
        for (auto& value : guests) if (value.localPlayerId() == id) return value;
        throw std::runtime_error("guest ID missing from fixture");
    }

    Transport& wire(PlayerId id)
    {
        for (std::size_t index = 0; index < guests.size(); index++)
            if (guests[index].localPlayerId() == id) return *guestWires[index];
        throw std::runtime_error("guest wire missing from fixture");
    }

    WorldSnapshot checkpoint() const
    {
        WorldSnapshot snapshot;
        snapshot.phase = SessionPhase::Exploration;
        snapshot.phaseRevision = 1;
        snapshot.mapId = 0;
        snapshot.lastIncludedEvent = host.latestAuthoritativeEvent();
        for (std::uint32_t id = 1; id <= 4; id++) {
            ActorSnapshot actor;
            actor.entityId = EntityId { id };
            actor.ownerId = PlayerId { id };
            actor.tile = 20000 + static_cast<int>(id);
            actor.elevation = 0;
            actor.rotation = 0;
            actor.hitPoints = 30;
            actor.fid = 0x01000000;
            actor.name = "Saved character " + std::to_string(id);
            snapshot.actors.push_back(actor);
        }
        return snapshot;
    }
};

void reattachGuest(Party& party, PlayerId playerId, EventSequence lastApplied)
{
    auto& guest = party.guest(playerId);
    expect(party.admission.markPeerDisconnected(playerId)
            && party.admission.setLatestEvent(party.host.latestAuthoritativeEvent()),
        "gameplay exposes the disconnected reconnecting slot and current journal cursor to admission");
    ReconnectToken credential;
    for (const auto& admitted : party.joining)
        if (admitted.localPlayerId() == playerId) credential = admitted.reconnectToken();
    auto resumed = connectTcp("127.0.0.1", party.admission.port(), 5000, party.admission.identity());
    expect(static_cast<bool>(resumed), "reconnecting guest reconnects to the same pinned TLS listener");
    ProtocolEnvelope reconnectHello;
    reconnectHello.sequence = 1;
    expect(encodeHandshakeMessage(ReconnectHello { party.session, playerId, credential, lastApplied }, reconnectHello)
            == HandshakeError::None,
        "reconnecting guest reconnect credential encodes");
    Packet handshake;
    expect(encodeEnvelope(reconnectHello, handshake) == ProtocolError::None
            && resumed.transport->send(std::move(handshake)) == TransportSendResult::Sent,
        "reconnecting guest sends authenticated reconnect credential");
    std::optional<Packet> response;
    expect(waitUntil([&] { party.admission.poll(); response = resumed.transport->receive(); },
               [&] { return response.has_value(); }), "same-host TLS reconnect returns handshake response");
    auto envelope = decodeEnvelope(*response);
    expect(static_cast<bool>(envelope), "reconnect welcome envelope decodes");
    auto welcomeMessage = decodeHandshakeMessage(envelope.envelope);
    auto welcome = std::get_if<ReconnectWelcome>(&welcomeMessage.message);
    expect(welcomeMessage && welcome != nullptr && welcome->sessionId == party.session
            && welcome->latestEvent == party.host.latestAuthoritativeEvent() && resumed.transport->peerIdentity() == party.admission.identity(),
        "reconnect authenticates the original host and canonical event boundary");
    auto accepted = party.admission.takeReconnectPeer();
    expect(accepted.has_value() && accepted->playerId == playerId && accepted->lastAppliedEvent == lastApplied,
        "same-host admission retains reconnecting slot and its applied cursor");
    expect(party.host.reattachPeerTransport(NetworkPeerStream { playerId, std::move(accepted->transport) }),
        "host attaches authenticated replacement to the reconnecting slot only");
    expect(guest.reattachTransport(std::move(resumed.transport)), "reconnecting guest resends its retained intent");
    expect(guest.beginReconnectRecovery(lastApplied)
            && party.host.queueRecovery(playerId, lastApplied),
        "reconnecting guest recovery is tagged with its own applied cursor");
}

void applyEvents(Party& party, std::uint64_t last, std::array<std::uint64_t, 3>& applied)
{
    expect(waitUntil([&] {
        party.poll();
        for (std::size_t index = 0; index < party.guests.size(); index++) {
            while (auto event = party.guests[index].takePeerEvent()) {
                expect(event->sequence.value == applied[index] + 1, "each guest sees one canonical event sequence");
                expect(party.guests[index].confirmPeerEventApplied(event->sequence), "guest acknowledges canonical event application");
                applied[index] = event->sequence.value;
            }
        }
    }, [&] {
        for (auto sequence : applied) if (sequence != last) return false;
        return true;
    }), "all guests apply the same host event sequence");
}

void testInitialClockKeepsLoadedDeadlines()
{
    InitialWorldClock clock;
    clock.freeze(1000);
    CombatTurnState saved;
    saved.revision = 7;
    saved.round = 2;
    saved.remainingMilliseconds = 12500;
    saved.initiative = { { EntityId { 3 }, PlayerId { 3 } } };
    CombatTurnController turns;
    expect(turns.restore(saved, clock.now(1000)), "saved native turn restores on frozen loading clock");
    DialogueVoteController votes;
    expect(votes.begin(1, PlayerId { 3 }, kHostPlayerId, { kHostPlayerId, PlayerId { 3 } }, 2,
        DialogueVotingPolicy::TalkerDecides, clock.now(1000) + 12500), "dialogue clock control begins");
    expect(turns.snapshot(clock.now(181000)).remainingMilliseconds == 12500
        && turns.expirePlayerTurn(PlayerId { 3 }, EntityId { 3 }, 7, clock.now(181000)) == CombatTurnResult::NotExpired
        && !votes.resolve(clock.now(181000)), "three-minute initial load consumes no combat or dialogue deadline");
    clock.resume(181000);
    expect(turns.snapshot(clock.now(186000)).remainingMilliseconds == 7500,
        "resumed native turn keeps its full saved remaining duration");
    expect(turns.expirePlayerTurn(PlayerId { 3 }, EntityId { 3 }, 7, clock.now(193500)) == CombatTurnResult::Accepted,
        "native timeout resumes after the retained duration");
    clock.reset();
    expect(clock.now(200000) == 200000, "cancel or new world removes prior loading offset");
    clock.freeze(200000);
    clock.resume(200100);
    clock.resume(200200);
    expect(clock.now(200300) == 200200, "release is idempotent and later reconnect time keeps advancing");
}

void testInitialCheckpointReadinessPerStream()
{
    Party party;
    for (std::uint32_t id = 2; id <= 4; ++id)
        expect(!party.host.peerInitialCheckpointApplied(PlayerId { id }), "TLS admission alone does not establish native readiness");
    auto& third = party.guest(PlayerId { 3 });
    expect(third.confirmSnapshotApplied({}) && third.sendChatMessage("after unpublished zero ACK"),
        "client queues raw zero boundary before any publication");
    expect(waitUntil([&] { party.poll(); }, [&] { return party.host.takeChatMessage().has_value(); }),
        "host drains unpublished zero ACK before its following chat");
    expect(!party.host.peerInitialCheckpointApplied(PlayerId { 3 }), "unpublished zero ACK cannot establish readiness");
    auto snapshot = party.checkpoint();
    expect(party.host.sendAuthoritativeState(snapshot), "host queues first complete checkpoint on each stream");
    std::array<bool, 3> received {};
    expect(waitUntil([&] {
        party.poll();
        for (std::size_t n = 0; n < party.guests.size(); ++n)
            if (party.guests[n].takeAuthoritativeState()) received[n] = true;
    }, [&] { return std::all_of(received.begin(), received.end(), [](bool v) { return v; }); }),
        "all four-actor initial checkpoints arrive independently");
    expect(!party.host.peerInitialCheckpointApplied(PlayerId { 3 }), "publication does not reuse old zero ACK");
    for (std::uint32_t id : { 2, 4, 3 }) {
        expect(party.guest(PlayerId { id }).confirmSnapshotApplied({}), "native client confirms its own zero checkpoint");
        expect(waitUntil([&] { party.poll(); }, [&] { return party.host.peerInitialCheckpointApplied(PlayerId { id }); }),
            "authenticated applied zero ACK establishes only its stream readiness");
        if (id != 3) expect(!party.host.peerInitialCheckpointApplied(PlayerId { 3 }), "other players cannot satisfy late third player");
    }
    expect(party.host.sendLocalFacing(1), "ready roster advances monotonic application cursor");
    std::array<std::uint64_t, 3> applied {};
    applyEvents(party, 1, applied);
    expect(waitUntil([&] { party.poll(); }, [&] { return party.host.acknowledgedEvent(PlayerId { 4 }).value == 1; }),
        "fourth player applies nonzero cursor before reconnect");
    expect(party.guest(PlayerId { 4 }).disconnectForReconnect(), "ready fourth player disconnects cleanly");
    expect(waitUntil([&] { party.poll(); }, [&] { return !party.host.peerConnected(PlayerId { 4 }); }), "host detects fourth stream close");
    reattachGuest(party, PlayerId { 4 }, EventSequence { 1 });
    expect(!party.host.peerInitialCheckpointApplied(PlayerId { 4 })
        && party.host.acknowledgedEvent(PlayerId { 4 }).value == 1
        && party.host.peerInitialCheckpointApplied(PlayerId { 2 }),
        "replacement stream resets only readiness while preserving all monotonic ACK cursors");
    snapshot = party.checkpoint();
    expect(party.host.sendRecovery(PlayerId { 4 }, EventSequence { 1 }, snapshot), "replacement receives its own strict checkpoint");
    std::optional<WorldSnapshot> recovered;
    expect(waitUntil([&] { party.poll(); if (!recovered) recovered = party.guest(PlayerId { 4 }).takePeerSnapshot(); },
        [&] { return recovered.has_value() && !party.guest(PlayerId { 4 }).recoveryInProgress(); }), "replacement recovery arrives");
    expect(party.guest(PlayerId { 4 }).confirmSnapshotApplied(recovered->lastIncludedEvent), "replacement applies current checkpoint");
    expect(waitUntil([&] { party.poll(); }, [&] { return party.host.peerInitialCheckpointApplied(PlayerId { 4 }); }),
        "only replacement's own applied checkpoint renews readiness");
}

void testCommandsEventsCheckpointsAndTargetedRecovery()
{
    Party party;
    for (auto& guest : party.guests) expect(guest.sendLocalFacing(static_cast<int>(guest.localPlayerId().value)),
        "each guest submits its first independent command sequence");
    std::vector<GameCommand> commands;
    expect(waitUntil([&] {
        party.poll();
        while (auto command = party.host.takePeerCommand()) commands.push_back(std::move(*command));
    }, [&] { return commands.size() == 3; }), "host receives commands from all three authenticated streams");
    for (const auto& command : commands) {
        expect(command.sequence.value == 1 && command.actorId.value == command.playerId.value,
            "same command number belongs to independent players");
        AuthoritativeCommandResult outcome;
        outcome.result = { command.sequence, CommandStatus::Accepted, CommandRejection::None, {}, 0 };
        outcome.event = GameEvent { {}, command.sequence,
            ActorFacingChangedEvent { command.actorId, std::get<FaceCommand>(command.payload).rotation } };
        expect(party.host.sendCommandOutcome(command.playerId, std::move(outcome)),
            "host targets result to command origin and broadcasts effect");
    }
    std::array<bool, 3> results {};
    expect(waitUntil([&] {
        party.poll();
        for (std::size_t index = 0; index < party.guests.size(); index++) {
            if (auto result = party.guests[index].takeCommandResult()) {
                expect(!results[index] && result->commandSequence.value == 1,
                    "guest receives exactly its own command result");
                results[index] = true;
            }
        }
    }, [&] { return results[0] && results[1] && results[2]; }), "all origins receive independent results");
    std::array<std::uint64_t, 3> applied {};
    applyEvents(party, 3, applied);
    expect(party.host.sendLocalFacing(1), "host local command broadcasts to all guest streams");
    applyEvents(party, 4, applied);
    expect(waitUntil([&] { party.poll(); }, [&] {
        for (std::uint32_t id = 2; id <= 4; id++)
            if (party.host.acknowledgedEvent(PlayerId { id }).value != 4) return false;
        return true;
    }), "host tracks application cursor separately for each guest");

    WorldSnapshot snapshot = party.checkpoint();
    expect(party.host.sendAuthoritativeState(snapshot), "complete four-player checkpoint broadcasts");
    std::array<bool, 3> checkpoints {};
    expect(waitUntil([&] {
        party.poll();
        for (std::size_t index = 0; index < party.guests.size(); index++) {
            if (auto state = party.guests[index].takeAuthoritativeState()) {
                expect(state->actors.size() == 4 && state->lastIncludedEvent.value == 4,
                    "each checkpoint contains the complete four-player roster");
                expect(party.guests[index].confirmSnapshotApplied(state->lastIncludedEvent),
                    "each guest independently acknowledges checkpoint application");
                checkpoints[index] = true;
            }
        }
    }, [&] { return checkpoints[0] && checkpoints[1] && checkpoints[2]; }), "every guest receives complete checkpoint");

    expect(party.guest(PlayerId { 3 }).requestRecovery(EventSequence { 4 }), "one guest requests recovery");
    std::optional<PeerRecoveryRequest> request;
    expect(waitUntil([&] { party.poll(); request = party.host.takePeerRecoveryRequest(); },
               [&] { return request.has_value(); }), "recovery retains requesting peer identity");
    expect(request->playerId == PlayerId { 3 } && request->lastApplied.value == 4,
        "recovery cursor is attributed to its authenticated stream");
    expect(party.host.sendRecovery(request->playerId, request->lastApplied, snapshot),
        "recovery completion targets only the requesting guest");
    expect(waitUntil([&] { party.poll(); }, [&] { return !party.guest(PlayerId { 3 }).recoveryInProgress(); }),
        "targeted recovery completes without disturbing other streams");
    for (auto& guest : party.guests) expect(guest.state() == NetworkLobbyState::Ready, "unrequested recovery completion reaches no other guest");

    WorldSnapshot presentation = party.checkpoint();
    presentation.phase = SessionPhase::Ending;
    presentation.phaseRevision = 9;
    presentation.story.active = true;
    presentation.story.revision = 42;
    expect(party.host.sendAuthoritativeState(presentation), "host publishes story and ending revisions before confirmations");
    for (auto& guest : party.guests) {
        expect(guest.confirmStoryPresentationCompleted(42), "every player acknowledges presentation");
        expect(guest.confirmSessionEndingApplied(9), "every player acknowledges ending");
    }
    std::vector<StoryPresentationCompletion> stories;
    expect(waitUntil([&] {
        party.poll();
        while (auto story = party.host.takeStoryPresentationCompleted()) stories.push_back(*story);
    }, [&] { return stories.size() == 3 && party.host.acknowledgedEndingPhaseRevision() == 9; }),
        "presentation and ending acknowledgements keep each source identity");
    for (std::uint32_t id = 2; id <= 4; id++) expect(party.host.acknowledgedEndingPhaseRevision(PlayerId { id }) == 9,
        "ending acknowledgement is tracked per guest");

    expect(party.guest(PlayerId { 2 }).disconnectForReconnect(), "one guest disconnects independently");
    expect(waitUntil([&] { party.poll(); }, [&] { return !party.host.peerConnected(PlayerId { 2 }); }),
        "host observes that guest disconnection");
    expect(party.host.state() == NetworkLobbyState::Ready && party.host.connectedPeerIds().size() == 2,
        "independent disconnect leaves host and remaining guests ready");
    expect(party.host.sendLocalFacing(2), "host continues authority after one guest disconnects");
    for (std::uint32_t id = 3; id <= 4; id++) {
        std::optional<GameEvent> event;
        expect(waitUntil([&] { party.poll(); event = party.guest(PlayerId { id }).takePeerEvent(); },
                   [&] { return event.has_value(); }), "remaining guest receives continued authority");
        expect(event->sequence.value == 5, "disconnect preserves shared canonical event sequence");
    }
    expect(party.host.replayAfter(EventSequence {}).events.size() == 5,
        "disconnected guest does not discard shared recovery journal");
}

void sendSpoof(Party& party, PlayerId source, PlayerId claimed, EntityId actor)
{
    GameCommand command { CommandSequence { 1 }, claimed, actor, SessionPhase::Exploration, 1, FaceCommand { 1 } };
    ProtocolEnvelope envelope;
    envelope.sessionId = party.session;
    envelope.sequence = party.guest(source).nextSendSequence();
    expect(encodeGameCommand(command, envelope) == GameplayWireError::None, "spoof fixture command encodes");
    Packet packet;
    expect(encodeEnvelope(envelope, packet) == ProtocolError::None, "spoof fixture envelope encodes");
    expect(party.wire(source).send(std::move(packet)) == TransportSendResult::Sent, "spoof fixture sends on assigned stream");
    expect(waitUntil([&] { party.poll(); }, [&] { return !party.host.peerConnected(source); }),
        "spoof closes only the offending stream");
    expect(party.host.state() == NetworkLobbyState::Ready && !party.host.takePeerCommand().has_value(),
        "spoof never enters authority command queue");
    expect(party.host.connectedPeerIds().size() == 2, "spoof leaves other player streams connected");
}

void testSourceAndActorAuthentication()
{
    Party falsePlayer;
    sendSpoof(falsePlayer, PlayerId { 3 }, PlayerId { 4 }, EntityId { 4 });
    Party falseActor;
    sendSpoof(falseActor, PlayerId { 3 }, PlayerId { 3 }, EntityId { 4 });
    Party mapped;
    for (std::uint32_t id = 1; id <= 4; id++) {
        expect(mapped.host.setPlayerActor(PlayerId { id }, EntityId { id + 10 }), "host binds native actor identity");
        for (auto& guest : mapped.guests)
            expect(guest.setPlayerActor(PlayerId { id }, EntityId { id + 10 }), "guest binds native actor identity");
    }
    expect(mapped.guest(PlayerId { 4 }).sendLocalFacing(1), "fourth player uses its bound native actor");
    std::optional<GameCommand> command;
    expect(waitUntil([&] { mapped.poll(); command = mapped.host.takePeerCommand(); },
               [&] { return command.has_value(); }), "bound native actor passes stream authentication");
    expect(command->playerId == PlayerId { 4 } && command->actorId == EntityId { 14 },
        "seat identity and native actor identity are independently retained");
    AuthoritativeCommandResult outcome;
    outcome.result = { command->sequence, CommandStatus::Accepted, CommandRejection::None, {}, 0 };
    outcome.event = GameEvent { {}, command->sequence, ActorFacingChangedEvent { command->actorId, 1 } };
    expect(mapped.host.sendCommandOutcome(PlayerId { 4 }, std::move(outcome)), "bound actor effect broadcasts canonically");
    std::array<std::uint64_t, 3> applied {};
    applyEvents(mapped, 1, applied);
}

void testAcknowledgementSpoofAndCommandQueueBounds()
{
    Party falseAcknowledgement;
    expect(falseAcknowledgement.host.sendLocalFacing(1), "ACK spoof fixture produces authority event");
    ProtocolEnvelope spoof;
    spoof.kind = MessageKind::Snapshot;
    spoof.sessionId = falseAcknowledgement.session;
    spoof.sequence = falseAcknowledgement.guest(PlayerId { 3 }).nextSendSequence();
    spoof.payload = { 0, 4, 4, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 1 };
    Packet packet;
    expect(encodeEnvelope(spoof, packet) == ProtocolError::None
        && falseAcknowledgement.wire(PlayerId { 3 }).send(std::move(packet)) == TransportSendResult::Sent,
        "third guest sends an ACK claiming fourth guest identity");
    expect(waitUntil([&] { falseAcknowledgement.poll(); },
               [&] { return !falseAcknowledgement.host.peerConnected(PlayerId { 3 }); }),
        "ACK impersonation closes only the offending stream");
    expect(falseAcknowledgement.host.acknowledgedEvent(PlayerId { 4 }).value == 0
            && falseAcknowledgement.host.state() == NetworkLobbyState::Ready
            && falseAcknowledgement.host.connectedPeerIds().size() == 2,
        "ACK impersonation cannot advance another guest's application cursor");

    Party flooded;
    expect(flooded.guest(PlayerId { 2 }).sendLocalFacing(1), "honest guest queues a command alongside flooding peer");
    const auto firstSequence = flooded.guest(PlayerId { 3 }).nextSendSequence();
    for (std::uint64_t index = 0; index < 65; index++) {
        GameCommand command { CommandSequence { index + 1 }, PlayerId { 3 }, EntityId { 3 },
            SessionPhase::Exploration, 1, FaceCommand { 1 } };
        ProtocolEnvelope envelope;
        envelope.sessionId = flooded.session;
        envelope.sequence = firstSequence + index;
        expect(encodeGameCommand(command, envelope) == GameplayWireError::None, "flooding command encodes");
        expect(encodeEnvelope(envelope, packet) == ProtocolError::None
                && flooded.wire(PlayerId { 3 }).send(std::move(packet)) == TransportSendResult::Sent,
            "flooding peer submits bounded command fixture");
    }
    expect(waitUntil([&] { flooded.poll(); }, [&] { return !flooded.host.peerConnected(PlayerId { 3 }); }),
        "per-peer pending command overflow closes flooding stream");
    std::size_t honest = 0;
    std::size_t malicious = 0;
    while (auto command = flooded.host.takePeerCommand()) {
        if (command->playerId == PlayerId { 2 }) honest++;
        else if (command->playerId == PlayerId { 3 }) malicious++;
    }
    expect(honest == 1 && malicious == 0 && flooded.host.connectedPeerIds().size() == 2
            && flooded.host.peerError(PlayerId { 3 }) == NetworkLobbyError::UnexpectedMessage,
        "closing an overflowing peer discards only its queued intents and preserves healthy guests");
}

void testRosterCredentials()
{
    ReconnectTokenRegistry registry(SessionId { 99 });
    std::array<ReconnectToken, 4> tokens;
    for (std::uint32_t id = 1; id <= 4; id++) {
        expect(generateReconnectToken(tokens[id - 1]), "roster reconnect token generates");
        expect(registry.install(PlayerId { id }, tokens[id - 1]) == ReconnectTokenError::None,
            "all four reserved player IDs accept reconnect credentials");
        expect(registry.validate(SessionId { 99 }, PlayerId { id }, tokens[id - 1]),
            "credential authenticates its reserved player ID");
    }
    expect(!registry.validate(SessionId { 99 }, PlayerId { 3 }, tokens[3])
        && !registry.validate(SessionId { 99 }, PlayerId { 4 }, tokens[2]),
        "third and fourth player credentials cannot claim each other's slots");
    expect(!registry.validate(SessionId { 100 }, PlayerId { 4 }, tokens[3]),
        "player credential cannot cross session boundary");
    expect(registry.install(PlayerId { 5 }, tokens[0]) == ReconnectTokenError::InvalidPlayer,
        "credential registry stays bounded at four players");
}

void testPregameChatHandoff()
{
    Party party(true);
    std::array<std::optional<LobbyChatMessage>, 4> messages;
    expect(waitUntil([&] {
        party.poll();
        if (!messages[0]) messages[0] = party.host.takeChatMessage();
        for (std::size_t index = 0; index < party.guests.size(); index++)
            if (!messages[index + 1]) messages[index + 1] = party.guests[index].takeChatMessage();
    }, [&] {
        for (const auto& message : messages) if (!message.has_value()) return false;
        return true;
    }), "chat queued before start crosses handoff and reaches every gameplay stream");
    for (const auto& message : messages)
        expect(message->playerId == party.guests[2].localPlayerId() && message->text == "Chat before host start",
            "handoff chat retains authenticated source and text");
    expect(party.host.state() == NetworkLobbyState::Ready && party.host.connectedPeerIds().size() == 3,
        "queued pregame chat does not disconnect a valid guest");
}

void testTargetedCompleteSnapshotRecovery()
{
    for (std::uint32_t requester = 2; requester <= 4; ++requester) {
        Party party;
        const PlayerId recovering { requester };
        GameEvent equipment;
        equipment.causedBy = CommandSequence { 1 };
        equipment.payload = EquipmentChangedEvent { EntityId { 4 } };
        expect(party.host.publishDeferredEvent(equipment), "native equipment effect creates snapshot-required recovery history");
        expect(party.guest(recovering).requestRecovery(EventSequence {}), "canonical guest requests missing native effect recovery");
        std::optional<PeerRecoveryRequest> request;
        expect(waitUntil([&] { party.poll(); request = party.host.takePeerRecoveryRequest(); },
                   [&] { return request.has_value(); }), "native effect recovery retains independent guest attribution");
        expect(request->playerId == recovering
                && party.host.sendRecovery(request->playerId, request->lastApplied, party.checkpoint()),
            "host sends complete named four-actor recovery only to its requesting guest");
        std::optional<WorldSnapshot> snapshot;
        expect(waitUntil([&] {
            party.poll();
            if (!snapshot) snapshot = party.guest(recovering).takePeerSnapshot();
        }, [&] { return snapshot.has_value() && !party.guest(recovering).recoveryInProgress(); }),
            "each of guests two, three and four receives its complete recovery checkpoint");
        expect(snapshot->actors.size() == 4 && snapshot->lastIncludedEvent.value == 1
                && party.guest(recovering).confirmSnapshotApplied(snapshot->lastIncludedEvent),
            "recovering guest confirms its reconstructed four-player boundary");
        for (const auto& actor : snapshot->actors) {
            expect(actor.name == "Saved character " + std::to_string(actor.ownerId.value)
                    && actor.name != character(actor.ownerId).name,
                "TLS recovery restores saved names independently of fresh lobby choices");
        }
        for (std::uint32_t id = 2; id <= 4; ++id) {
            if (id == requester) continue;
            expect(party.guest(PlayerId { id }).state() == NetworkLobbyState::Ready
                    && !party.guest(PlayerId { id }).takePeerSnapshot().has_value(),
                "nonrequesting guests receive no unsolicited recovery snapshot");
            expect(party.host.acknowledgedEvent(PlayerId { id }).value == 0,
                "snapshot recovery never impersonates another guest acknowledgement");
        }
        expect(waitUntil([&] { party.poll(); }, [&] { return party.host.acknowledgedEvent(recovering).value == 1; }),
            "complete recovery advances only the requesting guest acknowledgement cursor");
    }
}

void testOverlappingIndependentRecoveries()
{
    Party party;
    auto wave = [&](PlayerId first, PlayerId second, PlayerId healthy) {
        const std::uint64_t baseline = party.host.latestAuthoritativeEvent().value;
        auto publishNativeEffect = [&](unsigned offset) {
            GameEvent equipment;
            equipment.causedBy = CommandSequence { offset };
            equipment.payload = EquipmentChangedEvent { EntityId { 4 } };
            expect(party.host.publishDeferredEvent(equipment), "overlapping recovery creates native snapshot boundary");
            std::array<bool, 3> received {};
            expect(waitUntil([&] {
                party.poll();
                for (std::size_t index = 0; index < party.guests.size(); ++index) {
                    if (received[index]) continue;
                    auto& guest = party.guests[index];
                    if (auto event = guest.takePeerEvent()) {
                        expect(event->sequence.value == baseline + offset, "each stream receives the same native boundary");
                        received[index] = true;
                        if (guest.localPlayerId() == healthy
                            || (guest.localPlayerId() == second && offset == 1))
                            expect(guest.confirmPeerEventApplied(event->sequence), "selected stream advances only its own cursor");
                    }
                }
            }, [&] { return received[0] && received[1] && received[2]; }), "all independent streams receive native effects");
        };
        publishNativeEffect(1);
        publishNativeEffect(2);
        expect(waitUntil([&] { party.poll(); }, [&] {
            return party.host.acknowledgedEvent(healthy).value == baseline + 2
                && party.host.acknowledgedEvent(second).value == baseline + 1;
        }), "different applied cursors settle before overlapping recovery");
        expect(party.host.acknowledgedEvent(first).value == baseline, "first recovering stream retains its older cursor");
        expect(party.guest(first).requestRecovery(EventSequence { baseline })
            && party.guest(second).requestRecovery(EventSequence { baseline + 1 }),
            "two authenticated streams request recovery before either is completed");
        std::vector<PeerRecoveryRequest> requests;
        expect(waitUntil([&] {
            party.poll();
            while (auto request = party.host.takePeerRecoveryRequest()) requests.push_back(*request);
        }, [&] { return requests.size() == 2; }), "host retains both independently attributed recovery requests");
        for (const auto& request : requests) {
            expect((request.playerId == first && request.lastApplied.value == baseline)
                    || (request.playerId == second && request.lastApplied.value == baseline + 1),
                "overlapping request cursors remain attached to their authenticated players");
        }
        expect(requests[0].playerId != requests[1].playerId
            && party.guest(first).recoveryInProgress() && party.guest(second).recoveryInProgress(),
            "both distinct recoveries remain pending concurrently");
        expect(party.guest(healthy).sendLocalFacing(2), "healthy observer submits gameplay during both recoveries");
        std::optional<GameCommand> command;
        expect(waitUntil([&] { party.poll(); command = party.host.takePeerCommand(); },
                   [&] { return command.has_value(); }), "healthy observer command reaches authority without waiting for recovery");
        expect(command->playerId == healthy && command->actorId == EntityId { healthy.value },
            "healthy observer command preserves authenticated attribution");
        AuthoritativeCommandResult outcome;
        outcome.result = { command->sequence, CommandStatus::Accepted, CommandRejection::None, {}, 0 };
        outcome.event = GameEvent { {}, command->sequence, ActorFacingChangedEvent { command->actorId, 2 } };
        expect(party.host.sendCommandOutcome(healthy, outcome), "healthy observer result is independently targeted");
        std::optional<CommandResult> result;
        expect(waitUntil([&] { party.poll(); result = party.guest(healthy).takeCommandResult(); },
                   [&] { return result.has_value(); }), "healthy observer receives result while other recoveries remain pending");
        expect(result->commandSequence == command->sequence && result->status == CommandStatus::Accepted,
            "healthy observer receives exactly its own accepted result");
        expect(party.host.sendRecovery(second, EventSequence { baseline + 1 }, party.checkpoint()),
            "second requested recovery is completed first on its own stream");
        std::optional<WorldSnapshot> secondSnapshot;
        expect(waitUntil([&] {
            party.poll();
            if (!secondSnapshot) secondSnapshot = party.guest(second).takePeerSnapshot();
        }, [&] { return secondSnapshot.has_value() && !party.guest(second).recoveryInProgress(); }),
            "second guest receives its complete checkpoint without completing first guest recovery");
        expect(secondSnapshot->actors.size() == 4 && secondSnapshot->lastIncludedEvent.value == baseline + 3
            && party.guest(first).recoveryInProgress() && !party.guest(first).takePeerSnapshot().has_value(),
            "first guest cannot consume another stream's recovery checkpoint or completion");
        expect(party.host.sendLocalFacing(3), "authority continues between independently completed recoveries");
        expect(party.host.sendRecovery(first, EventSequence { baseline }, party.checkpoint()),
            "older request receives a newer complete checkpoint on its own stream");
        std::optional<WorldSnapshot> firstSnapshot;
        expect(waitUntil([&] {
            party.poll();
            if (!firstSnapshot) firstSnapshot = party.guest(first).takePeerSnapshot();
        }, [&] { return firstSnapshot.has_value() && !party.guest(first).recoveryInProgress(); }),
            "first guest receives its own later checkpoint and completion");
        expect(firstSnapshot->actors.size() == 4 && firstSnapshot->lastIncludedEvent.value == baseline + 4
            && !party.guest(second).takePeerSnapshot().has_value()
            && !party.guest(healthy).takePeerSnapshot().has_value(),
            "targeted recovery snapshots never leak to the recovered or healthy observer streams");
        expect(party.guest(first).confirmSnapshotApplied(firstSnapshot->lastIncludedEvent),
            "first guest acknowledges its newer complete checkpoint");
        expect(waitUntil([&] { party.poll(); }, [&] {
            return party.host.acknowledgedEvent(first).value == baseline + 4;
        }), "first checkpoint acknowledgement reaches its authenticated host cursor");
        expect(party.host.acknowledgedEvent(second).value == baseline + 1
            && party.host.acknowledgedEvent(healthy).value == baseline + 2,
            "newer acknowledgement cannot satisfy either other stream's pending application");
        expect(party.guest(second).confirmSnapshotApplied(secondSnapshot->lastIncludedEvent),
            "second guest acknowledges its older complete checkpoint independently");
        expect(waitUntil([&] { party.poll(); }, [&] {
            return party.host.acknowledgedEvent(second).value == baseline + 3;
        }), "older independent acknowledgement neither overwrites nor satisfies the newer peer cursor");
        expect(party.host.acknowledgedEvent(first).value == baseline + 4,
            "out-of-order peer acknowledgements preserve the already newer cursor");
        expect(waitUntil([&] {
            party.poll();
            for (PlayerId id : { second, healthy }) {
                while (auto event = party.guest(id).takePeerEvent())
                    expect(party.guest(id).confirmPeerEventApplied(event->sequence), "remaining healthy events apply after recovery");
            }
        }, [&] {
            return party.host.acknowledgedEvent(second).value == baseline + 4
                && party.host.acknowledgedEvent(healthy).value == baseline + 4;
        }), "both recovered peers and healthy observer return to one canonical boundary");
        expect(party.host.state() == NetworkLobbyState::Ready && party.host.connectedPeerIds().size() == 3,
            "overlapping recoveries retain all three independent TLS streams");
    };
    wave(PlayerId { 2 }, PlayerId { 3 }, PlayerId { 4 });
    wave(PlayerId { 3 }, PlayerId { 4 }, PlayerId { 2 });
}

void testStalledReaderIsolationAndRecovery(PlayerId stalled)
{
    Party party;
    std::array<PlayerId, 2> healthy;
    std::size_t healthyIndex = 0;
    for (unsigned id = 2; id <= 4; ++id)
        if (PlayerId { id } != stalled) healthy[healthyIndex++] = PlayerId { id };
    GameEvent nativeEffect;
    nativeEffect.causedBy = CommandSequence { 1 };
    nativeEffect.payload = EquipmentChangedEvent { EntityId { 1 } };
    expect(party.host.publishDeferredEvent(nativeEffect), "pressure fixture starts a snapshot-required journal boundary");
    WorldSnapshot checkpoint = party.checkpoint();
    checkpoint.gameGlobalVariables.assign(kMaxSnapshotVariables, 0);
    checkpoint.mapGlobalVariables.assign(kMaxSnapshotVariables, 0);
    checkpoint.mapLocalVariables.assign(kMaxSnapshotVariables, 0);
    std::vector<std::uint8_t> encoded;
    expect(encodeSnapshot(checkpoint, encoded) == SnapshotError::None && encoded.size() > 90000,
        "pressure uses large complete valid four-actor checkpoints");
    std::array<unsigned, 3> seen {};
    std::array<unsigned, 3> results {};
    auto pollHealthy = [&]() {
        party.host.poll();
        for (PlayerId id : healthy) {
            auto& guest = party.guest(id);
            guest.poll();
            while (auto state = guest.takeAuthoritativeState()) {
                expect(state->actors.size() == 4 && state->mapLocalVariables.size() == kMaxSnapshotVariables
                    && state->gameGlobalVariables.size() == kMaxSnapshotVariables
                    && state->mapGlobalVariables.size() == kMaxSnapshotVariables,
                    "healthy streams retain every complete checkpoint field under peer backpressure");
                const unsigned tag = static_cast<unsigned>(state->mapLocalVariables.front());
                expect(tag > seen[id.value - 2], "healthy checkpoint order stays independent of the stalled stream");
                seen[id.value - 2] = tag;
                expect(guest.confirmSnapshotApplied(state->lastIncludedEvent), "healthy peer acknowledges its own applied checkpoint");
            }
            while (auto event = guest.takePeerEvent())
                expect(guest.confirmPeerEventApplied(event->sequence), "healthy event order survives another peer's write backlog");
            while (auto result = guest.takeCommandResult()) {
                expect(result->status == CommandStatus::Accepted && result->commandSequence.value == 1
                    && results[id.value - 2]++ == 0, "healthy peer receives exactly its own command result");
            }
        }
    };
    auto healthyCommand = [&](PlayerId origin, int rotation) {
        expect(party.guest(origin).sendLocalFacing(rotation), "healthy peer submits gameplay while another stream is stalled or recovering");
        std::optional<GameCommand> command;
        expect(waitUntil([&] {
            pollHealthy();
            if (!command) command = party.host.takePeerCommand();
        }, [&] { return command.has_value(); }), "healthy command progresses without polling the stalled guest");
        expect(command->playerId == origin && command->actorId == EntityId { origin.value },
            "healthy command retains its authenticated player and actor under pressure");
        AuthoritativeCommandResult outcome;
        outcome.result = { command->sequence, CommandStatus::Accepted, CommandRejection::None, {}, 0 };
        outcome.event = GameEvent { {}, command->sequence, ActorFacingChangedEvent { command->actorId, rotation } };
        expect(party.host.sendCommandOutcome(origin, outcome), "healthy result and authoritative event bypass the stalled peer backlog");
        expect(waitUntil(pollHealthy, [&] {
            return results[origin.value - 2] == 1
                && party.host.acknowledgedEvent(healthy[0]) == party.host.latestAuthoritativeEvent()
                && party.host.acknowledgedEvent(healthy[1]) == party.host.latestAuthoritativeEvent();
        }), "both healthy streams apply gameplay and independently acknowledge it");
    };
    unsigned checkpoints = 0;
    while (party.host.peerConnected(stalled) && checkpoints < 600) {
        checkpoint.lastIncludedEvent = party.host.latestAuthoritativeEvent();
        checkpoint.mapLocalVariables.front() = ++checkpoints;
        expect(party.host.sendAuthoritativeState(checkpoint), "stalled-reader overflow cannot fail healthy roster broadcasts");
        expect(waitUntil(pollHealthy, [&] {
            return seen[healthy[0].value - 2] == checkpoints && seen[healthy[1].value - 2] == checkpoints;
        }), "both healthy receivers progress while the third receiver never polls");
        if (checkpoints == 64) healthyCommand(healthy[1], 2);
    }
    expect(checkpoints > 64 && checkpoints < 600 && !party.host.peerConnected(stalled)
        && party.host.connectedPeerIds().size() == 2 && party.host.state() == NetworkLobbyState::Ready,
        "real TLS queue overflow drops only the stalled roster slot within a bounded checkpoint burst");
    expect(party.host.acknowledgedEvent(stalled).value == 0,
        "healthy acknowledgements cannot satisfy the stalled guest's unapplied boundary");
    expect(party.guest(stalled).disconnectForReconnect(), "stalled client discards only its old stream before pinned reconnect");
    reattachGuest(party, stalled, EventSequence {});
    healthyCommand(healthy[0], 3);
    auto request = party.host.takePeerRecoveryRequest();
    expect(request.has_value() && request->playerId == stalled && request->lastApplied.value == 0,
        "backpressured reconnect retains the reserved slot and exact unapplied recovery cursor");
    checkpoint.lastIncludedEvent = party.host.latestAuthoritativeEvent();
    checkpoint.actors[healthy[1].value - 1].rotation = 2;
    checkpoint.actors[healthy[0].value - 1].rotation = 3;
    expect(party.host.sendRecovery(stalled, request->lastApplied, checkpoint),
        "replacement stream receives complete native state after healthy gameplay continues");
    std::optional<WorldSnapshot> recovered;
    expect(waitUntil([&] {
        pollHealthy();
        party.guest(stalled).poll();
        if (!recovered) recovered = party.guest(stalled).takePeerSnapshot();
    }, [&] { return recovered.has_value() && !party.guest(stalled).recoveryInProgress(); }),
        "stalled guest recovers on its own fresh pinned TLS stream");
    expect(recovered->actors.size() == 4 && recovered->lastIncludedEvent.value == 3
        && recovered->mapLocalVariables.front() == static_cast<int>(checkpoints)
        && recovered->actors[healthy[1].value - 1].rotation == 2
        && recovered->actors[healthy[0].value - 1].rotation == 3
        && !party.guest(stalled).takeCommandResult().has_value()
        && party.guest(stalled).confirmSnapshotApplied(recovered->lastIncludedEvent),
        "targeted recovery is complete and never leaks either healthy command result");
    for (PlayerId id : healthy)
        expect(!party.guest(id).takePeerSnapshot().has_value() && party.host.peerConnected(id),
            "stalled-peer recovery neither replaces healthy streams nor sends them recovery snapshots");
    expect(party.host.sendLocalFacing(4), "all three streams receive fresh authority after stalled-peer recovery");
    std::array<std::uint64_t, 3> applied { 3, 3, 3 };
    applyEvents(party, 4, applied);
    expect(waitUntil([&] { party.poll(); }, [&] {
        for (unsigned id = 2; id <= 4; ++id)
            if (party.host.acknowledgedEvent(PlayerId { id }).value != 4) return false;
        return true;
    }), "recovered and healthy streams converge at one independently acknowledged boundary");
    std::cout << "TLS_STALLED_ROSTER_PASS stalled=" << stalled.value << " checkpoints=" << checkpoints
              << " checkpoint_bytes=" << encoded.size() << " healthy_commands=2 pinned_recovery=1\n";
}

void testPendingCommandReconnect()
{
    Party party;
    expect(party.host.sendLocalFacing(1), "reconnect fixture begins shared event history");
    std::array<std::uint64_t, 3> applied {};
    applyEvents(party, 1, applied);
    auto& guest = party.guest(PlayerId { 4 });
    expect(guest.sendLocalFacing(2), "fourth guest retains unconfirmed command intent");
    std::optional<GameCommand> command;
    expect(waitUntil([&] { party.poll(); command = party.host.takePeerCommand(); },
               [&] { return command.has_value(); }), "host accepts fourth guest command before disconnect");
    expect(guest.disconnectForReconnect(), "fourth guest disconnects before command result delivery");
    expect(waitUntil([&] { party.poll(); }, [&] { return !party.host.peerConnected(PlayerId { 4 }); }),
        "only fourth guest stream closes");
    AuthoritativeCommandResult outcome;
    outcome.result = { command->sequence, CommandStatus::Accepted, CommandRejection::None, {}, 0 };
    outcome.event = GameEvent { {}, command->sequence, ActorFacingChangedEvent { command->actorId, 2 } };
    expect(party.host.sendCommandOutcome(PlayerId { 4 }, outcome),
        "host journals disconnected origin's effect and delivers it to remaining guests");
    expect(party.host.latestAuthoritativeEvent().value == 2, "disconnected origin effect has one canonical sequence");

    reattachGuest(party, PlayerId { 4 }, EventSequence { 1 });
    command.reset();
    expect(waitUntil([&] { party.poll(); command = party.host.takePeerCommand(); },
               [&] { return command.has_value(); }), "retained command arrives on fourth guest replacement stream");
    expect(command->playerId == PlayerId { 4 } && command->sequence.value == 1,
        "replacement preserves player identity and original command sequence");
    outcome.result.firstEventSequence = EventSequence { 2 };
    outcome.result.eventCount = 1;
    outcome.replayed = true;
    expect(party.host.sendCommandOutcome(PlayerId { 4 }, outcome), "replayed authority result targets fourth guest without repeating effect");
    auto request = party.host.takePeerRecoveryRequest();
    WorldSnapshot recoveredState = party.checkpoint();
    for (auto& actor : recoveredState.actors) {
        if (actor.ownerId == PlayerId { 4 }) actor.rotation = 2;
        else if (actor.ownerId == kHostPlayerId) actor.rotation = 1;
    }
    expect(request.has_value() && request->playerId == PlayerId { 4 }
        && party.host.sendRecovery(request->playerId, request->lastApplied, recoveredState),
        "recovery restores complete native state only to the fourth slot");
    std::optional<CommandResult> result;
    std::optional<WorldSnapshot> state;
    expect(waitUntil([&] {
        party.poll();
        if (!result) result = guest.takeCommandResult();
        if (!state) state = guest.takePeerSnapshot();
    }, [&] { return result.has_value() && state.has_value() && !guest.recoveryInProgress(); }),
        "fourth guest receives replayed result and canonical complete native state");
    expect(result->commandSequence.value == 1 && state->lastIncludedEvent.value == 2
            && state->actors[3].rotation == 2 && guest.confirmSnapshotApplied(state->lastIncludedEvent)
            && !guest.takePeerEvent().has_value(),
        "reconnected fourth guest confirms missing state without applying the command effect twice");
    expect(party.host.latestAuthoritativeEvent().value == 2 && party.host.connectedPeerIds().size() == 3,
        "replayed command neither duplicates history nor replaces other guests");
}

void testInflightCommandReconnectStreamOwnership()
{
    for (bool lostEarlierResult : { false, true }) {
        Party party;
        const PlayerId origin { 4 };
        auto& guest = party.guest(origin);
        const std::size_t count = lostEarlierResult ? 2 : 1;
        expect(guest.sendLocalFacing(2) && (!lostEarlierResult || guest.sendLocalFacing(3)),
            "in-flight fixture retains every unconfirmed original intent");
        std::vector<GameCommand> original;
        expect(waitUntil([&] {
            party.poll();
            while (auto command = party.host.takePeerCommand()) original.push_back(*command);
        }, [&] { return original.size() == count; }), "original intents leave the stream queue before native execution completes");
        const auto originalGeneration = party.host.peerStreamGeneration(origin);
        auto outcomeFor = [](const GameCommand& command) {
            AuthoritativeCommandResult outcome;
            outcome.result = { command.sequence, CommandStatus::Accepted, CommandRejection::None, {}, 0 };
            outcome.event = GameEvent { {}, command.sequence,
                ActorFacingChangedEvent { command.actorId, std::get<FaceCommand>(command.payload).rotation } };
            return outcome;
        };
        if (lostEarlierResult) {
            // Do not poll the guest: result one is lost with the original TLS
            // stream while native command two remains on the executor stack.
            expect(party.host.sendCommandOutcome(origin, outcomeFor(original.front()), originalGeneration),
                "first native effect commits before its old-stream result can be consumed");
        }
        expect(guest.disconnectForReconnect(), "in-flight command origin drops its original stream");
        expect(waitUntil([&] { party.poll(); }, [&] { return !party.host.peerConnected(origin); }),
            "host retires only the disconnected command stream");
        reattachGuest(party, origin, {});
        const auto replacementGeneration = party.host.peerStreamGeneration(origin);
        expect(originalGeneration != 0 && replacementGeneration != 0 && originalGeneration != replacementGeneration,
            "authenticated replacement has a distinct local stream generation");
        std::vector<GameCommand> resent;
        expect(waitUntil([&] {
            party.poll();
            while (auto command = party.host.takePeerCommand()) resent.push_back(*command);
        }, [&] { return resent.size() == count; }), "replacement resends all unconfirmed intents in their original order");
        for (std::size_t index = 0; index < count; ++index) {
            expect(resent[index].playerId == origin && resent[index].sequence == original[index].sequence,
                "reattach preserves canonical actor intent and sequence ordering");
        }
        expect(party.host.sendCommandOutcome(origin, outcomeFor(original.back()), originalGeneration),
            "late old-stream native completion still journals its effect after replacement");
        expect(party.host.latestAuthoritativeEvent().value == count,
            "each completed native effect has exactly one canonical journal event");
        party.poll();
        expect(guest.state() == NetworkLobbyState::Ready && !guest.takeCommandResult().has_value(),
            "late old-stream results cannot duplicate or bypass the replacement's pending front");
        for (std::size_t index = 0; index < count; ++index) {
            auto replay = outcomeFor(resent[index]);
            replay.replayed = true;
            replay.result.firstEventSequence = EventSequence { index + 1 };
            replay.result.eventCount = 1;
            expect(party.host.sendCommandOutcome(origin, replay, replacementGeneration),
                "current-stream replay delivers its cached result without repeating native effects");
        }
        auto request = party.host.takePeerRecoveryRequest();
        expect(request.has_value() && request->playerId == origin
                && party.host.sendRecovery(origin, request->lastApplied, party.checkpoint()),
            "replacement receives the complete state containing all old-stream effects");
        std::vector<CommandResult> results;
        std::optional<WorldSnapshot> checkpoint;
        expect(waitUntil([&] {
            party.poll();
            while (auto result = guest.takeCommandResult()) results.push_back(*result);
            if (!checkpoint) checkpoint = guest.takePeerSnapshot();
        }, [&] { return results.size() == count && checkpoint.has_value() && !guest.recoveryInProgress(); }),
            "replacement consumes one ordered result per intent and its complete recovery checkpoint");
        for (std::size_t index = 0; index < count; ++index) {
            expect(results[index].commandSequence == original[index].sequence
                    && results[index].status == CommandStatus::Accepted,
                "pending result ordering survives both lost earlier results and late native completion");
        }
        expect(checkpoint->lastIncludedEvent.value == count
                && guest.confirmSnapshotApplied(checkpoint->lastIncludedEvent),
            "replacement applies every native effect through one current-stream checkpoint");
        std::array<std::uint64_t, 3> applied {};
        for (std::size_t index = 0; index < party.guests.size(); ++index)
            if (party.guests[index].localPlayerId() == origin) applied[index] = count;
        applyEvents(party, count, applied);
        expect(party.host.latestAuthoritativeEvent().value == count
                && party.host.connectedPeerIds().size() == 3 && guest.state() == NetworkLobbyState::Ready,
            "replays preserve healthy peers and cannot duplicate the canonical effect journal");
        std::cout << "TLS_INFLIGHT_RECONNECT_PASS pending=" << count
                  << " old_result_suppressed=1 ordered_replays=" << results.size()
                  << " effects_once=" << count << " healthy_peers=2\n";
    }
}

void testQueuedCommandReconnectPreservesHealthyPeer()
{
    Party party;
    const PlayerId missing { 4 };
    const PlayerId healthy { 3 };
    auto& guest = party.guest(missing);
    auto& observer = party.guest(healthy);
    const auto missingReceive = party.host.nextReceiveSequence(missing);
    const auto healthyReceive = party.host.nextReceiveSequence(healthy);
    expect(guest.sendLocalFacing(2) && observer.sendLocalFacing(3),
        "reconnecting and healthy peers each queue a command over actual TLS");
    expect(waitUntil([&] { party.poll(); }, [&] {
        return party.host.nextReceiveSequence(missing) == missingReceive + 1
            && party.host.nextReceiveSequence(healthy) == healthyReceive + 1;
    }), "host authenticates both commands without executing either queued intent");
    expect(guest.disconnectForReconnect(), "fourth peer disconnects while its command remains queued");
    expect(waitUntil([&] { party.poll(); }, [&] { return !party.host.peerConnected(missing); }),
        "host retires the stream before consuming its queued command");
    reattachGuest(party, missing, EventSequence {});
    expect(waitUntil([&] { party.poll(); }, [&] { return party.host.nextReceiveSequence(missing) == 3; }),
        "replacement TLS stream authenticates the same retained command sequence again");

    unsigned missingCommands = 0;
    unsigned healthyCommands = 0;
    while (auto command = party.host.takePeerCommand()) {
        expect(command->sequence.value == 1, "reconnect preserves each peer's original pending command sequence");
        if (command->playerId == missing) ++missingCommands;
        else if (command->playerId == healthy) ++healthyCommands;
        else expect(false, "queued reconnect fixture received an unrelated command");
        // A repeated command returns the same cached rejection. It must not
        // generate two results on the replacement stream for one pending ID.
        AuthoritativeCommandResult outcome;
        outcome.result = { command->sequence, CommandStatus::Rejected, CommandRejection::WrongPhase, {}, 0 };
        outcome.replayed = command->playerId == missing && missingCommands > 1;
        expect(party.host.sendCommandOutcome(command->playerId, outcome), "queued command outcome targets its authenticated origin");
    }
    unsigned missingResults = 0;
    unsigned healthyResults = 0;
    expect(waitUntil([&] {
        party.poll();
        while (auto result = guest.takeCommandResult()) {
            expect(result->commandSequence.value == 1, "replacement receives its original command result");
            ++missingResults;
        }
        while (auto result = observer.takeCommandResult()) {
            expect(result->commandSequence.value == 1, "healthy queued command keeps its own result");
            ++healthyResults;
        }
    }, [&] {
        return (missingResults != 0 && healthyResults != 0) || guest.state() == NetworkLobbyState::Failed;
    }), "queued intents return results after authenticated reconnect");
    std::cout << "TLS_QUEUED_RECONNECT_PROBE missing_commands=" << missingCommands
              << " healthy_commands=" << healthyCommands << " missing_results=" << missingResults
              << " guest_failed=" << (guest.state() == NetworkLobbyState::Failed) << '\n';
    expect(guest.state() == NetworkLobbyState::Ready && missingCommands == 1 && missingResults == 1,
        "replacement receives exactly one outcome without a duplicate-result fatal error");
    expect(observer.state() == NetworkLobbyState::Ready && healthyCommands == 1 && healthyResults == 1,
        "retiring one peer preserves the other peer's queued command and result");

    auto request = party.host.takePeerRecoveryRequest();
    expect(request.has_value() && request->playerId == missing
            && party.host.sendRecovery(missing, request->lastApplied, party.checkpoint()),
        "replacement retains its own complete-state recovery request");
    std::optional<WorldSnapshot> state;
    expect(waitUntil([&] {
        party.poll();
        if (!state) state = guest.takePeerSnapshot();
    }, [&] { return state.has_value() && !guest.recoveryInProgress(); }), "replacement checkpoint still completes after command retry");
    expect(guest.confirmSnapshotApplied(state->lastIncludedEvent) && guest.sendLocalFacing(4),
        "recovered peer can submit the next command after one retained result");
    std::optional<GameCommand> later;
    expect(waitUntil([&] { party.poll(); if (!later) later = party.host.takePeerCommand(); },
        [&] { return later.has_value(); }), "later gameplay progresses on the same replacement stream");
    expect(later->playerId == missing && later->sequence.value == 2
            && !party.host.takePeerCommand().has_value() && party.host.connectedPeerIds().size() == 3,
        "reconnect neither duplicates the later intent nor disconnects healthy peers");
    std::cout << "TLS_QUEUED_COMMAND_RECONNECT_PASS missing=4 healthy=3 pending_resend=1 results=1 healthy_preserved=1 later_command=1\n";
}

void testUnpublishedAndFutureCompletionAcknowledgements()
{
    Party unpublishedEnding;
    expect(unpublishedEnding.guest(PlayerId { 3 }).confirmSessionEndingApplied(9), "fixture sends never-published ending acknowledgement");
    expect(waitUntil([&] { unpublishedEnding.poll(); },
               [&] { return !unpublishedEnding.host.peerConnected(PlayerId { 3 }); }),
        "unpublished ending acknowledgement closes only its source");
    expect(unpublishedEnding.host.acknowledgedEndingPhaseRevision(PlayerId { 3 }) == 0
            && unpublishedEnding.host.connectedPeerIds().size() == 2,
        "unpublished ending never creates terminal application proof");

    Party futureEnding;
    WorldSnapshot ending = futureEnding.checkpoint();
    ending.phase = SessionPhase::Ending;
    ending.phaseRevision = 9;
    expect(futureEnding.host.sendAuthoritativeState(ending), "host publishes exact ending revision");
    expect(futureEnding.guest(PlayerId { 3 }).confirmSessionEndingApplied(10), "fixture sends future ending acknowledgement");
    expect(waitUntil([&] { futureEnding.poll(); },
               [&] { return !futureEnding.host.peerConnected(PlayerId { 3 }); }),
        "future ending acknowledgement closes only its source");
    expect(futureEnding.host.acknowledgedEndingPhaseRevision(PlayerId { 3 }) == 0
        && futureEnding.host.state() == NetworkLobbyState::Ready, "future revision cannot satisfy or poison terminal aggregation");

    Party futureStory;
    WorldSnapshot movie = futureStory.checkpoint();
    movie.story.active = true;
    movie.story.revision = 7;
    expect(futureStory.host.sendAuthoritativeState(movie), "host publishes active presentation revision");
    expect(futureStory.guest(PlayerId { 3 }).confirmStoryPresentationCompleted(8), "fixture sends future presentation acknowledgement");
    expect(waitUntil([&] { futureStory.poll(); },
               [&] { return !futureStory.host.peerConnected(PlayerId { 3 }); }),
        "future presentation acknowledgement closes only its source");
    expect(!futureStory.host.takeStoryPresentationCompleted().has_value()
            && futureStory.host.connectedPeerIds().size() == 2,
        "future presentation never enters another player's completion queue");
}

void testDuplicateStoryAcknowledgementsDoNotStarvePeers()
{
    Party party;
    WorldSnapshot movie = party.checkpoint();
    movie.story.active = true;
    movie.story.revision = 7;
    expect(party.host.sendAuthoritativeState(movie), "host publishes story before duplicate ACK fixture");
    for (int duplicate = 0; duplicate < 32; duplicate++)
        expect(party.guest(PlayerId { 2 }).confirmStoryPresentationCompleted(7), "one guest repeats its completed presentation revision");
    expect(party.guest(PlayerId { 3 }).confirmStoryPresentationCompleted(7)
        && party.guest(PlayerId { 4 }).confirmStoryPresentationCompleted(7), "other guests submit honest completion acknowledgements");
    std::vector<StoryPresentationCompletion> completions;
    expect(waitUntil([&] {
        party.poll();
        while (auto completed = party.host.takeStoryPresentationCompleted()) completions.push_back(*completed);
    }, [&] { return completions.size() == 3; }), "duplicate acknowledgements leave room for every honest peer");
    for (std::uint32_t id = 2; id <= 4; id++)
        expect(std::count_if(completions.begin(), completions.end(), [id](const auto& completed) {
            return completed.playerId == PlayerId { id } && completed.revision == 7;
        }) == 1, "each published presentation completion is delivered exactly once per player");
    expect(party.host.nextReceiveSequence(PlayerId { 2 }) < party.guest(PlayerId { 2 }).nextSendSequence(),
        "duplicate completion frames remain queued after first presentation completes");
    movie.story.revision = 8;
    expect(party.host.sendAuthoritativeState(movie), "host publishes following presentation before all old duplicates drain");
    expect(waitUntil([&] { party.poll(); }, [&] {
        return party.host.nextReceiveSequence(PlayerId { 2 }) == party.guest(PlayerId { 2 }).nextSendSequence();
    }) && !party.host.takeStoryPresentationCompleted().has_value(),
        "all repeated acknowledgements drain without growing completion queue");
    expect(party.host.connectedPeerIds().size() == 3, "duplicate completion acknowledgement is harmless and bounded");
    completions.clear();
    for (auto& guest : party.guests)
        expect(guest.confirmStoryPresentationCompleted(8), "every guest confirms the following presentation");
    expect(waitUntil([&] {
        party.poll();
        while (auto completed = party.host.takeStoryPresentationCompleted()) completions.push_back(*completed);
    }, [&] { return completions.size() == 3; }), "following presentation accepts every guest after stale duplicates drain");
    expect(std::all_of(completions.begin(), completions.end(), [](const auto& completed) { return completed.revision == 8; }),
        "old duplicate completions never satisfy the following presentation");
}

void testNonJournaledEndingSurvivesReconnect()
{
    Party party;
    WorldSnapshot ending = party.checkpoint();
    ending.phase = SessionPhase::Ending;
    ending.phaseRevision = 9;
    ending.story.active = true;
    ending.story.revision = 7;
    expect(party.host.sendAuthoritativeState(ending), "terminal presentation publishes without a gameplay journal event");
    auto& guest = party.guest(PlayerId { 4 });
    expect(guest.disconnectForReconnect(), "fourth guest disconnects before applying terminal checkpoint");
    expect(waitUntil([&] { party.poll(); }, [&] { return !party.host.peerConnected(PlayerId { 4 }); }),
        "terminal checkpoint retains disconnected fourth reserved slot");
    for (std::uint32_t id = 2; id <= 3; id++) {
        auto state = party.guest(PlayerId { id }).takeAuthoritativeState();
        expect(state.has_value() && state->phase == SessionPhase::Ending,
            "healthy guest receives exact terminal checkpoint");
        expect(party.guest(PlayerId { id }).confirmSnapshotApplied(state->lastIncludedEvent)
            && party.guest(PlayerId { id }).confirmSessionEndingApplied(state->phaseRevision),
            "healthy guest confirms terminal application");
    }
    expect(waitUntil([&] { party.poll(); }, [&] {
        return party.host.acknowledgedEndingPhaseRevision(PlayerId { 2 }) == 9
            && party.host.acknowledgedEndingPhaseRevision(PlayerId { 3 }) == 9;
    }), "healthy guest terminal proofs arrive independently");
    expect(party.host.acknowledgedEndingPhaseRevision() == 0 && party.host.latestAuthoritativeEvent().value == 0,
        "terminal aggregation waits for absent reserved guest even when journal cursor is unchanged");

    reattachGuest(party, PlayerId { 4 }, EventSequence {});
    const auto beforeDeferredCompletion = guest.nextSendSequence();
    expect(!guest.confirmStoryPresentationCompleted(7)
            && guest.nextSendSequence() == beforeDeferredCompletion
            && guest.recoveryInProgress(),
        "retained presentation completion waits for replacement recovery without consuming stream sequence");
    auto request = party.host.takePeerRecoveryRequest();
    expect(request.has_value() && party.host.sendRecovery(request->playerId, request->lastApplied, ending),
        "terminal reconnect forces complete state despite no missing journal events");
    std::optional<WorldSnapshot> recovered;
    expect(waitUntil([&] {
        party.poll();
        if (!recovered) recovered = guest.takePeerSnapshot();
    }, [&] { return recovered.has_value() && !guest.recoveryInProgress(); }),
        "reconnecting guest receives terminal state instead of resuming live checkpoint");
    expect(recovered->phase == SessionPhase::Ending && recovered->phaseRevision == 9
        && recovered->story.active && recovered->story.revision == 7
        && recovered->lastIncludedEvent.value == 0, "complete terminal and story metadata survive non-journaled reconnect");
    expect(guest.confirmSnapshotApplied(recovered->lastIncludedEvent)
        && guest.confirmSessionEndingApplied(recovered->phaseRevision)
        && guest.confirmStoryPresentationCompleted(recovered->story.revision),
        "recovery publication permits exact terminal and story completion confirmations");
    std::optional<StoryPresentationCompletion> story;
    expect(waitUntil([&] {
        party.poll();
        if (!story) story = party.host.takeStoryPresentationCompleted();
    }, [&] { return party.host.acknowledgedEndingPhaseRevision() == 9 && story.has_value(); }),
        "reconnected reserved player completes terminal aggregation and its published presentation");
    expect(story->playerId == PlayerId { 4 } && story->revision == 7 && party.host.latestAuthoritativeEvent().value == 0,
        "recovery never fabricates a gameplay journal event for terminal metadata");
}

void testReconnectCannotAcknowledgeUnpublishedState()
{
    Party party;
    auto& guest = party.guest(PlayerId { 4 });
    expect(guest.disconnectForReconnect(), "fourth slot disconnects before later authoritative event");
    expect(waitUntil([&] { party.poll(); }, [&] { return !party.host.peerConnected(PlayerId { 4 }); }),
        "host retires fourth stream before new event publication");
    expect(party.host.sendLocalFacing(1), "host publishes new event only to still-connected guests");
    reattachGuest(party, PlayerId { 4 }, EventSequence {});
    auto stream = guest.takePeerStream(kHostPlayerId);
    expect(stream.has_value(), "negative reconnect fixture obtains replacement client stream");
    ProtocolEnvelope acknowledgement;
    acknowledgement.kind = MessageKind::Snapshot;
    acknowledgement.sessionId = party.session;
    acknowledgement.sequence = stream->nextSendSequence;
    acknowledgement.payload = { 0, 4, 4, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 1 };
    Packet packet;
    expect(encodeEnvelope(acknowledgement, packet) == ProtocolError::None
            && stream->transport->send(std::move(packet)) == TransportSendResult::Sent,
        "reconnected fourth slot claims an event it has not received");
    expect(waitUntil([&] { party.poll(); stream->transport->poll(); },
               [&] { return !party.host.peerConnected(PlayerId { 4 }); }),
        "replacement stream cannot acknowledge unreceived authoritative state");
    expect(party.host.acknowledgedEvent(PlayerId { 4 }).value == 0
            && party.host.latestAuthoritativeEvent().value == 1
            && party.host.connectedPeerIds().size() == 2 && party.host.state() == NetworkLobbyState::Ready,
        "false replacement-stream ACK preserves other peers and canonical history");
}

void testReconnectCannotAcknowledgeOldStreamPresentation()
{
    for (bool endingAcknowledgement : { false, true }) {
        Party party;
        WorldSnapshot presentation = party.checkpoint();
        presentation.phase = SessionPhase::Ending;
        presentation.phaseRevision = 9;
        presentation.story.active = true;
        presentation.story.revision = 7;
        expect(party.host.sendAuthoritativeState(presentation), "host publishes presentation on original streams");
        auto& guest = party.guest(PlayerId { 4 });
        expect(guest.disconnectForReconnect(), "fourth slot disconnects without consuming original presentation");
        expect(waitUntil([&] { party.poll(); }, [&] { return !party.host.peerConnected(PlayerId { 4 }); }),
            "host retires the stream carrying unconsumed presentation");
        reattachGuest(party, PlayerId { 4 }, EventSequence {});
        auto stream = guest.takePeerStream(kHostPlayerId);
        expect(stream.has_value(), "negative presentation fixture obtains replacement client stream");
        ProtocolEnvelope acknowledgement;
        acknowledgement.kind = MessageKind::Snapshot;
        acknowledgement.sessionId = party.session;
        acknowledgement.sequence = stream->nextSendSequence;
        acknowledgement.payload = endingAcknowledgement
            ? Packet { 0, 4, 5, 0, 0, 0, 0, 9 }
            : Packet { 0, 4, 6, 0, 0, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 7 };
        Packet packet;
        expect(encodeEnvelope(acknowledgement, packet) == ProtocolError::None
                && stream->transport->send(std::move(packet)) == TransportSendResult::Sent,
            "replacement stream sends completion before recovery publication");
        expect(waitUntil([&] { party.poll(); stream->transport->poll(); }, [&] { return !party.host.peerConnected(PlayerId { 4 }); }),
            endingAcknowledgement ? "replacement stream cannot confirm ending published only on original stream"
                                  : "replacement stream cannot confirm story published only on original stream");
        expect(party.host.acknowledgedEndingPhaseRevision(PlayerId { 4 }) == 0
                && !party.host.takeStoryPresentationCompleted().has_value()
                && party.host.connectedPeerIds().size() == 2 && party.host.state() == NetworkLobbyState::Ready,
            "unpublished replacement-stream completion preserves honest peers and pending presentation");
    }
}

} // namespace

int main()
{
    try {
        testInitialClockKeepsLoadedDeadlines();
        testInitialCheckpointReadinessPerStream();
        testCommandsEventsCheckpointsAndTargetedRecovery();
        testSourceAndActorAuthentication();
        testAcknowledgementSpoofAndCommandQueueBounds();
        testRosterCredentials();
        testPregameChatHandoff();
        testTargetedCompleteSnapshotRecovery();
        testOverlappingIndependentRecoveries();
        testStalledReaderIsolationAndRecovery(PlayerId { 2 });
        testStalledReaderIsolationAndRecovery(PlayerId { 4 });
        testPendingCommandReconnect();
        testQueuedCommandReconnectPreservesHealthyPeer();
        testInflightCommandReconnectStreamOwnership();
        testUnpublishedAndFutureCompletionAcknowledgements();
        testDuplicateStoryAcknowledgementsDoNotStarvePeers();
        testNonJournaledEndingSurvivesReconnect();
        testReconnectCannotAcknowledgeUnpublishedState();
        testReconnectCannotAcknowledgeOldStreamPresentation();
        std::cout << "Four-player TLS gameplay lobby tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Four-player TLS gameplay lobby test failed: " << error.what() << '\n';
        return 1;
    }
}

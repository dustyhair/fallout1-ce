#include <array>
#include <iostream>
#include <string>
#include <vector>

#include "multiplayer/local_player_context.h"
#include "multiplayer/local_session.h"

using namespace fallout;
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

CharacterCreationSheet sheet(PlayerId id)
{
    CharacterCreationSheet value;
    value.playerId = id;
    value.name = "Player " + std::to_string(id.value);
    value.primaryStats = { 5, 5, 5, 5, 5, 5, 10 };
    value.taggedSkills = { SKILL_SMALL_GUNS, SKILL_FIRST_AID, SKILL_SPEECH };
    return value;
}

void testRoster(std::size_t count)
{
    // EntityRegistry treats native pointers as identities without dereferencing them.
    std::array<int, 4> bodies {};
    std::vector<std::pair<PlayerId, Object*>> actors;
    for (std::size_t index = 0; index < count; ++index) {
        actors.push_back({ PlayerId { static_cast<std::uint32_t>(index + 1) }, reinterpret_cast<Object*>(&bodies[index]) });
    }
    LocalSession session;
    expect(session.start(actors) == LocalSessionError::None, "bounded roster starts");
    expect(session.players().size() == count, "every player has independent state");
    expect(session.transitionTo(SessionPhase::Loading) == LocalSessionError::LobbyNotReady, "loading waits for every sheet");
    for (std::size_t index = 0; index < count; ++index) {
        const auto& actor = actors[index];
        expect(session.owns(actor.first, session.playerActorId(actor.first)), "actor ownership matches player");
        expect(bindLocalPlayer(session, actor.first) == LocalPlayerError::None && localPlayerActor() == actor.second,
            "local presentation binds each player independently");
        expect(session.submitCharacterSheet(sheet(actor.first)) == CharacterLobbyError::None, "roster character sheet accepted");
        expect(session.characterLobbyReady() == (index + 1 == count), "readiness requires complete roster");
    }
    expect(session.transportFor(kHostPlayerId) != nullptr || count > 2, "legacy two-player host stream retained");
    if (count > 2) expect(session.transportFor(kHostPlayerId) == nullptr, "multi-peer host requires explicit recipient");
    for (std::size_t index = 1; index < count; ++index) {
        auto id = actors[index].first;
        Packet packet { static_cast<std::uint8_t>(id.value) };
        expect(session.transportFor(id)->send(packet) == TransportSendResult::Sent, "peer sends independently");
        auto received = session.hostTransportForPeer(id)->receive();
        expect(received.has_value() && *received == packet, "packet reaches its corresponding host stream");
        for (std::size_t other = 1; other < count; ++other) {
            if (other != index) expect(!session.hostTransportForPeer(actors[other].first)->receive().has_value(), "peer packet cannot enter another stream");
        }
    }
    expect(session.transitionTo(SessionPhase::Loading) == LocalSessionError::None, "complete roster enters loading");
    expect(session.transitionTo(SessionPhase::Exploration) == LocalSessionError::None, "roster enters exploration");

    MultiplayerSaveSidecar saved;
    expect(captureMultiplayerSave(session.players(), 1, 123, saved) == MultiplayerSaveError::None, "all roster characters captured");
    LocalSession restored;
    expect(restored.start(actors) == LocalSessionError::None, "recovery roster starts");
    expect(restored.restorePlayerCharacters(saved) == LocalSessionError::None, "complete roster character state restores");
    for (const auto& actor : actors) {
        expect(restored.players().find(actor.first)->name == sheet(actor.first).name, "restored name belongs to correct player");
        expect(restored.players().find(actor.first)->build == session.players().find(actor.first)->build, "all restored builds match");
    }
    if (count > 2) {
        LocalSession pair;
        expect(pair.start(actors[0].second, actors[1].second) == LocalSessionError::None, "pair session starts");
        expect(pair.restorePlayerCharacters(saved) == LocalSessionError::InvalidSaveState, "pair cannot silently discard saved players");
        expect(pair.players().find(kHostPlayerId)->name.empty() && !pair.characterLobbyReady(), "rejected recovery leaves pair state unchanged");
        expect(pair.submitCharacterSheet(sheet(kHostPlayerId)) == CharacterLobbyError::None
            && pair.submitCharacterSheet(sheet(kGuestPlayerId)) == CharacterLobbyError::None, "pair characters prepared for save");
        MultiplayerSaveSidecar shortSave;
        expect(captureMultiplayerSave(pair.players(), 2, 456, shortSave) == MultiplayerSaveError::None, "pair save captured");
        const auto before = restored.players().find(kHostPlayerId)->build;
        expect(restored.restorePlayerCharacters(shortSave) == LocalSessionError::InvalidSaveState, "short save cannot partially restore larger roster");
        expect(restored.players().find(kHostPlayerId)->build == before, "rejected short save leaves build unchanged");
    }
    session.stop();
    expect(localPlayerActor() == nullptr, "stop clears local presentation binding");
    expect(session.transportFor(actors.back().first) == nullptr, "stop releases peer streams");
    expect(session.start(actors[0].second, actors[1].second) == LocalSessionError::None, "session can restart with two players");
    expect(session.submitCharacterSheet(sheet(kHostPlayerId)) == CharacterLobbyError::None
        && session.submitCharacterSheet(sheet(kGuestPlayerId)) == CharacterLobbyError::None
        && session.characterLobbyReady(), "restart resets expected lobby roster");
}
} // namespace

int main()
{
    for (std::size_t count = 2; count <= kMaximumSessionPlayers; ++count) testRoster(count);
    int first = 0;
    int second = 0;
    Object* a = reinterpret_cast<Object*>(&first);
    Object* b = reinterpret_cast<Object*>(&second);
    LocalSession invalid;
    expect(invalid.start({}) == LocalSessionError::InvalidPlayer, "empty roster rejected");
    expect(invalid.start({ { { 1 }, a } }) == LocalSessionError::InvalidPlayer, "single-player roster rejected");
    expect(invalid.start({ { { 1 }, a }, { { 3 }, b } }) == LocalSessionError::InvalidPlayer, "roster ID gap rejected");
    expect(invalid.start({ { { 2 }, a }, { { 1 }, b } }) == LocalSessionError::InvalidPlayer, "noncanonical roster rejected");
    expect(invalid.start(a, a) == LocalSessionError::SameActor, "duplicate native body rejected");
    expect(invalid.start(a, nullptr) == LocalSessionError::NullActor, "null native body rejected");
    expect(!invalid.isActive() && invalid.players().size() == 0, "invalid startup does not mutate session");
    expect(invalid.start(a, b) == LocalSessionError::None, "valid start succeeds after rejections");
    return failures == 0 ? 0 : 1;
}

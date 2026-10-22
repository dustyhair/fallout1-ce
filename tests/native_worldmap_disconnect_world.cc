// Actual native world state plus actual host runtime/lobby ingress. Only the
// subsequent simulation tick is stopped by the companion translation unit.
#include <cstring>

#include "multiplayer/network_world.cc"
#include "multiplayer/loopback_transport.h"

namespace fallout {
bool GNW95_isActive = false;
char GNW95_title[256];
namespace multiplayer {
bool prepareWorldMapDisconnectRuntime(const std::vector<CharacterCreationSheet>&,
    std::vector<NetworkPeerStream>);
bool pumpWorldMapDisconnectRuntime();
bool worldMapDisconnectPeersIsolated(PlayerId);
void stopWorldMapDisconnectRuntime();
}
}

namespace {
bool runCase(unsigned controller, unsigned dropped)
{
    using namespace fallout;
    using namespace fallout::multiplayer;
    std::array<Object, 4> actors {};
    std::vector<std::pair<PlayerId, Object*>> roster;
    std::vector<CharacterCreationSheet> sheets;
    std::vector<NetworkPeerStream> peers;
    std::array<std::unique_ptr<Transport>, 3> clients;
    WorldMapState originalMap;
    worldmap_capture_state(originalMap);
    WorldMapState terrain = originalMap;
    terrain.x = 725;
    terrain.y = 616;
    if (!worldmap_apply_state(terrain) || worldmap_multiplayer_position_is_city()) return false;
    for (unsigned i = 0; i < actors.size(); ++i) {
        auto& actor = actors[i];
        actor.id = i + 100;
        actor.sid = -1;
        actor.pid = actor.fid = 0x1000000;
        actor.tile = 20000 + i;
        actor.data.critter.hp = 30;
        roster.emplace_back(PlayerId { i + 1 }, &actor);
        CharacterCreationSheet sheet;
        sheet.playerId = PlayerId { i + 1 };
        sheet.name = "Player";
        sheet.primaryStats = { 5, 5, 5, 5, 5, 5, 10 };
        sheet.taggedSkills = { 0, 6, 14 };
        sheets.push_back(sheet);
        if (i != 0) {
            auto pair = createLoopbackTransportPair();
            peers.push_back({ PlayerId { i + 1 }, std::move(pair.first) });
            clients[i - 1] = std::move(pair.second);
        }
    }
    obj_dude = &actors[0];
    if (session.start(roster) != LocalSessionError::None
        || bindLocalPlayer(session, kHostPlayerId) != LocalPlayerError::None
        || session.applyAuthoritativePhase(SessionPhase::Transition, 2) != LocalSessionError::None
        || !prepareWorldMapDisconnectRuntime(sheets, std::move(peers))) return false;
    worldMode = NetworkLaunchMode::Host;
    worldLocalPlayerId = kHostPlayerId;
    for (unsigned i = 1; i < actors.size(); ++i) remoteActors.emplace(i + 1, &actors[i]);
    const EntityId originalProposer = session.playerActorId(PlayerId { controller });
    approvedWorldMapProposerActorId = originalProposer;
    approvedWorldMapProposalSequence = CommandSequence { 7 };
    activeSharedModal = ActiveSharedModal { originalProposer, SharedModalKind::WorldMap };
    selectedWorldMapRoute = std::make_pair(100, 100);
    worldMapDeparted = false;
    const auto originalActors = actors;
    clients[dropped - 2]->close();
    const bool takeover = controller == dropped;
    const unsigned expected = takeover ? 1 : controller;
    bool passed = pumpWorldMapDisconnectRuntime()
        && worldMapDisconnectPeersIsolated(PlayerId { dropped })
        && networkWorldWorldMapControllerActor() == &actors[expected - 1]
        && networkWorldLocalWorldMapController() == (expected == 1)
        && approvedWorldMapProposerActorId == originalProposer
        && approvedWorldMapProposalSequence == CommandSequence { 7 }
        && selectedWorldMapRoute == std::make_pair(100, 100)
        && session.phase() == SessionPhase::Transition && session.phaseRevision() == 2
        && std::memcmp(actors.data(), originalActors.data(), sizeof(actors)) == 0;
    if (takeover) {
        auto event = networkWorldTakeDeferredEvent();
        const auto* presentation = event.has_value()
            ? std::get_if<SharedModalStateChangedEvent>(&event->payload) : nullptr;
        passed = passed && presentation != nullptr && event->causedBy == CommandSequence { 7 }
            && presentation->actorId == session.playerActorId(kHostPlayerId)
            && presentation->kind == SharedModalKind::WorldMap && presentation->open
            && presentation->phase == SessionPhase::Transition && presentation->phaseRevision == 2;
    }
    // A second ingress pass must not repeat the takeover presentation.
    passed = pumpWorldMapDisconnectRuntime() && !networkWorldTakeDeferredEvent().has_value()
        && worldMapDisconnectPeersIsolated(PlayerId { dropped }) && passed;
    const auto hostRoute = commandExecutor.setWorldMapRoute(&actors[0], { 725, 616, false });
    passed = passed && (hostRoute == CommandExecutionStatus::Applied) == (expected == 1);
    if (takeover) {
        passed = passed && commandExecutor.setWorldMapRoute(&actors[controller - 1], { 700, 600, false })
            == CommandExecutionStatus::InvalidAction && selectedWorldMapRoute == std::make_pair(725, 616);
    }
    const auto hostClose = commandExecutor.setSharedModal(&actors[0], { SharedModalKind::WorldMap, false });
    passed = passed && (hostClose.status == CommandExecutionStatus::Applied) == (expected == 1);
    if (expected == 1) {
        passed = passed && !activeSharedModal.has_value() && !selectedWorldMapRoute.has_value()
            && session.phase() == SessionPhase::Exploration;
    } else {
        passed = passed && activeSharedModal.has_value()
            && activeSharedModal->actorId == originalProposer
            && session.phase() == SessionPhase::Transition;
    }
    std::printf("NATIVE_WORLDMAP_DISCONNECT_%s controller=%u dropped=%u expected_controller=%u host_route_close=%u remaining_peers=2\n",
        passed ? "PASS" : "FAIL", controller, dropped, expected, expected == 1);
    stopWorldMapDisconnectRuntime();
    remoteActors.clear();
    session.stop();
    obj_dude = nullptr;
    activeSharedModal.reset();
    approvedWorldMapProposerActorId = {};
    approvedWorldMapProposalSequence = {};
    selectedWorldMapRoute.reset();
    deferredEvents.clear();
    worldMode = NetworkLaunchMode::Disabled;
    return worldmap_apply_state(originalMap) && passed;
}
}

int main()
{
    bool passed = runCase(1, 4);
    passed = runCase(3, 4) && passed;
    passed = runCase(3, 3) && passed;
    passed = runCase(4, 4) && passed;
    return passed ? 0 : 1;
}

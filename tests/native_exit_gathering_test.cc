// Exercise the actual exit-readiness query and native hex distances. No map
// files or networking are involved. Only the busy-animation query is adapted.
#define anim_busy gatheringAnimationBusy
#include "multiplayer/network_world.cc"
#undef anim_busy
#include "game/config.h"
#include "game/gconfig.h"

#include <cstring>
#include <stdexcept>

namespace fallout {
bool GNW95_isActive = false;
char GNW95_title[256];
static Object* busyActor;
int gatheringAnimationBusy(Object* actor) { return actor == busyActor ? -1 : 0; }

static void check(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}

static void runControl(unsigned local)
{
    using namespace multiplayer;
    std::array<Object, 4> actors {};
    std::vector<std::pair<PlayerId, Object*>> roster;
    const int exitTile = 20100;
    for (unsigned i = 0; i < actors.size(); ++i) {
        actors[i].id = 100 + i;
        actors[i].pid = actors[i].fid = 0x01000000;
        actors[i].sid = -1;
        actors[i].tile = exitTile + (static_cast<int>(i) - static_cast<int>(local - 1)) * 200;
        actors[i].elevation = 0;
        roster.emplace_back(PlayerId { i + 1 }, &actors[i]);
    }
    check(session.start(roster) == LocalSessionError::None, "start roster");
    check(bindLocalPlayer(session, PlayerId { local }) == LocalPlayerError::None, "bind logical player");
    worldMode = NetworkLaunchMode::Host;
    check(session.applyAuthoritativePhase(SessionPhase::Exploration, 2) == LocalSessionError::None, "enter exploration");
    obj_dude = &actors[0];
    Object exit {};
    exit.pid = 0x05000010;
    exit.fid = 0x05000000;
    exit.tile = exitTile;
    exit.data.misc.map = 1;
    exit.data.misc.tile = 21000;
    exit.data.misc.elevation = 0;
    exit.data.misc.rotation = 0;
    auto registered = session.entities().registerObject(&exit);
    check(static_cast<bool>(registered), "register exit");
    worldExitGrids.emplace_back(registered.entityId, &exit);

    std::array<unsigned char, sizeof(actors)> before;
    std::memcpy(before.data(), actors.data(), before.size());
    auto state = networkWorldExitGatheringState(PlayerId { local });
    check(state.has_value() && state->exitId == registered.entityId
        && state->missingPlayers.empty(), "nearby four-player exit not ready");
    check(networkWorldReadyLocalExitGrid() == registered.entityId, "local readiness disagrees");
    busyActor = &actors[local - 1];
    check(networkWorldExitGatheringState(PlayerId { local }).has_value(), "fidget erased location diagnostics");
    check(!networkWorldReadyLocalExitGrid().has_value(), "busy actor authorized an exit");
    busyActor = nullptr;
    check(!networkWorldExitGatheringState(PlayerId { 99 }).has_value(), "unknown player has exit");
    check(std::memcmp(before.data(), actors.data(), before.size()) == 0, "readiness mutated an actor");

    const unsigned distant = local % 4;
    const unsigned upstairs = (local + 1) % 4;
    const int oldDistant = actors[distant].tile;
    const int oldUpstairs = actors[upstairs].tile;
    actors[distant].tile = exitTile + 1000;
    actors[upstairs].tile = exitTile;
    actors[upstairs].elevation = 1;
    check(tile_dist(actors[distant].tile, exitTile) == 5, "native distance fixture");
    state = networkWorldExitGatheringState(PlayerId { local });
    std::vector<PlayerId> expected { PlayerId { distant + 1 }, PlayerId { upstairs + 1 } };
    std::sort(expected.begin(), expected.end(), [](PlayerId a, PlayerId b) { return a.value < b.value; });
    check(state.has_value() && state->missingPlayers == expected,
        "missing list must contain distant and wrong-level canonical players");
    busyActor = &actors[local - 1];
    check(networkWorldExitGatheringState(PlayerId { local })->missingPlayers == expected,
        "fidget changed the missing-player hint");
    busyActor = nullptr;
    check(!networkWorldReadyLocalExitGrid().has_value(), "unready exit was authorized");
    check(actors[distant].tile == exitTile + 1000 && actors[upstairs].elevation == 1,
        "query moved a missing actor");

    actors[distant].tile = exitTile + 800;
    actors[upstairs].tile = oldUpstairs;
    actors[upstairs].elevation = 0;
    check(tile_dist(actors[distant].tile, exitTile) == 4, "native radius boundary fixture");
    check(networkWorldReadyLocalExitGrid() == registered.entityId, "four-hex boundary rejected");
    actors[distant].tile = oldDistant;
    const auto revision = session.phaseRevision();
    check(session.transitionTo(SessionPhase::Combat) == LocalSessionError::None, "enter combat");
    check(!networkWorldExitGatheringState(PlayerId { local }).has_value(), "combat leaked exit status");
    check(session.phaseRevision() == revision + 1, "query changed revision");
    check(session.transitionTo(SessionPhase::Exploration) == LocalSessionError::None, "return to exploration");
    exit.data.misc.map = 2;
    exit.data.misc.tile = -1;
    check(!networkWorldExitGatheringState(PlayerId { local }).has_value(), "invalid destination offered gathering");
    exit.data.misc.map = -2;
    check(networkWorldReadyLocalExitGrid() == registered.entityId, "world-map exit not recognized");
    actors[local - 1].tile += 200;
    check(!networkWorldExitGatheringState(PlayerId { local }).has_value(), "off-grid actor has exit prompt");

    pendingWorldMapProposal.emplace();
    pendingWorldMapProposal->proposerActorId = session.playerActorId(PlayerId { local });
    pendingWorldMapProposal->readyPlayers.insert(PlayerId { local });
    pendingWorldMapProposal->readyPlayers.insert(PlayerId { distant + 1 });
    expected = { PlayerId { local }, PlayerId { distant + 1 } };
    std::sort(expected.begin(), expected.end(), [](PlayerId a, PlayerId b) { return a.value < b.value; });
    check(networkWorldWorldMapReadyPlayers() == expected, "approval list lost canonical player identity/order");
    worldMode = NetworkLaunchMode::Join;
    check(networkWorldWorldMapReadyPlayers().empty(), "replica invented a partial approval list");
    worldMode = NetworkLaunchMode::Host;
    pendingWorldMapProposal.reset();
    check(networkWorldWorldMapReadyPlayers().empty(), "withdrawn proposal retained approvals");

    worldExitGrids.clear();
    session.stop();
    obj_dude = nullptr;
    check(!networkWorldExitGatheringState(PlayerId { local }).has_value(), "stopped session has gathering");
    std::printf("NATIVE_EXIT_GATHERING_PASS local=%u radius=4 wrong_level=1 canonical_ids=1 readonly=1\n", local);
}
} // namespace fallout

int main()
{
    std::array<unsigned char, 640 * 380> screen {};
    try {
        fallout::check(fallout::config_init(&fallout::game_config), "native tile config");
        fallout::check(fallout::config_set_string(&fallout::game_config,
            GAME_CONFIG_SYSTEM_KEY, GAME_CONFIG_EXECUTABLE_KEY, "game"), "native tile executable");
        fallout::check(fallout::tile_init(nullptr, 100, 100, 200, 200,
            screen.data(), 640, 380, 640, nullptr) == 0, "native hex geometry");
        for (unsigned player = 1; player <= 4; ++player) fallout::runControl(player);
        fallout::config_exit(&fallout::game_config);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "NATIVE_EXIT_GATHERING_FAIL %s\n", error.what());
        return 1;
    }
    return 0;
}

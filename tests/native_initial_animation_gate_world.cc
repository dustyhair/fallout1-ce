// Compile the actual world and animation guards with asset-free native actors.
#include "multiplayer/network_world.cc"
#include "game/anim.cc"
#include "multiplayer/loopback_transport.h"
namespace fallout {
bool GNW95_isActive = false;
char GNW95_title[256];
namespace multiplayer {
bool prepareInitialAnimationRuntime(const std::vector<CharacterCreationSheet>&, std::vector<NetworkPeerStream>);
void initialAnimationRuntimeState(bool, bool, bool);
void finishInitialAnimationRuntime();
} }
int main()
{
    using namespace fallout;
    using namespace fallout::multiplayer;
    std::array<Object, 4> actors {};
    std::vector<std::pair<PlayerId, Object*>> roster;
    std::vector<CharacterCreationSheet> sheets;
    std::vector<NetworkPeerStream> streams;
    std::vector<std::unique_ptr<Transport>> clients;
    for (unsigned i = 0; i < 4; ++i) {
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
            streams.push_back({ PlayerId { i + 1 }, std::move(pair.first) });
            clients.push_back(std::move(pair.second));
        }
    }
    obj_dude = &actors[0];
    if (session.start(roster) != LocalSessionError::None
        || bindLocalPlayer(session, kHostPlayerId) != LocalPlayerError::None
        || !prepareInitialAnimationRuntime(sheets, std::move(streams))) return 1;
    worldMode = NetworkLaunchMode::Host;
    worldLocalPlayerId = kHostPlayerId;
    for (unsigned i = 1; i < 4; ++i) remoteActors.emplace(i + 1, &actors[i]);
    auto enteredAnimation = [] {
        curr_sad = 1;
        sad[0].field_20 = -1000; // Inert slot still proves the actual function body ran.
        anim_in_bk = false;
        object_animate();
        bool ran = curr_sad == 0;
        curr_sad = 0;
        anim_in_bk = 0;
        return ran;
    };
    initialAnimationRuntimeState(true, false, false);
    bool passed = networkRuntimeSimulationStopped() && !networkRuntimeInitialAnimationDrainAllowed() && !enteredAnimation();
    initialAnimationRuntimeState(true, true, false);
    bool drain = networkRuntimeSimulationStopped() && networkRuntimeInitialAnimationDrainAllowed() && enteredAnimation();
    passed = drain && passed;
    game_user_wants_to_quit = 2;
    passed = !networkRuntimeInitialAnimationDrainAllowed() && !enteredAnimation() && passed;
    game_user_wants_to_quit = 0;
    actors[2].data.critter.combat.results = DAM_DEAD;
    passed = !networkRuntimeInitialAnimationDrainAllowed() && !enteredAnimation() && passed;
    actors[2].data.critter.combat.results = 0;
    initialAnimationRuntimeState(true, true, true);
    passed = networkRuntimeSimulationStopped() && !networkRuntimeInitialAnimationDrainAllowed() && !enteredAnimation() && passed;
    initialAnimationRuntimeState(false, true, false);
    passed = networkRuntimeSimulationStopped() && !networkRuntimeInitialAnimationDrainAllowed() && !enteredAnimation() && passed;
    finishInitialAnimationRuntime();
    remoteActors.clear();
    session.stop();
    obj_dude = nullptr;
    worldMode = NetworkLaunchMode::Disabled;
    std::printf("NATIVE_INITIAL_ANIMATION_GATE_%s ordinary_hold=1 setup_only=1 quit_stop=1 defeat_stop=1 capacity_stop=1 actual_animation_function=1\n", passed ? "PASS" : "FAIL");
    return passed ? 0 : 1;
}

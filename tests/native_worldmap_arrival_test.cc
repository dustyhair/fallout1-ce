// Exercise the actual native route initializer, Bresenham walk and host travel
// adapter. Only world queries and clock/queue services are adapted.
#include "game/worldmap.cc"

#include <array>
#include <cstdio>
#include <stdexcept>

namespace fallout {
Object* obj_dude = nullptr;
int* game_global_vars = nullptr;
int game_user_wants_to_quit = 0;
unsigned char WALKMASK_MASK_DATA[1500][133] {};
static int clockTime = 1000000;
static unsigned queueQueries = 0;
int game_time() { return clockTime; }
void set_game_time(int value) { clockTime = value; }
int queue_next_time() { ++queueQueries; return 0; }
int queue_process() { throw std::runtime_error("unexpected native queue dispatch"); }
int skill_level(Object*, int) { return 100; }
int perk_level(int) { return 0; }
int stat_level(Object*, int) { return 5; }
int roll_random(int, int maximum) { return maximum; }
int partyMemberRestingHeal(int) { return 0; }
namespace multiplayer {
NetworkLaunchMode networkRuntimeMode() { return NetworkLaunchMode::Host; }
bool networkRuntimeSimulationStopped() { return false; }
bool networkWorldPartyDefeated() { return false; }
Object* networkWorldWorldMapControllerActor() { return obj_dude; }
ScopedActorPlayerContext::ScopedActorPlayerContext(Object*) {}
} // namespace multiplayer
} // namespace fallout

int main()
{
    using namespace fallout;
    Object player {};
    obj_dude = &player;
    std::array<int, 1000> globals {};
    globals[GVAR_VAULT_WATER] = 150;
    game_global_vars = globals.data();
    // The first route reproduces the ordinary Shady Sands arrival: native
    // walking exhausts its line at (1074,78), one pixel short of the click.
    constexpr int routes[][4] = {
        { 1163, 75, 1074, 79 }, { 1074, 79, 1163, 75 },
        { 1100, 600, 1153, 617 }, { 1153, 617, 1100, 600 },
        { 1100, 600, 1117, 653 }, { 1117, 653, 1100, 600 },
        { 1100, 600, 1150, 600 }, { 1100, 600, 1100, 650 },
        { 1100, 600, 1100, 600 },
    };
    unsigned cases = 0;
    try {
        for (const auto& route : routes) {
            world_xpos = route[0];
            world_ypos = route[1];
            clockTime = 1000000;
            game_user_wants_to_quit = 0;
            if (!worldmap_authoritative_travel_begin(route[2], route[3]))
                throw std::runtime_error("native route initialization failed");
            bool arrived = false;
            for (unsigned step = 0; step < 500; ++step) {
                const int beforeX = world_xpos, beforeY = world_ypos, beforeTime = game_time();
                const unsigned beforeQueue = queueQueries;
                auto result = worldmap_authoritative_travel_step();
                WorldMapState world;
                WorldMapTravelProgress progress;
                worldmap_capture_state(world);
                worldmap_capture_travel_progress(progress);
                if (!worldmap_validate_travel_progress(progress, world)) {
                    std::fprintf(stderr, "NATIVE_WORLDMAP_ARRIVAL_FAIL case=%u step=%u index=%d delta=%d,%d position=%d,%d target=%d,%d\n",
                        cases, step, progress.lineIndex, progress.deltaX, progress.deltaY,
                        world.x, world.y, route[2], route[3]);
                    throw std::runtime_error("native exhausted route remained active with an invalid line index");
                }
                if (result.status == WorldMapTravelStepStatus::Arrived) {
                    if (progress.active || std::abs(result.x - route[2]) > 1 || std::abs(result.y - route[3]) > 1)
                        throw std::runtime_error("arrival changed the native endpoint or retained active progress");
                    if (beforeX == world_xpos && beforeY == world_ypos
                        && (beforeTime != game_time() || beforeQueue != queueQueries))
                        throw std::runtime_error("exhausted route advanced time or dispatched queue services");
                    const int stoppedTime = game_time();
                    if (worldmap_authoritative_travel_step().status != WorldMapTravelStepStatus::Invalid
                        || game_time() != stoppedTime)
                        throw std::runtime_error("completed route resumed advancing time");
                    arrived = true;
                    break;
                }
                if (result.status != WorldMapTravelStepStatus::Moving)
                    throw std::runtime_error("unexpected native travel outcome");
            }
            if (!arrived) throw std::runtime_error("bounded route failed to arrive");
            ++cases;
        }
        std::printf("NATIVE_WORLDMAP_ARRIVAL_PASS cases=%u native_initializer_and_walk=1 exhausted_line_stops=1 zero_motion_clock_held=1 strict_progress_validation=1\n", cases);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}

// Exercise the native midnight dispatcher, replacing only its world and I/O
// dependencies. Section garbage collection drops unrelated script entry points.
#include "game/scripts.cc"

#include <array>
#include <cstdio>

namespace fallout {

Object* obj_dude = nullptr;
MapHeader map_data {};
int game_user_wants_to_quit = 0;
int* game_global_vars = nullptr;

static std::array<Object, 4> actors;
static std::vector<Object*> checked;
static std::size_t rosterSize = 0;
static bool replica = false;
static bool missingThirdActor = false;
static int localRadiationResult = 0;
static int cleared = 0;
static int scheduled = 0;

int obj_unjam_all_locks() { return 0; }
int debug_printf(const char*, ...) { return 0; }
bool dialog_active() { return false; }
bool gmovie_has_been_played(int) { return false; }
int gmovie_play(int, int) { return -1; }
void tile_refresh_display() {}
int critter_check_rads(Object* actor)
{
    checked.push_back(actor);
    return actor == obj_dude ? localRadiationResult : 0;
}
void queue_clear_type(int type, QueueEventHandler*)
{
    if (type == EVENT_TYPE_GAME_TIME) ++cleared;
}
int queue_add(int, Object* owner, void*, int type)
{
    if (type == EVENT_TYPE_GAME_TIME && owner == nullptr) ++scheduled;
    return 0;
}

namespace multiplayer {
bool networkRuntimeIsGuestReplica() { return replica; }
std::vector<PlayerId> networkWorldPlayerIds()
{
    std::vector<PlayerId> players;
    for (std::size_t index = 0; index < rosterSize; ++index)
        players.push_back(PlayerId { static_cast<std::uint32_t>(index + 1) });
    return players;
}
Object* networkWorldPlayerActor(PlayerId id)
{
    if (id.value == 0 || id.value > rosterSize || (missingThirdActor && id.value == 3)) return nullptr;
    return &actors[id.value - 1];
}
} // namespace multiplayer
} // namespace fallout

int main()
{
    using namespace fallout;
    int globals[1000] {};
    globals[GVAR_FIND_WATER_CHIP] = 2;
    game_global_vars = globals;
    bool passed = true;
    auto check = [&](const char* name, std::size_t count, std::size_t local, bool guest, bool missing,
                     const std::vector<Object*>& expected, int localResult = 0) {
        rosterSize = count;
        replica = guest;
        missingThirdActor = missing;
        localRadiationResult = localResult;
        obj_dude = &actors[local - 1];
        checked.clear();
        cleared = scheduled = 0;
        bool result = gtime_q_process(nullptr, nullptr) == localResult
            && checked == expected && cleared == 1 && scheduled == 1;
        std::printf("NATIVE_ROSTER_MIDNIGHT_%s case=%s checked=%zu expected=%zu timer_rescheduled=%d\n",
            result ? "PASS" : "FAIL", name, checked.size(), expected.size(), cleared == 1 && scheduled == 1);
        passed = result && passed;
    };
    check("singleplayer", 0, 1, false, false, { &actors[0] });
    check("three_player_host", 3, 1, false, false, { &actors[0], &actors[1], &actors[2] });
    check("four_player_host", 4, 1, false, false, { &actors[0], &actors[1], &actors[2], &actors[3] });
    check("third_actor_native_object", 4, 3, false, false, { &actors[2], &actors[0], &actors[1], &actors[3] });
    check("local_callback_result", 4, 1, false, false, { &actors[0], &actors[1], &actors[2], &actors[3] }, 1);
    check("third_player_replica", 4, 3, true, false, { &actors[2] });
    check("fourth_player_replica", 4, 4, true, false, { &actors[3] });
    check("missing_actor", 4, 1, false, true, { &actors[0], &actors[1], &actors[3] });
    game_global_vars = nullptr;
    obj_dude = nullptr;
    return passed ? 0 : 1;
}

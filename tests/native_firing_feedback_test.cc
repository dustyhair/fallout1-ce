// Exercise native hover validation, accuracy, obstruction walking and RNG.
// Only item/map queries and the player registry are fixtures.
#include "game/combat.cc"
#include "game/roll.cc"

#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>

namespace fallout {
Object* obj_dude = nullptr;
Config game_config {};
static Object weapon {};
static Object target {};
static Object* hoveredTarget = &target;
static std::array<Object, 4> players {};
static std::array<multiplayer::PlayerCharacterState, 4> states {};
static std::vector<Object*> path;
static int attackType = ATTACK_TYPE_RANGED;
static bool registryActive = true;
static bool attackSelected = true;
static int ammo = 6;
static unsigned pathQueries = 0;
static unsigned randomDraws = 0;

int intface_get_attack(int* hitMode, bool* aiming)
{
    *hitMode = HIT_MODE_RIGHT_WEAPON_PRIMARY;
    *aiming = false;
    return attackSelected ? 0 : -1;
}
Object* item_hit_with(Object*, int) { return &weapon; }
int item_w_is_2handed(Object*) { return 0; }
int item_w_mp_cost(Object*, int, bool) { return 5; }
int item_w_range(Object*, int) { return 20; }
int item_w_subtype(Object*, int) { return attackType; }
int item_w_max_ammo(Object*) { return 12; }
int item_w_curr_ammo(Object*) { return ammo; }
int item_w_skill_level(Object*, int) { return 60; }
int item_w_perk(Object*) { return -1; }
int item_w_min_st(Object*) { return 0; }
int obj_dist(Object*, Object*) { return 4; }
int obj_get_visible_light(Object*) { return 65536; }
int stat_level(Object*, int stat) { return stat == STAT_PERCEPTION ? 5 : 0; }
int skill_level(Object*, int) { return 60; }
int perk_level(int) { return 0; }
int trait_level(int) { return 0; }
bool config_get_value(Config*, const char*, const char*, int*) { return false; }
int debug_printf(const char*, ...) { return 0; }
void engineExecutionProbeRecordRandomDraw() { ++randomDraws; }
int make_straight_path(Object* actor, int from, int to, StraightPathNode* nodes, Object** found, int interval)
{
    assert(actor == obj_dude && nodes == nullptr && interval == 32);
    ++pathQueries;
    *found = nullptr;
    for (auto* obstacle : path) {
        if (obstacle->tile > from && obstacle->tile <= to) {
            *found = obstacle;
            break;
        }
    }
    return 0;
}
namespace multiplayer {
PlayerCharacterState* playerStateForActor(const Object* actor)
{
    if (registryActive)
        for (unsigned i = 0; i < players.size(); ++i)
            if (actor == &players[i]) return &states[i];
    return nullptr;
}
ScopedActorPlayerContext::ScopedActorPlayerContext(Object*) {}
ScopedActingPlayerContext::~ScopedActingPlayerContext() {}
} // namespace multiplayer
} // namespace fallout

int main()
{
    using namespace fallout;
    for (unsigned i = 0; i < players.size(); ++i) {
        states[i].id = multiplayer::PlayerId { i + 1 };
        players[i].fid = OBJ_TYPE_CRITTER << 24;
        players[i].tile = 102 + i;
        players[i].data.critter.combat.ap = 10;
    }
    target.tile = 110;
    target.fid = OBJ_TYPE_CRITTER << 24;
    Object npc {};
    npc.tile = 101;
    npc.fid = OBJ_TYPE_CRITTER << 24;
    Object wall {};
    wall.tile = 100;
    wall.fid = OBJ_TYPE_SCENERY << 24;
    unsigned cases = 0;
    auto hover = [&](Object* expectedPlayer, bool valid = true) {
        auto actorsBefore = players;
        auto targetBefore = target;
        roll_set_seed(123456);
        const int seedBefore = idum;
        const int stateBefore = iy;
        std::array<int, 32> tableBefore;
        std::copy(std::begin(iv), std::end(iv), tableBefore.begin());
        const unsigned drawsBefore = randomDraws;
        int nativeAccuracy = -999;
        int observedAccuracy = -999;
        assert(combat_to_hit(hoveredTarget, &nativeAccuracy) == valid);
        Object* obstruction = &wall;
        assert(combat_to_hit(hoveredTarget, &observedAccuracy, &obstruction) == valid);
        assert(obstruction == expectedPlayer && nativeAccuracy == observedAccuracy);
        assert(idum == seedBefore && iy == stateBefore && randomDraws == drawsBefore);
        assert(std::equal(std::begin(iv), std::end(iv), tableBefore.begin()));
        assert(std::memcmp(players.data(), actorsBefore.data(), sizeof(players)) == 0);
        assert(std::memcmp(&target, &targetBefore, sizeof(target)) == 0);
        ++cases;
        return nativeAccuracy;
    };
    for (unsigned shooter = 0; shooter < players.size(); ++shooter) {
        obj_dude = &players[shooter];
        obj_dude->tile = 90;
        path.clear();
        int clearAccuracy = hover(nullptr);
        for (unsigned blocker = 0; blocker < players.size(); ++blocker) {
            if (blocker == shooter) continue;
            path = { &players[blocker], &target };
            assert(hover(&players[blocker]) == clearAccuracy - 10);
            path = { &npc, &players[blocker], &target };
            assert(hover(&players[blocker]) == clearAccuracy - 20);
        }
        obj_dude->tile = 102 + shooter;
    }
    obj_dude = &players[0];
    obj_dude->tile = 90;
    path = { &npc, &target };
    hover(nullptr); // NPCs retain their native penalty without a player warning.
    path = { &players[1], &players[2], &target };
    hover(&players[1]); // First intervening player, even with several players.
    path = { &wall, &players[1], &target };
    hover(nullptr, false);
    hoveredTarget = &players[1];
    path = { hoveredTarget };
    hover(nullptr); // The selected target is never an obstruction.
    hoveredTarget = &target;
    path = { &players[1], &target };
    attackType = ATTACK_TYPE_MELEE;
    hover(nullptr);
    attackType = ATTACK_TYPE_THROW;
    hover(&players[1]);
    attackType = ATTACK_TYPE_RANGED;
    ammo = 0;
    hover(nullptr, false);
    ammo = 6;
    attackSelected = false;
    hover(nullptr, false);
    attackSelected = true;
    registryActive = false;
    hover(nullptr); // Single player keeps native chance and no warning.
    assert(pathQueries > 0);
    std::printf("NATIVE_FIRING_FEEDBACK_PASS cases=%u native_chance_ap_rng_unchanged=1 all_player_pairs=1\n", cases);
}

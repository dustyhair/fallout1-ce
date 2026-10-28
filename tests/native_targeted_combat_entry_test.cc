// Run the actual combat preflight and obstruction walk. Only native item and
// map queries are adapted, so AP entry policy cannot bypass other shot checks.
#include "game/combat.cc"

#include <cstdio>
#include <stdexcept>

namespace fallout {
static Object weapon {};
static Object obstacle {};
static int requiredAp = 5;
static int weaponRange = 20;
static int distanceToTarget = 4;
static int loadedAmmo = 6;
static bool twoHanded = false;
static bool blocked = false;
static unsigned pathQueries = 0;

Object* item_hit_with(Object*, int) { return &weapon; }
int item_w_is_2handed(Object*) { return twoHanded; }
int item_w_mp_cost(Object*, int, bool aiming) { return requiredAp + (aiming ? 1 : 0); }
int item_w_range(Object*, int) { return weaponRange; }
int obj_dist(Object*, Object*) { return distanceToTarget; }
int item_w_subtype(Object*, int) { return ATTACK_TYPE_RANGED; }
int item_w_max_ammo(Object*) { return 12; }
int item_w_curr_ammo(Object*) { return loadedAmmo; }
int make_straight_path(Object*, int, int, StraightPathNode*, Object** found, int)
{
    ++pathQueries;
    *found = blocked ? &obstacle : nullptr;
    return 0;
}

namespace multiplayer {
PlayerCharacterState* playerStateForActor(const Object*) { return nullptr; }
} // namespace multiplayer
} // namespace fallout

int main()
{
    using namespace fallout;
    Object attacker {};
    Object defender {};
    attacker.tile = 100;
    defender.tile = 104;
    obstacle.fid = OBJ_TYPE_SCENERY << 24;
    obstacle.tile = 102;
    unsigned cases = 0;
    auto check = [&](int expected, bool preflight = true, bool aiming = false) {
        const int ap = attacker.data.critter.combat.ap;
        const int flags = attacker.data.critter.combat.results;
        int actual = preflight
            ? combat_check_bad_shot(&attacker, &defender, HIT_MODE_RIGHT_WEAPON_PRIMARY, aiming, false)
            : combat_check_bad_shot(&attacker, &defender, HIT_MODE_RIGHT_WEAPON_PRIMARY, aiming);
        if (actual != expected || attacker.data.critter.combat.ap != ap
            || attacker.data.critter.combat.results != flags) {
            std::fprintf(stderr, "NATIVE_TARGETED_COMBAT_ENTRY_FAIL case=%u expected=%d actual=%d ap=%d/%d\n",
                cases, expected, actual, ap, attacker.data.critter.combat.ap);
            throw std::runtime_error("native shot validation changed an unrelated guard or actor state");
        }
        ++cases;
    };
    try {
        // AP is a stale remainder from the previous battle in exploration.
        attacker.data.critter.combat.ap = 0;
        check(COMBAT_BAD_SHOT_NOT_ENOUGH_AP, false);
        check(COMBAT_BAD_SHOT_OK);
        check(COMBAT_BAD_SHOT_OK, true, true);
        weaponRange = 3;
        check(COMBAT_BAD_SHOT_OUT_OF_RANGE);
        weaponRange = 20;
        loadedAmmo = 0;
        check(COMBAT_BAD_SHOT_NO_AMMO);
        loadedAmmo = 6;
        blocked = true;
        const auto beforeBlocked = pathQueries;
        check(COMBAT_BAD_SHOT_AIM_BLOCKED);
        if (pathQueries != beforeBlocked + 1) throw std::runtime_error("actual native obstruction traversal not exercised");
        blocked = false;
        defender.data.critter.combat.results = DAM_DEAD;
        check(COMBAT_BAD_SHOT_ALREADY_DEAD);
        defender.data.critter.combat.results = 0;
        attacker.data.critter.combat.results = DAM_CRIP_ARM_LEFT | DAM_CRIP_ARM_RIGHT;
        check(COMBAT_BAD_SHOT_BOTH_ARMS_CRIPPLED);
        attacker.data.critter.combat.results = DAM_CRIP_ARM_LEFT;
        twoHanded = true;
        check(COMBAT_BAD_SHOT_ARM_CRIPPLED);
        twoHanded = false;
        check(COMBAT_BAD_SHOT_OK);
        attacker.data.critter.combat.results = 0;
        attacker.data.critter.combat.ap = 5;
        check(COMBAT_BAD_SHOT_OK, false);
        check(COMBAT_BAD_SHOT_NOT_ENOUGH_AP, false, true);
        check(COMBAT_BAD_SHOT_OK, true, true);
        std::printf("NATIVE_TARGETED_COMBAT_ENTRY_PASS cases=%u stale_ap_ignored_only_at_entry=1 range_ammo_block_injury_dead_guards=1 native_ap_unchanged=1\n", cases);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}

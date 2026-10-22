// Exercise the actual native first-companion and rest paths. Only external
// engine adapters are replaced; section GC drops unrelated party functions.
#include "game/party.cc"

#include <array>
#include <cstdio>

namespace fallout {
Object* obj_dude = nullptr;
static std::array<Object, 4> humans {};
static Object companion {};
static unsigned localId = 1;
static bool worldActive = true;
static std::vector<Object*> healed;

int debug_printf(const char*, ...) { return 0; }
char* critter_name(Object*) { static char name[] = "fixture"; return name; }
int scr_ptr(int, Script**) { return -1; }
int combatai_switch_team(Object* actor, int team)
{
    actor->data.critter.combat.team = team;
    return 0;
}
int stat_level(Object*, int stat) { return stat == STAT_HEALING_RATE ? 1 : 0; }
int critter_adjust_hits(Object* actor, int amount)
{
    healed.push_back(actor);
    actor->data.critter.hp += amount;
    return 0;
}

namespace multiplayer {
bool networkWorldActive() { return worldActive; }
bool networkWorldReplicaSessionActive() { return localId != 1; }
Object* networkWorldPlayerActor(PlayerId id)
{
    return id.value >= 1 && id.value <= 4 ? &humans[id.value - 1] : nullptr;
}
std::optional<PlayerId> networkWorldCombatOwner(const Object* actor)
{
    for (unsigned index = 0; index < humans.size(); ++index)
        if (actor == &humans[index]) return PlayerId { index + 1 };
    return std::nullopt;
}
} // namespace multiplayer
} // namespace fallout

int main()
{
    using namespace fallout;
    bool passed = true;
    for (localId = 1; localId <= 4; ++localId) {
        partyMemberCount = 0;
        partyStatePrepped = 0;
        for (auto& member : partyMemberList) member = {};
        humans = {};
        healed.clear();
        for (unsigned index = 0; index < humans.size(); ++index) {
            humans[index].pid = 0x01000000;
            humans[index].id = 100 + static_cast<int>(index);
            humans[index].sid = 1000 + static_cast<int>(index);
            humans[index].data.critter.hp = 20 + static_cast<int>(index);
        }
        obj_dude = &humans[localId - 1];
        bool humanRejected = true;
        for (auto& human : humans)
            humanRejected = partyMemberAdd(&human) == -1 && humanRejected;
        humanRejected = humanRejected && partyMemberCount == 0;
        companion = {};
        companion.pid = 0x01000001;
        companion.id = 200;
        companion.sid = -1;
        bool added = partyMemberAdd(&companion) == 0 && partyMemberCount == 2
            && partyMemberList[0].object == obj_dude && partyMemberList[1].object == &companion;
        bool nativeRest = partyMemberRestingHeal(3) == 1 && healed.size() == 2
            && healed[0] == obj_dude && healed[1] == &companion;
        bool humanIdentity = true;
        for (unsigned index = 0; index < humans.size(); ++index) {
            const auto& human = humans[index];
            humanIdentity = humanIdentity && human.id == 100 + static_cast<int>(index)
                && human.sid == 1000 + static_cast<int>(index) && human.flags == 0
                && human.data.critter.hp == 20 + static_cast<int>(index) + (index + 1 == localId ? 1 : 0);
        }
        bool removed = partyMemberRemove(&companion) == 0 && partyMemberCount == 1
            && partyMemberList[0].object == obj_dude;
        bool thisPassed = humanRejected && added && nativeRest && humanIdentity && removed;
        std::printf("NATIVE_PARTY_LOCAL_LEADER_%s player=%u human_rejected=%d local_leader=%d native_rest=%d human_identity=%d companion_removed=%d\n",
            thisPassed ? "PASS" : "FAIL", localId, humanRejected, added, nativeRest, humanIdentity, removed);
        passed = passed && thisPassed;
    }
    partyMemberCount = 0;
    obj_dude = nullptr;
    companion.id = 200;
    const bool missingLocalRejected = partyMemberAdd(&companion) == -1
        && partyMemberCount == 0 && companion.id == 200;
    std::printf("NATIVE_PARTY_LOCAL_LEADER_%s case=missing_local no_mutation=%d\n",
        missingLocalRejected ? "PASS" : "FAIL", missingLocalRejected);
    return passed && missingLocalRejected ? 0 : 1;
}

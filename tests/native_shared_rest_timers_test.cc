// Exercise native rest, dispatch, drug damage, poison, and player contexts.
// The companion translation unit replaces only death rendering and art lookup.
#include "multiplayer/network_world.cc"
#include <cstring>

namespace fallout {
bool GNW95_isActive = false;
char GNW95_title[256];
}

namespace {

using namespace fallout;
using namespace fallout::multiplayer;

struct Roster {
    std::array<Object, 4> actors {};
    bool ready = false;

    Roster()
    {
        std::vector<std::pair<PlayerId, Object*>> roster;
        for (unsigned i = 0; i < actors.size(); ++i) {
            actors[i].id = 100 + i;
            actors[i].pid = 0x01000000;
            actors[i].fid = 0x01000000;
            actors[i].tile = 20000 + i;
            actors[i].sid = -1;
            actors[i].data.critter.hp = 30;
            roster.emplace_back(PlayerId { i + 1 }, &actors[i]);
        }
        obj_dude = &actors[0];
        if (session.start(roster) != LocalSessionError::None
            || bindLocalPlayer(session, kHostPlayerId) != LocalPlayerError::None
            || session.applyAuthoritativePhase(SessionPhase::Exploration, 2) != LocalSessionError::None) return;
        worldMode = NetworkLaunchMode::Host;
        worldLocalPlayerId = kHostPlayerId;
        game_user_wants_to_quit = 0;
        for (unsigned i = 1; i < actors.size(); ++i) remoteActors.emplace(i + 1, &actors[i]);
        for (unsigned i = 0; i < actors.size(); ++i) {
            auto* player = session.players().find(PlayerId { i + 1 });
            player->name = "Timer player " + std::to_string(i + 1);
            player->build.baseStats[STAT_MAXIMUM_HIT_POINTS] = 50;
            for (int stat = 0; stat < PRIMARY_STAT_COUNT; ++stat) player->build.baseStats[stat] = 5;
        }
        queue_init();
        set_game_time(1000);
        ready = true;
    }

    ~Roster()
    {
        queue_exit();
        // The native world normally owns these actors; this fixture uses stack bodies.
        remoteActors.clear();
        session.stop();
        worldMode = NetworkLaunchMode::Disabled;
        worldLocalPlayerId = {};
        obj_dude = nullptr;
    }
};

bool pendingPoison(Object* owner, int time)
{
    std::vector<QueueEventState> events;
    return queue_capture_state(events) && std::any_of(events.begin(), events.end(), [&](const auto& event) {
        return event.owner == owner && event.eventType == EVENT_TYPE_POISON && event.time == time;
    });
}

bool runDrugControl(unsigned victimIndex, bool lethal)
{
    Roster roster;
    if (!roster.ready) return false;
    auto& actors = roster.actors;
    Object* victim = &actors[victimIndex];
    Object* following = &actors[victimIndex == 3 ? 1 : 3];
    victim->data.critter.hp = lethal ? 1 : 30;
    following->data.critter.poison = 10;
    auto* drug = static_cast<DrugEffectEvent*>(mem_malloc(sizeof(DrugEffectEvent)));
    if (drug == nullptr) return false;
    *drug = DrugEffectEvent {};
    drug->stats[0] = STAT_CURRENT_HIT_POINTS;
    drug->stats[1] = drug->stats[2] = -1;
    drug->modifiers[0] = -1;
    if (queue_add(100, victim, drug, EVENT_TYPE_DRUG) != 0
        || queue_add(100, following, nullptr, EVENT_TYPE_POISON) != 0) return false;
    std::array<unsigned char, sizeof(actors)> before;
    std::memcpy(before.data(), actors.data(), before.size());
    bool interrupted = advanceSharedRest(3, false);
    bool otherActorsUnchanged = true;
    for (unsigned i = 0; i < actors.size(); ++i) {
        if (i != victimIndex) otherActorsUnchanged &= std::memcmp(before.data() + i * sizeof(Object), &actors[i], sizeof(Object)) == 0;
    }
    bool stillPending = pendingPoison(following, 1100);
    // Background simulation can call queue_process again after ignoring its
    // earlier return value. Defeat must preserve the pending event on reentry.
    bool reentryStopped = !lethal || (queue_process() == 1 && pendingPoison(following, 1100)
        && following->data.critter.hp == 30 && following->data.critter.poison == 10);
    bool passed = lethal ? interrupted && critter_is_dead(victim) && networkWorldPartyDefeated()
            && otherActorsUnchanged && stillPending && reentryStopped && game_time() == 1100
        : !interrupted && !critter_is_dead(victim) && !networkWorldPartyDefeated()
            && victim->data.critter.hp == 29 && following->data.critter.hp == 29
            && following->data.critter.poison == 8 && !stillPending && game_time() == 2800;
    std::printf("NATIVE_DRUG_QUEUE_%s victim=%u lethal=%d interrupted=%d victim_dead=%d others_unchanged=%d following_hp=%d following_poison=%d pending=%d clock=%d\n",
        passed ? "PASS" : "FAIL", victimIndex + 1, lethal, interrupted, critter_is_dead(victim), otherActorsUnchanged,
        following->data.critter.hp, following->data.critter.poison, stillPending, game_time());
    return passed;
}

bool runDefeatedEntryControl()
{
    Roster roster;
    if (!roster.ready) return false;
    roster.actors[2].data.critter.hp = 0;
    roster.actors[2].data.critter.combat.results |= DAM_DEAD;
    Object* following = &roster.actors[3];
    following->data.critter.poison = 10;
    if (queue_add(100, following, nullptr, EVENT_TYPE_POISON) != 0) return false;
    set_game_time(1100);
    std::array<unsigned char, sizeof(roster.actors)> before;
    std::memcpy(before.data(), roster.actors.data(), before.size());
    bool passed = queue_process() == 1 && pendingPoison(following, 1100)
        && std::memcmp(before.data(), roster.actors.data(), before.size()) == 0;
    std::printf("NATIVE_TIMER_DEFEATED_ENTRY_%s\n", passed ? "PASS" : "FAIL");
    return passed;
}

// Model a zero-returning scripted death through the dispatch table. Death and
// the following poison callback still use the native engine implementations.
int killWithoutInterrupt(Object* owner, void*)
{
    critter_kill(owner, -1, false);
    return 0;
}

bool runDeathControl(bool playerDeath)
{
    Roster roster;
    if (!roster.ready) return false;
    Object npc {};
    npc.id = 250;
    npc.pid = npc.fid = 0x01000000;
    npc.sid = -1;
    npc.data.critter.hp = 1;
    Object* victim = playerDeath ? &roster.actors[2] : &npc;
    Object* following = &roster.actors[3];
    following->data.critter.poison = 10;
    if (queue_add(100, victim, nullptr, EVENT_TYPE_KNOCKOUT) != 0
        || queue_add(100, following, nullptr, EVENT_TYPE_POISON) != 0) return false;
    auto* original = q_func[EVENT_TYPE_KNOCKOUT].handlerProc;
    q_func[EVENT_TYPE_KNOCKOUT].handlerProc = killWithoutInterrupt;
    set_game_time(1100);
    int result = queue_process();
    q_func[EVENT_TYPE_KNOCKOUT].handlerProc = original;
    bool passed = critter_is_dead(victim) && (playerDeath
            ? result == 1 && following->data.critter.hp == 30
                && following->data.critter.poison == 10 && pendingPoison(following, 1100)
            : result == 0 && !networkWorldPartyDefeated() && following->data.critter.hp == 29
                && following->data.critter.poison == 8 && !pendingPoison(following, 1100));
    std::printf("NATIVE_TIMER_ZERO_RETURN_DEATH_%s player=%d\n", passed ? "PASS" : "FAIL", playerDeath);
    return passed;
}

bool runSingleplayerControl()
{
    // A dead NPC's real wake callback returns zero without needing map assets.
    // Outside a multiplayer session, dispatch must still consume both events.
    Object npc {};
    npc.data.critter.combat.results = DAM_DEAD;
    queue_init();
    set_game_time(1000);
    bool passed = !networkWorldActive() && queue_add(0, &npc, nullptr, EVENT_TYPE_KNOCKOUT) == 0
        && queue_add(0, &npc, nullptr, EVENT_TYPE_KNOCKOUT) == 0
        && queue_process() == 0;
    std::vector<QueueEventState> events;
    passed = queue_capture_state(events) && events.empty() && passed;
    queue_exit();
    std::printf("NATIVE_TIMER_SINGLEPLAYER_%s\n", passed ? "PASS" : "FAIL");
    return passed;
}

bool runRadiationOwnerControl()
{
    Roster roster;
    if (!roster.ready) return false;
    for (auto& actor : roster.actors) stat_recalc_derived(&actor);
    std::array<Object, 2> unaffected { roster.actors[0], roster.actors[1] };
    const auto hostBuild = session.players().find(PlayerId { 1 })->build;
    const auto guestBuild = session.players().find(PlayerId { 2 })->build;
    const int levels[] = { RADIATION_LEVEL_ADVANCED, RADIATION_LEVEL_CRITICAL };
    for (unsigned index = 0; index < 2; ++index) {
        auto* event = static_cast<RadiationEvent*>(mem_malloc(sizeof(RadiationEvent)));
        if (event == nullptr) return false;
        *event = { levels[index], 0 };
        if (queue_add(100, &roster.actors[index + 2], event, EVENT_TYPE_RADIATION) != 0) return false;
    }
    set_game_time(1100);
    bool passed = queue_process() == 1;
    // Radiation intentionally interrupts after each callback. A second call
    // must advance the other living actor, preserving independent recovery.
    passed = queue_process() == 1 && passed;
    for (unsigned index = 0; index < 2; ++index) {
        auto* build = &session.players().find(PlayerId { index + 3 })->build;
        for (int effect = 0; effect < RADIATION_EFFECT_COUNT; ++effect) {
            if (rad_stat[effect] < SAVEABLE_STAT_COUNT)
                passed = build->bonusStats[rad_stat[effect]] == rad_bonus[levels[index] - 1][effect] && passed;
        }
    }
    std::vector<QueueEventState> recovery;
    int recoveryTime = 1100 + GAME_TIME_TICKS_PER_DAY * 7;
    passed = queue_capture_state(recovery) && recovery.size() == 2 && passed;
    for (unsigned index = 0; index < recovery.size(); ++index) {
        passed = index < 2 && recovery[index].owner == &roster.actors[index + 2]
            && recovery[index].time == recoveryTime && recovery[index].eventType == EVENT_TYPE_RADIATION
            && recovery[index].payloadCount == 2 && recovery[index].payload[0] == levels[index]
            && recovery[index].payload[1] == 1 && passed;
    }
    set_game_time(recoveryTime);
    passed = queue_process() == 1 && queue_process() == 1 && passed;
    passed = queue_capture_state(recovery) && recovery.empty() && !networkWorldPartyDefeated() && passed;
    for (unsigned player = 3; player <= 4; ++player) {
        const auto& bonuses = session.players().find(PlayerId { player })->build.bonusStats;
        passed = std::all_of(bonuses.begin(), bonuses.end(), [](int value) { return value == 0; }) && passed;
    }
    passed = std::memcmp(unaffected.data(), roster.actors.data(), sizeof(unaffected)) == 0
        && session.players().find(PlayerId { 1 })->build.baseStats == hostBuild.baseStats
        && session.players().find(PlayerId { 1 })->build.bonusStats == hostBuild.bonusStats
        && session.players().find(PlayerId { 2 })->build.baseStats == guestBuild.baseStats
        && session.players().find(PlayerId { 2 })->build.bonusStats == guestBuild.bonusStats && passed;
    std::printf("NATIVE_TIMER_RADIATION_OWNERS_%s players=3,4 recovery_events=2\n", passed ? "PASS" : "FAIL");
    return passed;
}

} // namespace

int main()
{
    bool passed = true;
    for (unsigned victim = 0; victim < 4; ++victim) passed = runDrugControl(victim, true) && passed;
    passed = runDrugControl(3, false) && passed;
    passed = runDefeatedEntryControl() && passed;
    passed = runDeathControl(true) && passed;
    passed = runDeathControl(false) && passed;
    passed = runSingleplayerControl() && passed;
    passed = runRadiationOwnerControl() && passed;
    return passed ? 0 : 1;
}

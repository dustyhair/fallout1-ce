// Exercise the real map-transition bridge and native exit callbacks. Only the
// final map-file I/O is replaced, so these controls need no installed assets.
namespace fallout {
int nativeMapExitLoad(int);
}
#define map_load_idx nativeMapExitLoad
#include "multiplayer/network_world.cc"
#undef map_load_idx

#include <cstring>

namespace fallout {
bool GNW95_isActive = false;
char GNW95_title[256];
static int mapLoads = 0;
int nativeMapExitLoad(int)
{
    ++mapLoads;
    return -1;
}
} // namespace fallout

namespace {

bool sameQueue(const std::vector<fallout::QueueEventState>& before,
    const std::vector<fallout::QueueEventState>& after)
{
    if (before.size() != after.size()) return false;
    for (std::size_t index = 0; index < before.size(); ++index) {
        if (before[index].time != after[index].time
            || before[index].eventType != after[index].eventType
            || before[index].owner != after[index].owner
            || before[index].payloadCount != after[index].payloadCount
            || before[index].payload != after[index].payload) return false;
    }
    return true;
}

bool runControl(std::size_t players, bool invalidInventory)
{
    using namespace fallout;
    using namespace fallout::multiplayer;
    std::array<Object, 4> actors {};
    std::vector<std::pair<PlayerId, Object*>> roster;
    for (std::size_t index = 0; index < players; ++index) {
        actors[index].id = 100 + static_cast<int>(index);
        actors[index].pid = 0x01000000;
        actors[index].fid = 0x01000000;
        actors[index].tile = 20000 + static_cast<int>(index);
        actors[index].sid = -1;
        roster.emplace_back(PlayerId { static_cast<std::uint32_t>(index + 1) }, &actors[index]);
    }
    obj_dude = &actors[0];
    if (session.start(roster) != LocalSessionError::None
        || bindLocalPlayer(session, kHostPlayerId) != LocalPlayerError::None
        || session.applyAuthoritativePhase(SessionPhase::Transition, 2) != LocalSessionError::None) return false;
    worldMode = NetworkLaunchMode::Host;
    worldLocalPlayerId = kHostPlayerId;
    for (std::size_t index = 1; index < players; ++index)
        remoteActors.emplace(index + 1, &actors[index]);

    Object invalidItem {};
    invalidItem.id = 250;
    invalidItem.pid = 40;
    invalidItem.sid = SCRIPT_TYPE_ITEM << 24 | 999999;
    invalidItem.owner = &actors[2];
    InventoryItem entry { &invalidItem, 1 };
    if (invalidInventory) actors[2].data.inventory = { 1, 1, &entry };
    actors[1].data.critter.combat.results = DAM_KNOCKED_OUT | DAM_KNOCKED_DOWN;
    queue_init();
    if (queue_add(100, &actors[1], nullptr, EVENT_TYPE_KNOCKOUT) != 0) return false;
    std::array<unsigned char, sizeof(actors)> actorBytes {};
    std::memcpy(actorBytes.data(), actors.data(), actorBytes.size());
    std::vector<QueueEventState> beforeQueue, afterQueue;
    if (!queue_capture_state(beforeQueue)) return false;
    const auto registrySize = session.entities().size();
    mapLoads = 0;
    bool loaded = loadSharedMap(35);
    bool queueReadable = queue_capture_state(afterQueue);
    bool actorsUnchanged = std::memcmp(actorBytes.data(), actors.data(), actorBytes.size()) == 0;
    bool registryUnchanged = session.entities().size() == registrySize;
    for (const auto& player : roster)
        registryUnchanged = registryUnchanged && networkWorldPlayerActor(player.first) == player.second;
    bool passed = !loaded && (invalidInventory
            ? mapLoads == 0 && actorsUnchanged && queueReadable && sameQueue(beforeQueue, afterQueue)
                && registryUnchanged && session.phase() == SessionPhase::Transition
                && localPlayerActor() == &actors[0] && remoteActors.size() == players - 1
            : mapLoads == 1 && actors[1].data.critter.combat.results == 0);
    std::printf("NATIVE_MAP_EXIT_PREFLIGHT_%s players=%zu invalid_inventory=%d actors_unchanged=%d queue_unchanged=%d registry_unchanged=%d map_loads=%d\n",
        passed ? "PASS" : "FAIL", players, invalidInventory, actorsUnchanged,
        queueReadable && sameQueue(beforeQueue, afterQueue), registryUnchanged, mapLoads);
    actors[2].data.inventory = {};
    remoteActors.clear();
    session.stop();
    worldMode = NetworkLaunchMode::Disabled;
    worldLocalPlayerId = {};
    obj_dude = nullptr;
    queue_exit();
    return passed;
}

} // namespace

int main()
{
    bool passed = runControl(3, true);
    passed = runControl(4, true) && passed;
    // A valid roster must reach map loading and retain the native wake-up
    // effect. The I/O stub deliberately stops before any file is opened.
    passed = runControl(4, false) && passed;
    return passed ? 0 : 1;
}

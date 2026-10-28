// Exercise the production bridge with installed native doors and private saves.
#include "multiplayer/network_world.h"
#include "game/object.h"
#include "native_snapshot_creation_support.h"

#define networkWorldRunEngineAuthoritySmokeTest originalDoorAuthoritySmokeTest
#include "multiplayer/network_world.cc"
#undef networkWorldRunEngineAuthoritySmokeTest

namespace fallout { namespace multiplayer {
namespace {
bool doorStateMatches(const DoorSnapshot& state)
{
    Object* body = session.entities().findObject(state.entityId);
    return body != nullptr && body->pid == state.pid && body->tile == state.tile
        && body->elevation == state.elevation && body->fid == state.fid
        && body->rotation == state.rotation && body->frame == state.frame
        && (obj_is_open(body) != 0) == state.open
        && ((body->data.scenery.door.openFlags & 1) != 0) == state.open
        && (body->flags & OBJECT_OPEN_DOOR) == (state.open ? OBJECT_OPEN_DOOR : 0)
        && obj_is_locked(body) == state.locked;
}

bool runVisitedDoorControl()
{
    WorldSnapshot baseline;
    if (!networkWorldCaptureSnapshot({}, baseline) || baseline.doors.size() != 2) return false;
    auto packet = [](const WorldSnapshot& state) {
        std::vector<std::uint8_t> bytes;
        if (encodeSnapshot(state, bytes) != SnapshotError::None) bytes.clear();
        return bytes;
    };
    auto currentPacket = [&] {
        WorldSnapshot state;
        return networkWorldCaptureSnapshot({}, state) ? packet(state) : std::vector<std::uint8_t> {};
    };
    const auto pristine = packet(baseline);
    auto rejectUnchanged = [&](WorldSnapshot invalid, const char* reason) {
        const auto before = currentPacket();
        const int bodies = nativeSnapshotBodyCount();
        const int scripts = nativeSnapshotScriptCount();
        const auto registry = session.entities().size();
        engineExecutionProbeBegin();
        const bool rejected = !networkWorldApplySnapshot(invalid);
        const auto effects = engineExecutionProbeEnd();
        const bool unchanged = !before.empty() && currentPacket() == before
            && nativeSnapshotBodyCount() == bodies && nativeSnapshotScriptCount() == scripts
            && session.entities().size() == registry
            && effects.scriptProcedures == 0 && effects.combatAttacks == 0 && effects.randomDraws == 0;
        std::fprintf(stderr, "NATIVE_VISITED_DOOR_REJECT reason=%s rejected=%d unchanged=%d\n", reason, rejected, unchanged);
        return rejected && unchanged;
    };
    WorldSnapshot invalid = baseline;
    invalid.doors[1].pid = invalid.doors[0].pid;
    invalid.doors[1].tile = invalid.doors[0].tile;
    invalid.doors[1].elevation = invalid.doors[0].elevation;
    invalid.mapLocalVariables.push_back(123456);
    if (!rejectUnchanged(invalid, "duplicate_native_identity")) return false;
    invalid = baseline;
    invalid.doors.back().pid = baseline.scenery.front().pid;
    if (!rejectUnchanged(invalid, "non_portal_prototype")) return false;
    invalid = baseline;
    invalid.doors.back().fid = 0x020FFFFF;
    if (!rejectUnchanged(invalid, "unavailable_art")) return false;
    invalid = baseline;
    invalid.doors.back().frame = 0x7FFFFFFF;
    invalid.doors.back().open = true;
    if (!rejectUnchanged(invalid, "unavailable_frame")) return false;
    invalid = baseline;
    invalid.doors.clear();
    invalid.mapGlobalVariables.push_back(123456);
    if (!rejectUnchanged(invalid, "map_globals_before_erasure")) return false;

    // Force a staged native door allocation to fail before any live mutation.
    invalid = baseline;
    invalid.doors.back().tile = 39000;
    nativeSnapshotArmObjectFailure(0);
    bool allocationRejected = !networkWorldApplySnapshot(invalid);
    auto allocation = nativeSnapshotDisarmObjectFailure();
    if (!allocationRejected || allocation.failures != 1 || currentPacket() != pristine) return false;

    // A second local portal with the same physical identity must not be guessed.
    Object* duplicate = nullptr;
    const auto& original = baseline.doors.front();
    if (obj_pid_new(&duplicate, original.pid) != 0 || duplicate == nullptr
        || obj_move_to_tile(duplicate, original.tile, original.elevation, nullptr) != 0
        || !registerWorldObjects()) return false;
    auto beforeDoors = worldDoors;
    const auto beforeRegistry = session.entities().size();
    std::vector<int> beforeLocals;
    if (num_map_local_vars > 0) beforeLocals.assign(map_local_vars, map_local_vars + num_map_local_vars);
    invalid = baseline;
    invalid.doors.erase(invalid.doors.begin() + 1);
    invalid.mapLocalVariables.push_back(123456);
    if (networkWorldApplySnapshot(invalid) || worldDoors != beforeDoors
        || session.entities().size() != beforeRegistry || num_map_local_vars != static_cast<int>(beforeLocals.size())
        || (num_map_local_vars > 0 && !std::equal(beforeLocals.begin(), beforeLocals.end(), map_local_vars))) return false;
    if (duplicate->sid != -1) { scr_remove(duplicate->sid); duplicate->sid = -1; }
    duplicate->flags &= ~OBJECT_NO_REMOVE;
    if (obj_erase_object(duplicate, nullptr) != 0 || !registerWorldObjects()
        || !networkWorldApplySnapshot(baseline)) return false;

    // Retain the second portal with opposite native open/collision state while
    // removing the first. Entity index zero must not select the first body.
    WorldSnapshot partial = baseline;
    EntityId removed = partial.doors.front().entityId;
    partial.doors.erase(partial.doors.begin());
    std::unordered_set<std::uint32_t> partialRemoved { removed.value };
    for (;;) {
        bool changed = false;
        for (const auto& item : partial.items) {
            if (partialRemoved.count(item.holderId.value) && partialRemoved.insert(item.entityId.value).second) changed = true;
        }
        if (!changed) break;
    }
    partial.items.erase(std::remove_if(partial.items.begin(), partial.items.end(),
        [&](const ItemSnapshot& item) { return partialRemoved.count(item.entityId.value); }), partial.items.end());
    partial.timedEvents.erase(std::remove_if(partial.timedEvents.begin(), partial.timedEvents.end(),
        [&](const TimedEventSnapshot& event) { return partialRemoved.count(event.ownerId.value); }), partial.timedEvents.end());
    auto& retained = partial.doors.front();
    CacheEntry* handle = nullptr;
    Art* art = art_ptr_lock(retained.fid, &handle);
    if (art == nullptr || art_frame_max_frame(art) < 2) return false;
    retained.open = true;
    retained.frame = art_frame_max_frame(art) - 1;
    art_ptr_unlock(handle);
    engineExecutionProbeBegin();
    bool partialApplied = networkWorldApplySnapshot(partial) && worldDoors.size() == 1 && doorStateMatches(retained);
    auto partialEffects = engineExecutionProbeEnd();
    if (!partialApplied || partialEffects.scriptProcedures || partialEffects.randomDraws || partialEffects.combatAttacks) return false;
    if (!networkWorldApplySnapshot(baseline) || currentPacket() != pristine) return false;

    // Remove both authoritative native portals, write and reload the actual
    // visited .SAV, then return a replica to its pristine installed .MAP.
    WorldSnapshot removedDoors = baseline;
    removedDoors.doors.clear();
    std::unordered_set<std::uint32_t> removedRoots;
    for (const auto& state : baseline.doors) removedRoots.insert(state.entityId.value);
    for (;;) {
        bool changed = false;
        for (const auto& item : removedDoors.items) {
            if (removedRoots.count(item.holderId.value) && removedRoots.insert(item.entityId.value).second) changed = true;
        }
        if (!changed) break;
    }
    removedDoors.items.erase(std::remove_if(removedDoors.items.begin(), removedDoors.items.end(),
        [&](const ItemSnapshot& item) { return removedRoots.count(item.entityId.value); }), removedDoors.items.end());
    removedDoors.timedEvents.erase(std::remove_if(removedDoors.timedEvents.begin(), removedDoors.timedEvents.end(),
        [&](const TimedEventSnapshot& event) { return removedRoots.count(event.ownerId.value); }), removedDoors.timedEvents.end());
    if (!networkWorldApplySnapshot(removedDoors) || !worldDoors.empty() || map_save_in_game(false) != 0
        || !loadSharedMap(baseline.mapId, true) || !registerWorldObjects() || !worldDoors.empty()) return false;
    // Native map load preserves the saved absence. Only the isolated guest's
    // saved copy is removed before reloading the installed stock map.
    if (!loadSharedMap(baseline.mapId == MAP_VAULT13 ? MAP_V13ENT : MAP_VAULT13, true)
        || !registerWorldObjects() || compat_remove("DATA/MAPS/V13ENT.SAV") != 0
        || !loadSharedMap(baseline.mapId, true) || !registerWorldObjects() || worldDoors.size() != 2) return false;
    engineExecutionProbeBegin();
    bool returned = networkWorldApplySnapshot(removedDoors) && worldDoors.empty();
    bool restored = returned && networkWorldApplySnapshot(baseline) && currentPacket() == pristine;
    auto returnEffects = engineExecutionProbeEnd();
    if (!restored || returnEffects.scriptProcedures || returnEffects.randomDraws || returnEffects.combatAttacks) return false;

    // Recreate an absent portal directly in its authoritative open state.
    WorldSnapshot reopened = baseline;
    reopened.doors.front().open = true;
    handle = nullptr;
    art = art_ptr_lock(reopened.doors.front().fid, &handle);
    if (art == nullptr) return false;
    reopened.doors.front().frame = art_frame_max_frame(art) - 1;
    art_ptr_unlock(handle);
    if (!networkWorldApplySnapshot(removedDoors) || !networkWorldApplySnapshot(reopened)) return false;
    for (const auto& door : reopened.doors) if (!doorStateMatches(door)) return false;
    if (!networkWorldApplySnapshot(baseline) || currentPacket() != pristine) return false;
    std::fprintf(stderr, "NATIVE_VISITED_DOORS_PASS native_saved_return=1 stock_doors=2 visited_doors=0 partial_open=1 reconstructed_open=1 collision_light_shot_flags=1 ambiguous_rejected=1 strict_preflight=1 scripts=0 attacks=0 rng=0\n");
    return true;
}
}
bool networkWorldRunEngineAuthoritySmokeTest(EngineExecutionProbeCounts& counts)
{
    return originalDoorAuthoritySmokeTest(counts)
        && (worldMode != NetworkLaunchMode::Join || runVisitedDoorControl());
}
} }

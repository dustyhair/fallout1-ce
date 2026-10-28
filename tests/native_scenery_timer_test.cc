// The queue, acting-player scopes and transition bridge are real. Replace only
// the bytecode body with the stock manhole's delayed move_to(dude_obj) action.
namespace fallout {
int nativeSceneryTimerScript(int, int);
}
#define exec_script_proc nativeSceneryTimerScript
#include "multiplayer/network_world.cc"
#undef exec_script_proc

#include <stdexcept>

namespace fallout {
bool GNW95_isActive = false;
char GNW95_title[256];
static std::vector<int> callbackOrder;
static Object* expectedActor;
static Object* expectedTimerActor;
static Object* targetOwner;
static QueueEventHandle preexistingTargetHandle;
static bool interruptQueue;
static int scriptCalls;
static std::vector<Object*> scriptActors;
static void check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}
int nativeSceneryTimerScript(int sid, int action)
{
    using namespace multiplayer;
    check(sid == targetOwner->sid && action == SCRIPT_PROC_TIMED, "wrong timed procedure");
    check(actingPlayerActor() == expectedTimerActor, "timer lost its actor");
    Object* moved = networkWorldScriptedSceneryTransitionActor(obj_dude);
    check(moved == expectedTimerActor, "dude_obj resolved to the wrong actor");
    moved->tile = 21000;
    moved->elevation = 0;
    ++scriptCalls;
    scriptActors.push_back(moved);
    return 0;
}
static int timedCallback(Object* owner, void* data)
{
    using namespace multiplayer;
    auto* event = static_cast<ScriptEvent*>(data);
    callbackOrder.push_back(game_time());
    if (owner == targetOwner) {
        if (queue_current_event_handle() == preexistingTargetHandle) {
            check(!networkWorldRunSceneryTransitionTimer(owner, event->sid, event->fixedParam),
                "preexisting identical timer inherited the new command actor");
            check(actingPlayerActor() == obj_dude, "preexisting timer lost world context");
            expectedTimerActor = obj_dude;
            nativeSceneryTimerScript(event->sid, SCRIPT_PROC_TIMED);
            expectedTimerActor = expectedActor;
            return 0;
        }
        check(!networkWorldRunSceneryTransitionTimer(owner, event->sid, event->fixedParam + 1),
            "unrelated fixed parameter inherited interaction context");
        check(networkWorldRunSceneryTransitionTimer(owner, event->sid, event->fixedParam),
            "selected callback did not inherit interaction context");
    } else {
        check(actingPlayerActor() == obj_dude, "unrelated callback inherited guest context");
        check(networkWorldScriptedSceneryTransitionActor(obj_dude) == obj_dude,
            "unrelated callback remapped dude_obj");
        if (interruptQueue) return 1;
    }
    return 0;
}
static void addTimer(Object* owner, int delay, int parameter = 1)
{
    auto* event = static_cast<ScriptEvent*>(mem_malloc(sizeof(ScriptEvent)));
    check(event != nullptr, "timer allocation");
    *event = { owner->sid, parameter };
    check(queue_add(delay, owner, event, EVENT_TYPE_SCRIPT) == 0, "timer insertion");
}
static void runControl(unsigned player, int kind)
{
    using namespace multiplayer;
    std::array<Object, 4> actors {};
    std::vector<std::pair<PlayerId, Object*>> roster;
    for (unsigned index = 0; index < actors.size(); ++index) {
        actors[index].id = 100 + index;
        actors[index].pid = actors[index].fid = 0x01000000;
        actors[index].tile = 20000 + index;
        actors[index].elevation = 1;
        actors[index].sid = -1;
        roster.emplace_back(PlayerId { index + 1 }, &actors[index]);
    }
    obj_dude = &actors[0];
    check(session.start(roster) == LocalSessionError::None, "session start");
    check(bindLocalPlayer(session, kHostPlayerId) == LocalPlayerError::None, "local binding");
    Object target {}, unrelated {};
    target.sid = 0x0300000f;
    unrelated.sid = 0x03000010;
    targetOwner = &target;
    expectedActor = &actors[player - 1];
    expectedTimerActor = expectedActor;
    preexistingTargetHandle = 0;
    queue_init();
    auto savedHandler = q_func[EVENT_TYPE_SCRIPT].handlerProc;
    q_func[EVENT_TYPE_SCRIPT].handlerProc = timedCallback;
    set_game_time(1000000);
    callbackOrder.clear();
    scriptCalls = 0;
    scriptActors.clear();
    interruptQueue = kind == 4;
    addTimer(&unrelated, 1);
    addTimer(&unrelated, 5);
    if (kind == 1 || kind == 3 || kind == 5) addTimer(&target, 2);
    std::vector<QueueEventEntry> before, after;
    check(queue_capture_entries(before), "capture initial queue");
    if (kind == 5) {
        for (const auto& entry : before) {
            if (entry.state.owner == &target) preexistingTargetHandle = entry.handle;
        }
        check(preexistingTargetHandle != 0, "preexisting timer handle");
    }
    {
        ScopedActingPlayerContext acting(*session.players().find(PlayerId { player }), expectedActor);
        scriptedSceneryTransitionInProgress = true;
        {
            SceneryTimerRollback rollback(&target, expectedActor, before, queue_current_event_handle());
            if (kind != 1) addTimer(&target, kind == 2 ? 11 : 2);
            check(rollback.claimAdditions(before, queue_current_event_handle()), "claim interaction timers");
            if (kind != 3) {
                bool completed = resolveShortSceneryTimer(expectedActor, &target, rollback);
                check(completed == (kind != 4), "queue interruption result");
                check(actingPlayerActor() == expectedActor && scriptedSceneryTransitionInProgress,
                    "interaction scope was not restored");
                check(!shortSceneryTimerContext.has_value(), "timer context leaked");
            }
            if (kind == 0 || kind == 5) rollback.committed = true;
        }
        scriptedSceneryTransitionInProgress = false;
    }
    check(actingPlayerActor() == nullptr, "outer context leaked");
    check(obj_dude == &actors[0], "story actor pointer changed");
    check(queue_capture_entries(after), "capture final queue");
    if (kind == 0 || kind == 5) {
        check(scriptCalls == (kind == 5 ? 2 : 1)
                && callbackOrder == (kind == 5
                    ? std::vector<int> { 1000001, 1000002, 1000002 }
                    : std::vector<int> { 1000001, 1000002 }),
            "native callbacks were not ordered");
        if (kind == 5) check(scriptActors == std::vector<Object*> { obj_dude, expectedActor },
            "identical timers did not keep distinct world and command actors");
        check(game_time() == 1000002 && after.size() == 1 && after[0].state.time == 1000005,
            "clock or future event changed");
        for (unsigned index = 0; index < actors.size(); ++index) {
            bool moved = index + 1 == player || (kind == 5 && index == 0);
            check(actors[index].tile == (moved ? 21000 : 20000 + static_cast<int>(index)),
                "companion placement changed");
            check(actors[index].elevation == (moved ? 0 : 1), "companion elevation changed");
        }
    } else {
        check(scriptCalls == 0 && expectedActor->tile == 20000 + static_cast<int>(player) - 1,
            "rejected action moved an actor");
        if (kind == 4) {
            check(game_time() == 1000001 && after.size() == 1 && after[0].state.time == 1000005,
                "interrupted queue retained orphan action timer");
        } else {
            check(game_time() == 1000000 && after.size() == before.size(), "unrelated queue changed");
            for (unsigned index = 0; index < before.size(); ++index) {
                const auto& old = before[index];
                const auto& current = after[index];
                check(old.handle == current.handle && old.state.time == current.state.time
                        && old.state.eventType == current.state.eventType && old.state.owner == current.state.owner
                        && old.state.payloadCount == current.state.payloadCount && old.state.payload == current.state.payload,
                    "preexisting timer changed");
            }
        }
    }
    q_func[EVENT_TYPE_SCRIPT].handlerProc = savedHandler;
    queue_exit();
    session.stop();
    obj_dude = nullptr;
    std::printf("NATIVE_SCENERY_TIMER_PASS player=%u control=%d\n", player, kind);
}
} // namespace fallout

int main()
{
    try {
        for (unsigned player = 1; player <= 4; ++player) fallout::runControl(player, 0);
        for (int control = 1; control <= 4; ++control) fallout::runControl(3, control);
        fallout::runControl(3, 5);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "NATIVE_SCENERY_TIMER_FAIL %s\n", error.what());
        return 1;
    }
    return 0;
}

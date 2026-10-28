// Run the real command processor, scenery executor, actor scopes and queue.
// Adapt map/art operations and the script body so no installed assets are used.
#define exec_script_proc sceneryRollbackScript
#define obj_use sceneryRollbackUse
#define proto_ptr sceneryRollbackProto
#define tile_dist sceneryRollbackDistance
#define obj_move_to_tile sceneryRollbackMove
#define map_set_elevation sceneryRollbackElevation
#include "multiplayer/network_world.cc"
#undef map_set_elevation
#undef obj_move_to_tile
#undef tile_dist
#undef proto_ptr
#undef obj_use
#undef exec_script_proc

#include <stdexcept>

namespace fallout {
bool GNW95_isActive = false;
char GNW95_title[256];
static Object* sceneryOwner;
static Object* commandActor;
static Object* worldEventOwner;
static bool interruptAfterScenery;
static bool scheduleFollowups;
static bool recursiveAdvance;
static bool advanceDuringUse;
static bool causalTree;
static int scriptParameter;
static int actionChildCalls;
static int ambientChildCalls;
static QueueEventHandle actionChildDispatch;
static QueueEventHandle ambientChildDispatch;
static bool preexistingRequestOnly;
static int ambientRequestCalls;
static int actionRequestCalls;
static QueueEventHandle selectedDispatch;
static QueueEventHandle oldDispatch;
static Object* ownerScopedActor;
static int ownerScopedCalls;
static int sceneryCalls;
static std::vector<int> callbackTimes;

static void check(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

static void checkCapture(bool expected, int map)
{
    using namespace multiplayer;
    check(!capturedSceneryMapTransition.has_value(), "previous capture leaked into a callback");
    bool captured = networkWorldCaptureScriptedMapTransition(MapTransition { map, 0, 21000, ROTATION_SE });
    check(captured == expected && capturedSceneryMapTransition.has_value() == expected,
        "ambient/action callback inherited the wrong map-capture eligibility");
    if (expected) check(capturedSceneryMapTransition->map == map,
        "ambient request overrode the intended action destination");
    capturedSceneryMapTransition.reset();
}

static void checkTravelRequests(bool actionOwned)
{
    using namespace multiplayer;
    if (!actionOwned && preexistingRequestOnly) return;
    SceneryTimerRollback* rollback = sceneryUseInProgress != nullptr ? sceneryUseInProgress
        : shortSceneryTimerContext->rollback;
    bool previous = rollback->requestedWorldMap;
    scripts_request_townmap();
    scripts_request_worldmap();
    check(rollback->requestedWorldMap == (actionOwned || previous),
        "ambient travel request was attributed to the scenery action");
    if (actionOwned) {
        ++actionRequestCalls;
        // Keep movement/rollback controls independent of travel approval.
        rollback->requestedWorldMap = previous;
    } else ++ambientRequestCalls;
}

int sceneryRollbackProto(int, Proto** result)
{
    static Proto prototype {};
    prototype.scenery.type = SCENERY_TYPE_LADDER_DOWN;
    *result = &prototype;
    return 0;
}

int sceneryRollbackDistance(int first, int second)
{
    return std::abs(first - second);
}

int sceneryRollbackMove(Object* actor, int tile, int elevation, Rect*)
{
    actor->tile = tile;
    actor->elevation = elevation;
    return 0;
}

int sceneryRollbackElevation(int elevation)
{
    map_elevation = elevation;
    return 0;
}

static void addTimer(Object* owner, int delay, int parameter)
{
    auto* event = static_cast<ScriptEvent*>(mem_malloc(sizeof(ScriptEvent)));
    check(event != nullptr, "timer allocation");
    *event = { owner->sid, parameter };
    check(queue_add(delay, owner, event, EVENT_TYPE_SCRIPT) == 0, "timer insertion");
}

int sceneryRollbackUse(Object* actor, Object* target)
{
    using namespace multiplayer;
    check(actor == commandActor && target == sceneryOwner, "wrong scenery use");
    if (advanceDuringUse) {
        if (causalTree) addTimer(target, 0, 14);
        QueueEventHandle dispatch = queue_current_event_handle();
        inc_game_time(3);
        queue_process();
        check(queue_current_event_handle() == dispatch && actingPlayerActor() == commandActor,
            "synchronous use did not restore its actor or dispatch");
        checkCapture(true, 20);
        checkTravelRequests(true);
    }
    addTimer(target, 2, 1);
    return 0;
}

int sceneryRollbackScript(int sid, int action)
{
    using namespace multiplayer;
    check(sid == sceneryOwner->sid && action == SCRIPT_PROC_TIMED, "wrong timed procedure");
    check(actingPlayerActor() == commandActor, "scenery lost its command actor");
    Object* actor = networkWorldScriptedSceneryTransitionActor(obj_dude);
    check(actor == commandActor, "scenery moved the wrong player");
    if (scriptParameter == 14) {
        actionChildDispatch = queue_current_event_handle();
        ++actionChildCalls;
        checkCapture(true, 20);
        checkTravelRequests(true);
        addTimer(sceneryOwner, 20, 15);
        return 0;
    }
    selectedDispatch = queue_current_event_handle();
    sceneryRollbackMove(actor, 21000, 0, nullptr);
    actor->rotation = ROTATION_NW;
    sceneryRollbackElevation(0);
    ++sceneryCalls;
    if (scheduleFollowups) addTimer(sceneryOwner, 20, 13);
    if (recursiveAdvance) {
        if (causalTree) addTimer(sceneryOwner, 0, 14);
        QueueEventHandle selected = queue_current_event_handle();
        // Same dispatch sequence as the VM's game_time_advance opcode.
        inc_game_time(1);
        queue_process();
        check(queue_current_event_handle() == selected && actingPlayerActor() == commandActor
                && networkWorldScriptedSceneryTransitionActor(obj_dude) == commandActor,
            "nested native queue did not restore the selected callback context");
        // Native queue interruptions alone are consumed by the VM opcode.
        // A terminal request still rejects the enclosing scenery action.
        if (interruptAfterScenery) game_user_wants_to_quit = 1;
    }
    checkCapture(true, 20);
    checkTravelRequests(true);
    if (advanceDuringUse && interruptAfterScenery) game_user_wants_to_quit = 1;
    return 0;
}

static int callback(Object* owner, void* data)
{
    using namespace multiplayer;
    auto* event = static_cast<ScriptEvent*>(data);
    callbackTimes.push_back(game_time());
    if (owner == sceneryOwner) {
        if (event->fixedParam == 11) {
            oldDispatch = queue_current_event_handle();
            check(!networkWorldRunSceneryTransitionTimer(owner, event->sid, event->fixedParam)
                    && actingPlayerActor() == obj_dude,
                "preexisting scenery timer inherited the command actor");
            checkCapture(false, 10);
            checkTravelRequests(false);
            addTimer(owner, 20, 12);
            if (causalTree) addTimer(owner, 0, 16);
            return 0;
        }
        if (event->fixedParam == 16) {
            check(actingPlayerActor() == obj_dude
                    && networkWorldScriptedSceneryTransitionActor(obj_dude) == obj_dude,
                "ambient grandchild inherited action context");
            checkCapture(false, 10);
            checkTravelRequests(false);
            ambientChildDispatch = queue_current_event_handle();
            ++ambientChildCalls;
            addTimer(owner, 20, 17);
            return 0;
        }
        int previous = scriptParameter;
        scriptParameter = event->fixedParam;
        bool handled = networkWorldRunSceneryTransitionTimer(owner, event->sid, event->fixedParam);
        if (event->fixedParam == 14) {
            // The native script handler executes nonselected callbacks after
            // the scenery bridge declines them. Queue scope retains ancestry.
            check(!handled, "descendant reused the exact selected timer identity");
            sceneryRollbackScript(event->sid, SCRIPT_PROC_TIMED);
        } else check(handled, "scenery timer context missing");
        scriptParameter = previous;
    } else {
        check(owner == worldEventOwner && actingPlayerActor() == obj_dude,
            "unrelated event inherited scenery actor");
        checkCapture(false, 10);
        checkTravelRequests(false);
        if (event->fixedParam == 1) {
            // An earlier native callback inserts another event at the scenery
            // deadline. Equal-time insertion places it after the scenery.
            if (advanceDuringUse) --obj_dude->data.critter.hp;
            else addTimer(owner, 1, 2);
        } else {
            check(event->fixedParam == 2 && sceneryCalls == 1,
                "interruption did not follow scenery callback");
            --obj_dude->data.critter.hp;
            return interruptAfterScenery && !recursiveAdvance ? 1 : 0;
        }
    }
    return 0;
}

static int ownerScopedCallback(Object* owner, void*)
{
    using namespace multiplayer;
    check(owner == ownerScopedActor && actingPlayerActor() == obj_dude,
        "non-script callback did not start in world context");
    checkCapture(false, 10);
    checkTravelRequests(false);
    {
        // Native poison establishes the affected actor's context internally.
        ScopedActorPlayerContext ownerContext(owner);
        check(actingPlayerActor() == owner, "native handler could not select its own actor");
        ++ownerScopedCalls;
    }
    check(actingPlayerActor() == obj_dude, "native owner scope did not restore world context");
    return 0;
}

static void runControl(unsigned player, bool interrupt, bool followups = false,
    bool recursive = false, bool duringUse = false, bool descendants = false)
{
    using namespace multiplayer;
    std::array<Object, 4> actors {};
    std::vector<std::pair<PlayerId, Object*>> roster;
    for (unsigned index = 0; index < actors.size(); ++index) {
        actors[index].id = 100 + index;
        actors[index].pid = actors[index].fid = 0x01000000;
        actors[index].tile = 20000 + index;
        actors[index].elevation = 1;
        actors[index].rotation = ROTATION_SE;
        actors[index].sid = -1;
        actors[index].data.critter.hp = 30;
        roster.emplace_back(PlayerId { index + 1 }, &actors[index]);
    }
    obj_dude = &actors[0];
    check(session.start(roster) == LocalSessionError::None, "session start");
    check(bindLocalPlayer(session, PlayerId { player }) == LocalPlayerError::None, "local binding");
    check(session.applyAuthoritativePhase(SessionPhase::Exploration, 2) == LocalSessionError::None,
        "exploration phase");
    worldMode = NetworkLaunchMode::Host;
    worldLocalPlayerId = PlayerId { player };
    map_elevation = 1;
    Object target {}, unrelated {};
    target.pid = target.fid = 0x02000001;
    target.sid = 0x0300000f;
    target.tile = 20003;
    target.elevation = 1;
    unrelated.sid = 0x03000010;
    auto registered = session.registerWorldObject(&target);
    check(static_cast<bool>(registered), "target registration");
    sceneryOwner = &target;
    commandActor = &actors[player - 1];
    worldEventOwner = &unrelated;
    interruptAfterScenery = interrupt;
    scheduleFollowups = followups;
    recursiveAdvance = recursive;
    advanceDuringUse = duringUse;
    causalTree = descendants;
    preexistingRequestOnly = !followups && !interrupt;
    ambientRequestCalls = actionRequestCalls = 0;
    scriptParameter = 1;
    actionChildCalls = ambientChildCalls = 0;
    actionChildDispatch = ambientChildDispatch = 0;
    sceneryCalls = 0;
    selectedDispatch = oldDispatch = 0;
    ownerScopedActor = &actors[player % actors.size()];
    ownerScopedCalls = 0;
    callbackTimes.clear();
    queue_init();
    set_game_time(1000000);
    game_user_wants_to_quit = 0;
    auto savedHandler = q_func[EVENT_TYPE_SCRIPT].handlerProc;
    auto savedOwnerHandler = q_func[EVENT_TYPE_POISON].handlerProc;
    q_func[EVENT_TYPE_SCRIPT].handlerProc = callback;
    q_func[EVENT_TYPE_POISON].handlerProc = ownerScopedCallback;
    addTimer(&unrelated, 1, 1);
    addTimer(&unrelated, duringUse ? 10 : 5, 3);
    if (followups) addTimer(&target, recursive || duringUse ? 3 : 1, 11);
    if (recursive || duringUse) check(queue_add(3, ownerScopedActor, nullptr, EVENT_TYPE_POISON) == 0,
        "owner-scoped callback insertion");
    commandProcessor.reset();
    GameCommand command;
    command.sequence = CommandSequence { 1 };
    command.playerId = PlayerId { player };
    command.actorId = session.playerActorId(command.playerId);
    command.expectedPhase = SessionPhase::Exploration;
    command.expectedPhaseRevision = session.phaseRevision();
    command.payload = SceneryTransitionCommand { registered.entityId };
    check(!scripts_take_worldmap_request(), "previous native travel request leaked between controls");
    if (preexistingRequestOnly) scripts_request_worldmap();
    auto result = networkWorldProcessCommand(command);
    check(actionRequestCalls > 0 && (preexistingRequestOnly || ambientRequestCalls > 0)
            && scripts_take_worldmap_request() && !scripts_take_worldmap_request()
            && !pendingWorldMapProposal.has_value(),
        "scenery consumed a preexisting/ambient travel request or created a false proposal");
    check(sceneryCalls == 1 && callbackTimes == (descendants && duringUse
            ? std::vector<int> { 1000003, 1000003, 1000003, 1000003, 1000005 }
            : descendants
            ? std::vector<int> { 1000001, 1000002, 1000003, 1000003, 1000003, 1000003 }
            : duringUse
            ? std::vector<int> { 1000003, 1000003, 1000005 }
            : recursive
            ? std::vector<int> { 1000001, 1000002, 1000003, 1000003 }
            : followups
            ? std::vector<int> { 1000001, 1000001, 1000002, 1000002 }
            : std::vector<int> { 1000001, 1000002, 1000002 }),
        "equal-deadline callback order");
    check(game_time() == (duringUse ? 1000005 : recursive ? 1000003 : 1000002)
            && actors[0].data.critter.hp == 29,
        "unrelated native event or time was rolled back");
    check(ownerScopedCalls == (recursive || duringUse ? 1 : 0), "native owner callback was skipped");
    check(actionChildCalls == (descendants ? 1 : 0) && ambientChildCalls == (descendants ? 1 : 0),
        "recursive action/ambient children were not dispatched");
    std::vector<QueueEventState> remaining;
    check(queue_capture_state(remaining)
            && remaining.size() == (followups ? (interrupt ? 2u : 3u) : 1u)
                + (descendants ? (interrupt ? 1u : 2u) : 0u)
            && remaining[0].owner == &unrelated && remaining[0].time == (duringUse ? 1000010 : 1000005)
            && remaining[0].payload[1] == 3,
        "future unrelated event changed or processed event restored");
    if (followups) {
        auto oldFollowup = std::find_if(remaining.begin(), remaining.end(), [](const auto& event) {
            return event.payload[1] == 12;
        });
        check(oldFollowup != remaining.end() && oldFollowup->owner == &target
                && oldFollowup->time == (recursive || duringUse ? 1000023 : 1000021),
            "preexisting target callback lost its follow-up on rejection");
        if (!interrupt) {
            auto actionFollowup = std::find_if(remaining.begin(), remaining.end(), [](const auto& event) {
                return event.payload[1] == 13;
            });
            check(actionFollowup != remaining.end() && actionFollowup->owner == &target
                    && actionFollowup->time == (duringUse ? 1000025 : 1000022),
                "accepted scenery callback lost its descendant timer");
        }
        std::vector<QueueEventEntry> entries;
        check(queue_capture_entries(entries) && oldDispatch != 0
                && selectedDispatch != 0 && oldDispatch != selectedDispatch,
            "callback provenance handles were not distinct");
        for (const auto& entry : entries) {
            if (entry.state.payload[1] == 12) check(entry.enqueueDispatch == oldDispatch,
                "ambient follow-up inherited action enqueue provenance");
            if (entry.state.payload[1] == 13) check(entry.enqueueDispatch == selectedDispatch,
                "action descendant lost selected enqueue provenance");
            if (entry.state.payload[1] == 15) check(!interrupt
                    && entry.enqueueDispatch == actionChildDispatch,
                "rejected action retained a recursive grandchild");
            if (entry.state.payload[1] == 17) check(entry.enqueueDispatch == ambientChildDispatch,
                "ambient grandchild lost its own enqueue provenance");
        }
        if (descendants) {
            check(std::count_if(entries.begin(), entries.end(), [&](const auto& entry) {
                    return entry.state.owner == &target && entry.state.payload[1] == 17;
                }) == 1, "ambient callback lost its recursive grandchild");
            check(std::count_if(entries.begin(), entries.end(), [&](const auto& entry) {
                    return entry.state.owner == &target && entry.state.payload[1] == 15;
                }) == (interrupt ? 0 : 1), "action grandchild ownership did not follow rejection/acceptance");
        }
    }
    check(obj_dude == &actors[0] && localPlayerActor() == commandActor
            && actingPlayerActor() == nullptr && !shortSceneryTimerContext.has_value()
            && !scriptedSceneryTransitionInProgress && !sceneryUseInProgress,
        "actor identity or timer scope leaked");
    if (interrupt) {
        check(result.result.status == CommandStatus::Rejected
                && result.result.rejection == CommandRejection::InvalidAction
                && result.result.eventCount == 0 && !result.event.has_value()
                && !networkWorldTakeDeferredEvent().has_value(),
            "interrupted scenery published a transition");
        for (unsigned index = 0; index < actors.size(); ++index) {
            check(actors[index].tile == 20000 + static_cast<int>(index)
                    && actors[index].elevation == 1 && actors[index].rotation == ROTATION_SE,
                "interrupted scenery did not restore player placement");
        }
        check(map_elevation == 1 && session.phase() == SessionPhase::Exploration
                && session.phaseRevision() == 2,
            "interrupted scenery changed local elevation or session phase");
    } else {
        check(result.result.status == CommandStatus::Accepted && result.event.has_value()
                && std::holds_alternative<SceneryTransitionedEvent>(result.event->payload)
                && commandActor->tile == 21000 && commandActor->elevation == 0
                && map_elevation == 0,
            "noninterrupting scenery did not commit");
    }
    q_func[EVENT_TYPE_SCRIPT].handlerProc = savedHandler;
    q_func[EVENT_TYPE_POISON].handlerProc = savedOwnerHandler;
    queue_exit();
    session.stop();
    worldMode = NetworkLaunchMode::Disabled;
    worldLocalPlayerId = {};
    obj_dude = nullptr;
    game_user_wants_to_quit = 0;
    std::printf("NATIVE_SCENERY_TIMER_ROLLBACK_PASS player=%u interrupt=%d followups=%d recursive=%d use_advance=%d descendants=%d\n",
        player, interrupt, followups, recursive, duringUse, descendants);
}
} // namespace fallout

int main()
{
    try {
        for (unsigned player = 1; player <= 4; ++player) fallout::runControl(player, true);
        fallout::runControl(3, false);
        for (unsigned player = 1; player <= 4; ++player) {
            fallout::runControl(player, true, true);
            fallout::runControl(player, false, true);
            fallout::runControl(player, true, true, true);
            fallout::runControl(player, false, true, true);
            fallout::runControl(player, true, true, false, true);
            fallout::runControl(player, false, true, false, true);
            fallout::runControl(player, true, true, true, false, true);
            fallout::runControl(player, false, true, true, false, true);
            fallout::runControl(player, true, true, false, true, true);
            fallout::runControl(player, false, true, false, true, true);
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "NATIVE_SCENERY_TIMER_ROLLBACK_FAIL %s\n", error.what());
        return 1;
    }
    return 0;
}

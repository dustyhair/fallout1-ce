#include "game/queue.cc"

#include <algorithm>
#include <cstdio>

namespace fallout {
bool GNW95_isActive = false;
char GNW95_title[256];
}

static fallout::Object first;
static fallout::Object second;
static fallout::Object added;
static int calls;
static int mode;
static fallout::QueueEventHandle outerHandle;
static fallout::QueueEventHandle innerHandle;
static bool dispatchRestored;

static int nestedDispatch(fallout::Object* owner, void*)
{
    using namespace fallout;
    if (owner == &first) {
        outerHandle = queue_current_event_handle();
        queue_add(7, &first, nullptr, EVENT_TYPE_POISON);
        int nestedResult = queue_process();
        dispatchRestored = nestedResult == 1 && queue_current_event_handle() == outerHandle;
        queue_add(9, &first, nullptr, EVENT_TYPE_POISON);
    } else {
        innerHandle = queue_current_event_handle();
        queue_add(8, &second, nullptr, EVENT_TYPE_POISON);
    }
    return 1;
}

static int clearOwner(fallout::Object* owner, void*)
{
    using namespace fallout;
    ++calls;
    if (mode == 1 && owner == &first) return 0;
    if (mode == 1) queue_remove(&first);
    if (mode == 2) {
        queue_remove(&second);
        if (queue_add(3, &added, nullptr, EVENT_TYPE_POISON) != 0) return 0;
    }
    if (mode == 3) return 0;
    queue_remove(owner);
    return 1;
}

int main()
{
    using namespace fallout;
    queue_init();
    // Removing another event owned by the current object invalidated the
    // native traversal's cached next pointer.
    if (queue_add(1, &first, nullptr, EVENT_TYPE_POISON) != 0
        || queue_add(2, &first, nullptr, EVENT_TYPE_POISON) != 0
        || queue_add(3, &second, nullptr, EVENT_TYPE_POISON) != 0) return 2;
    queue_clear_type(EVENT_TYPE_POISON, clearOwner);
    bool nextRemoved = calls == 2 && queue_next_time() == 0;

    // A later callback can remove a retained prior node, invalidating the
    // traversal's previous link as well.
    mode = 1; calls = 0;
    queue_add(1, &first, nullptr, EVENT_TYPE_POISON);
    queue_add(2, &second, nullptr, EVENT_TYPE_POISON);
    queue_clear_type(EVENT_TYPE_POISON, clearOwner);
    bool previousRemoved = calls == 2 && queue_next_time() == 0;

    // Newly scheduled events must survive this pass even if their allocation
    // reuses an address freed by the callback.
    mode = 2; calls = 0;
    queue_add(1, &first, nullptr, EVENT_TYPE_POISON);
    queue_add(2, &second, nullptr, EVENT_TYPE_POISON);
    queue_clear_type(EVENT_TYPE_POISON, clearOwner);
    std::vector<QueueEventState> state;
    bool rescheduled = calls == 1 && queue_capture_state(state)
        && state.size() == 1 && state.front().owner == &added;
    queue_clear();

    mode = 3; calls = 0;
    queue_add(1, &first, nullptr, EVENT_TYPE_POISON);
    queue_add(1, &second, nullptr, EVENT_TYPE_POISON);
    queue_clear_type(EVENT_TYPE_POISON, clearOwner);
    bool retainedOrder = calls == 2 && queue_capture_state(state)
        && state.size() == 2 && state[0].owner == &first && state[1].owner == &second;
    queue_clear();

    set_game_time(1000);
    queue_add(1, &first, nullptr, EVENT_TYPE_POISON);
    queue_add(1, &second, nullptr, EVENT_TYPE_POISON);
    queue_add(5, &added, nullptr, EVENT_TYPE_POISON);
    std::vector<QueueEventEntry> entries;
    bool capturedHandles = queue_capture_entries(entries) && entries.size() == 3
        && std::all_of(entries.begin(), entries.end(), [](const auto& entry) {
            return entry.enqueueDispatch == 0;
        });
    if (!capturedHandles) return 2;
    auto savedHandler = q_func[EVENT_TYPE_POISON].handlerProc;
    q_func[EVENT_TYPE_POISON].handlerProc = nestedDispatch;
    set_game_time(1001);
    bool nestedHandles = queue_current_event_handle() == 0 && queue_process() == 1
        && outerHandle == entries[0].handle && innerHandle == entries[1].handle
        && outerHandle != 0 && innerHandle != 0 && outerHandle != innerHandle
        && dispatchRestored && queue_current_event_handle() == 0;
    q_func[EVENT_TYPE_POISON].handlerProc = savedHandler;
    std::vector<QueueEventEntry> remaining;
    bool enqueueProvenance = queue_capture_entries(remaining) && remaining.size() == 4
        && remaining[0].enqueueDispatch == 0
        && remaining[1].enqueueDispatch == outerHandle
        && remaining[2].enqueueDispatch == innerHandle
        && remaining[3].enqueueDispatch == outerHandle;
    bool exactRemoval = !queue_remove_event(0) && !queue_remove_event(outerHandle)
        && enqueueProvenance
        && remaining[0].handle == entries[2].handle && remaining[0].state.owner == &added
        && queue_remove_event(entries[2].handle) && !queue_remove_event(entries[2].handle)
        && queue_remove_event(remaining[2].handle) && queue_remove_event(remaining[3].handle);
    bool freshHandles = queue_capture_entries(entries) && entries.size() == 1
        && entries[0].enqueueDispatch == outerHandle
        && queue_capture_state(state) && queue_replace_state(state)
        && queue_capture_entries(remaining) && remaining.size() == 1
        && remaining[0].handle != 0 && remaining[0].handle != entries[0].handle
        && remaining[0].enqueueDispatch == 0
        && !queue_remove_event(entries[0].handle) && queue_remove_event(remaining[0].handle);
    queue_exit();
    std::printf("NATIVE_QUEUE_ITERATION next=%d previous=%d rescheduled=%d retained_order=%d nested_handles=%d enqueue_provenance=%d exact_removal=%d fresh_handles=%d\n",
        nextRemoved, previousRemoved, rescheduled, retainedOrder, nestedHandles, enqueueProvenance, exactRemoval, freshHandles);
    return nextRemoved && previousRemoved && rescheduled && retainedOrder && nestedHandles
        && enqueueProvenance && exactRemoval && freshHandles ? 0 : 1;
}

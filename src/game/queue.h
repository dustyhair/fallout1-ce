#ifndef FALLOUT_GAME_QUEUE_H_
#define FALLOUT_GAME_QUEUE_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "game/object_types.h"
#include "plib/db/db.h"

namespace fallout {

typedef enum EventType {
    EVENT_TYPE_DRUG = 0,
    EVENT_TYPE_KNOCKOUT = 1,
    EVENT_TYPE_WITHDRAWAL = 2,
    EVENT_TYPE_SCRIPT = 3,
    EVENT_TYPE_GAME_TIME = 4,
    EVENT_TYPE_POISON = 5,
    EVENT_TYPE_RADIATION = 6,
    EVENT_TYPE_FLARE = 7,
    EVENT_TYPE_EXPLOSION = 8,
    EVENT_TYPE_ITEM_TRICKLE = 9,
    EVENT_TYPE_SNEAK = 10,
    EVENT_TYPE_EXPLOSION_FAILURE = 11,
    EVENT_TYPE_MAP_UPDATE_EVENT = 12,
    EVENT_TYPE_PLAYER_EXPLOSION = 13,
    EVENT_TYPE_PLAYER_EXPLOSION_FAILURE = 14,
    EVENT_TYPE_COUNT,
} EventType;

struct PlayerExplosionEvent {
    int playerId; // Stable roster identity, not an actor pointer.
};

typedef struct DrugEffectEvent {
    int drugPid;
    int stats[3];
    int modifiers[3];
} DrugEffectEvent;

typedef struct WithdrawalEvent {
    int field_0;
    int pid;
    int perk;
} WithdrawalEvent;

typedef struct ScriptEvent {
    int sid;
    int fixedParam;
} ScriptEvent;

typedef struct RadiationEvent {
    int radiationLevel;
    int isHealing;
} RadiationEvent;

typedef struct AmbientSoundEffectEvent {
    int ambientSoundEffectIndex;
} AmbientSoundEffectEvent;

typedef int QueueEventHandler(Object* owner, void* data);
typedef void QueueEventDataFreeProc(void* data);
typedef int QueueEventDataReadProc(DB_FILE* stream, void** dataPtr);
typedef int QueueEventDataWriteProc(DB_FILE* stream, void* data);

typedef struct EventTypeDescription {
    QueueEventHandler* handlerProc;
    QueueEventDataFreeProc* freeProc;
    QueueEventDataReadProc* readProc;
    QueueEventDataWriteProc* writeProc;
    bool field_10;
    QueueEventHandler* field_14;
} EventTypeDescription;

constexpr std::size_t kQueueEventStatePayloadValues = 6;

struct QueueEventState {
    int time = 0;
    int eventType = 0;
    Object* owner = nullptr;
    std::size_t payloadCount = 0;
    std::array<int, kQueueEventStatePayloadValues> payload {};
};

// Transient identity for a native queue node. Zero is invalid. Handles never
// enter saves or network payloads and are replaced on queue load/replacement.
using QueueEventHandle = std::uint64_t;
struct QueueEventEntry {
    QueueEventHandle handle = 0;
    // Dispatch that enqueued this node, or zero outside queue processing.
    // Loaded/replaced events have no process-local enqueue provenance.
    QueueEventHandle enqueueDispatch = 0;
    QueueEventState state;
};

extern EventTypeDescription q_func[EVENT_TYPE_COUNT];

// Allocate and validate a complete event list before changing native state.
// Staged event cleanup frees data and nodes without running event handlers.
class PreparedQueueEvents {
public:
    PreparedQueueEvents() = default;
    ~PreparedQueueEvents();
    PreparedQueueEvents(const PreparedQueueEvents&) = delete;
    PreparedQueueEvents& operator=(const PreparedQueueEvents&) = delete;
    bool prepare(const std::vector<QueueEventState>& state);
    bool rebindOwners(const std::vector<Object*>& owners);
    bool commit();

private:
    void* _events = nullptr;
    std::size_t _eventCount = 0;
    bool _prepared = false;
};

// Preserve persistent player timers while multiplayer replaces the peer actor.
// Event data stays intact; native Sneak/device/explosive exit effects still run.
class DetachedActorQueueEvents {
public:
    explicit DetachedActorQueueEvents(Object* actor);
    ~DetachedActorQueueEvents();
    DetachedActorQueueEvents(const DetachedActorQueueEvents&) = delete;
    DetachedActorQueueEvents& operator=(const DetachedActorQueueEvents&) = delete;
    void restore(Object* replacement);

private:
    Object* _actor;
    void* _events = nullptr;
};

void queue_init();
int queue_reset();
int queue_exit();
int queue_load(DB_FILE* stream);
int queue_save(DB_FILE* stream);
void queue_bind_loaded_owner(int savedActorId, Object* actor);
int queue_add(int delay, Object* owner, void* data, int eventType);
int queue_add_player_explosion(int delay, Object* owner, int playerId, bool premature);
int queue_remove(Object* owner);
int queue_remove_this(Object* owner, int eventType);
bool queue_remove_event(QueueEventHandle handle);
bool queue_find(Object* owner, int eventType);
bool queue_owner_id_is_resolved(int objectId);
int queue_process();
// The currently executing handler's node, or zero outside native dispatch.
QueueEventHandle queue_current_event_handle();
void queue_clear();
void queue_clear_type(int eventType, QueueEventHandler* fn);
int queue_next_time();
void queue_leaving_map();
bool queue_capture_state(std::vector<QueueEventState>& state);
bool queue_capture_entries(std::vector<QueueEventEntry>& entries);
bool queue_replace_state(const std::vector<QueueEventState>& state);

} // namespace fallout

#endif /* FALLOUT_GAME_QUEUE_H_ */

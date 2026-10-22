// Exercise the native detached reader with deterministic DB/prototype/art
// adapters. Engine object.cc remains the implementation under test.
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <limits>
#include <unordered_set>
#include <vector>

#include "game/gconfig.h"
#include "game/map.h"
#include "game/object.h"
#include "game/proto.h"
#include "game/scripts.h"

namespace {

int failures = 0;
int scriptLookups = 0;
int allocationAllowance = -1;
int writeAllowance = -1;
std::unordered_set<void*> liveAllocations;

void expect(bool condition, const char* message)
{
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        failures++;
    }
}

void appendInt(std::vector<unsigned char>& bytes, int value)
{
    unsigned int raw = static_cast<unsigned int>(value);
    bytes.push_back(raw >> 24);
    bytes.push_back(raw >> 16);
    bytes.push_back(raw >> 8);
    bytes.push_back(raw);
}

void replaceInt(std::vector<unsigned char>& bytes, std::size_t index, int value)
{
    unsigned int raw = static_cast<unsigned int>(value);
    for (std::size_t byte = 0; byte < 4; byte++) bytes[index * 4 + byte] = raw >> (24 - 8 * byte);
}

std::vector<unsigned char> record(int id, int pid, int sid, int count, int flags = 0)
{
    bool critter = PID_TYPE(pid) == fallout::OBJ_TYPE_CRITTER;
    std::array<int, 18> header { id, critter ? 20100 : -1, 0, 0, 0, 0, 0, 2,
        critter ? 0x1000001 : 1, flags, critter ? 2 : 0, pid, -1, 0, 0, 0, sid, -1 };
    std::vector<unsigned char> bytes;
    for (int value : header) appendInt(bytes, value);
    appendInt(bytes, count);
    appendInt(bytes, count + 10); // Serialized spare capacity is not allocated.
    appendInt(bytes, 0);
    int dataWords = critter ? 11 : 1;
    for (int index = 0; index < dataWords; index++) appendInt(bytes, index == 8 ? 35 : 0);
    return bytes;
}

std::vector<unsigned char> tree()
{
    auto root = record(200, 0x1000000, -1, 2, fallout::OBJECT_NO_REMOVE);
    auto container = record(201, 100, 0x02000001, 1);
    auto nested = record(202, 101, 0x02000002, 0);
    auto second = record(203, 102, -1, 0);
    appendInt(root, 2);
    root.insert(root.end(), container.begin(), container.end());
    appendInt(root, 4);
    root.insert(root.end(), nested.begin(), nested.end());
    appendInt(root, 1);
    root.insert(root.end(), second.begin(), second.end());
    return root;
}

} // namespace

namespace fallout {

struct DB_FILE {
    std::vector<unsigned char> bytes;
    std::size_t position = 0;
};

Config game_config {};
MapHeader map_data {};

int db_freadInt(DB_FILE* stream, int* result)
{
    if (stream->position + 4 > stream->bytes.size()) return -1;
    unsigned int value = 0;
    for (int index = 0; index < 4; index++) value = (value << 8) | stream->bytes[stream->position++];
    *result = static_cast<int>(value);
    return 0;
}

int db_fwriteInt(DB_FILE* stream, int value)
{
    if (writeAllowance == 0) return -1;
    if (writeAllowance > 0) --writeAllowance;
    appendInt(stream->bytes, value);
    return 0;
}

int proto_write_protoUpdateData(Object* object, DB_FILE* stream)
{
    const Inventory& inventory = object->data.inventory;
    if (db_fwriteInt(stream, inventory.length) != 0
        || db_fwriteInt(stream, inventory.capacity) != 0
        || db_fwriteInt(stream, 0) != 0) return -1;
    const bool critter = PID_TYPE(object->pid) == OBJ_TYPE_CRITTER;
    const int words = critter ? 11 : 1;
    for (int index = 0; index < words; ++index) {
        int value = 0;
        if (critter && index == 7) value = object->data.critter.combat.whoHitMeCid;
        if (critter && index == 8) value = object->data.critter.hp;
        if (db_fwriteInt(stream, value) != 0) return -1;
    }
    return 0;
}

void* mem_malloc(std::size_t size)
{
    if (allocationAllowance == 0) return nullptr;
    if (allocationAllowance > 0) allocationAllowance--;
    void* memory = std::malloc(size);
    if (memory != nullptr) liveAllocations.insert(memory);
    return memory;
}

void mem_free(void* memory)
{
    expect(liveAllocations.erase(memory) == 1, "allocation freed exactly once");
    std::free(memory);
}

int proto_read_protoUpdateData(Object* object, DB_FILE* stream)
{
    Inventory& inventory = object->data.inventory;
    int unused;
    if (db_freadInt(stream, &inventory.length) != 0 || db_freadInt(stream, &inventory.capacity) != 0
        || db_freadInt(stream, &unused) != 0) return -1;
    // These adapters cover critters and ordinary container items. Their
    // native records have 11 and 1 additional 32-bit fields respectively.
    int words = PID_TYPE(object->pid) == OBJ_TYPE_CRITTER ? 11 : 1;
    for (int index = 0; index < words; index++) {
        if (db_freadInt(stream, &unused) != 0) return -1;
        if (words == 11 && index == 8) object->data.critter.hp = unused;
    }
    return 0;
}

int proto_ptr(int, Proto** result)
{
    static Proto prototype {};
    prototype.item.type = ITEM_TYPE_CONTAINER;
    *result = &prototype;
    return 0;
}

int item_get_type(Object*) { return ITEM_TYPE_CONTAINER; }
char* proto_name(int) { return nullptr; }
int debug_printf(const char*, ...) { return 0; }
bool config_get_value(Config*, const char*, const char*, int* value)
{
    *value = 3;
    return true;
}
int art_id(int objectType, int frmId, int animType, int, int)
{
    return objectType << 24 | animType << 16 | frmId;
}
bool art_fid_valid(int fid) { return fid >= 0; }
int art_get_base_name(int, int id, char* output)
{
    if (id >= 20) return -1;
    std::strcpy(output, "fixture");
    return 0;
}
int scr_ptr(int, Script**)
{
    scriptLookups++;
    return -1;
}

} // namespace fallout

namespace {

void testNativeTree()
{
    fallout::DB_FILE stream { tree() };
    fallout::Object* object = nullptr;
    expect(fallout::obj_load_obj_detached(&stream, &object) == 0 && object != nullptr, "complete native inventory tree reads");
    if (object == nullptr) return;
    expect(stream.position == stream.bytes.size(), "reader consumes complete native tree");
    expect(object->tile == 20100 && object->elevation == 2 && object->rotation == 2, "remote placement retained");
    expect(object->data.critter.hp == 35 && object->data.critter.combat.whoHitMe == nullptr, "critter state retained without live combat pointer");
    const auto& inventory = object->data.inventory;
    expect(inventory.length == 2 && inventory.capacity == 2, "inventory allocates used slots only");
    const auto* container = inventory.items[0].item;
    const auto* nested = container->data.inventory.items[0].item;
    expect(inventory.items[0].quantity == 2 && container->data.inventory.items[0].quantity == 4, "nested stack quantities retained");
    expect(container->owner == object && nested->owner == container, "nested native ownership rebuilt");
    expect(container->sid == 0x02000001 && nested->sid == 0x02000002, "script IDs retained for later adoption");
    expect(container->elevation == 2 && nested->elevation == 2, "inventory inherits actor elevation");
    expect(scriptLookups == 0, "detached reader never binds scripts");
    fallout::obj_free_detached_tree(object);
    expect(liveAllocations.empty(), "complete tree frees despite OBJECT_NO_REMOVE");
    expect(scriptLookups == 0, "detached cleanup never touches scripts");
}

void testPartialReadsAndAllocationFailures()
{
    const auto complete = tree();
    for (std::size_t length = 0; length < complete.size(); length++) {
        fallout::DB_FILE stream { std::vector<unsigned char>(complete.begin(), complete.begin() + length) };
        fallout::Object* object = reinterpret_cast<fallout::Object*>(1);
        expect(fallout::obj_load_obj_detached(&stream, &object) != 0 && object == nullptr, "every truncated native record rejects cleanly");
        expect(liveAllocations.empty(), "truncated tree leaves no allocations");
    }
    for (int allowance = 0; allowance < 6; allowance++) {
        allocationAllowance = allowance;
        fallout::DB_FILE stream { complete };
        fallout::Object* object = nullptr;
        expect(fallout::obj_load_obj_detached(&stream, &object) != 0 && object == nullptr, "allocation failure rejects native tree");
        expect(liveAllocations.empty(), "allocation failure frees earlier objects");
    }
    allocationAllowance = -1;
}

void testMalformedNativeCounts()
{
    const auto complete = tree();
    std::vector<std::pair<std::size_t, int>> invalidFields {
        { 18, -1 }, { 18, std::numeric_limits<int>::max() }, { 19, 1 },
        { 1, 40000 }, { 6, -1 }, { 7, 6 }, { 8, -1 }, { 8, 0x1000FFF }, { 8, 0xF000001 }, { 10, 3 }, { 11, 100 },
        { 16, -2 }, { 16, 0x05000001 }, { 49, -2 }, { 49, 0x05000001 },
        { 13, -1 }, { 13, 9 }, { 14, -1 }, { 46, -1 }, { 46, 9 }, { 47, -1 },
        { 9, fallout::OBJECT_NO_SAVE }, { 32, 0 },
    };
    for (const auto& field : invalidFields) {
        auto malformed = complete;
        replaceInt(malformed, field.first, field.second);
        fallout::DB_FILE stream { malformed };
        fallout::Object* object = nullptr;
        expect(fallout::obj_load_obj_detached(&stream, &object) != 0 && object == nullptr, "malformed native placement/count/type/quantity rejected");
        expect(liveAllocations.empty(), "malformed native tree frees all allocations");
    }
    auto deep = record(300, 0x1000000, -1, 1);
    for (int index = 0; index < 65; index++) {
        appendInt(deep, 1);
        auto item = record(301 + index, 100, -1, index == 64 ? 0 : 1);
        deep.insert(deep.end(), item.begin(), item.end());
    }
    fallout::DB_FILE stream { deep };
    fallout::Object* object = nullptr;
    expect(fallout::obj_load_obj_detached(&stream, &object) != 0 && object == nullptr, "excessive inventory nesting rejected");
    expect(liveAllocations.empty(), "deep tree rejection frees allocations");
}

void testNativeWriteConservation()
{
    using namespace fallout;
    Object attacker {};
    attacker.cid = 321;
    Object child {};
    child.id = 501;
    child.pid = 100;
    child.sid = -1;
    Object actor {};
    actor.id = 500;
    actor.pid = 0x1000000;
    actor.sid = -1;
    actor.data.critter.hp = 35;
    InventoryItem item { &child, 3 };
    actor.data.inventory = { 1, 1, &item };
    child.owner = &actor;

    for (Object* attackerPointer : { static_cast<Object*>(nullptr), &attacker }) {
        actor.data.critter.combat.whoHitMe = attackerPointer;
        std::array<unsigned char, sizeof(Object)> expectedActor;
        std::array<unsigned char, sizeof(Object)> expectedChild;
        std::memcpy(expectedActor.data(), &actor, sizeof(actor));
        std::memcpy(expectedChild.data(), &child, sizeof(child));
        DB_FILE success;
        expect(obj_save_obj(&success, &actor) == 0, "native critter tree writes");
        expect(std::memcmp(expectedActor.data(), &actor, sizeof(actor)) == 0
            && std::memcmp(expectedChild.data(), &child, sizeof(child)) == 0,
            "successful write preserves live native objects");
        // 18 header words, three inventory words, then field_0 and seven
        // combat words. The last combat word is the serialized attacker CID.
        const std::size_t cidOffset = 28 * sizeof(int);
        DB_FILE cidStream { success.bytes, cidOffset };
        int cid = 0;
        expect(db_freadInt(&cidStream, &cid) == 0
            && cid == (attackerPointer != nullptr ? attacker.cid : -1),
            "disk record stores attacker CID without retaining pointer bytes");
        const std::size_t words = success.bytes.size() / sizeof(int);
        for (std::size_t allowance = 0; allowance < words; ++allowance) {
            // Keep faults independent when this regression runs against the
            // old writer, whose first failure corrupts the live union.
            std::memcpy(&actor, expectedActor.data(), sizeof(actor));
            writeAllowance = static_cast<int>(allowance);
            DB_FILE partial;
            expect(obj_save_obj(&partial, &actor) != 0, "every failed native record word rejects");
            expect(std::memcmp(expectedActor.data(), &actor, sizeof(actor)) == 0
                && std::memcmp(expectedChild.data(), &child, sizeof(child)) == 0
                && actor.data.inventory.items[0].quantity == 3
                && child.owner == &actor,
                "failed native write preserves attacker pointer and inventory");
            expect(partial.bytes.size() == allowance * sizeof(int)
                && std::equal(partial.bytes.begin(), partial.bytes.end(), success.bytes.begin()),
                "failed native write retains compatible completed record bytes");
        }
        writeAllowance = -1;
        std::memcpy(&actor, expectedActor.data(), sizeof(actor));
    }
}

void testDormantNativeLighting()
{
    auto bytes = record(300, 0x1000000, -1, 0);
    replaceInt(bytes, 13, 8);
    // obj_set_light accepts this value. Hidden/unconnected objects can retain
    // it until the live renderer clamps an active light to LIGHT_LEVEL_MAX.
    replaceInt(bytes, 14, 70000);
    fallout::DB_FILE stream { bytes };
    fallout::Object* object = nullptr;
    expect(fallout::obj_load_obj_detached(&stream, &object) == 0 && object != nullptr,
        "native dormant light above active rendering maximum remains compatible");
    if (object != nullptr) {
        expect(object->lightDistance == 8 && object->lightIntensity == 70000,
            "detached preflight preserves native dormant lighting fields");
        fallout::obj_free_detached_tree(object);
    }
    expect(liveAllocations.empty(), "dormant native light tree frees cleanly");
}

} // namespace

int main()
{
    testNativeTree();
    testPartialReadsAndAllocationFailures();
    testMalformedNativeCounts();
    testDormantNativeLighting();
    testNativeWriteConservation();
    if (failures != 0) return 1;
    std::cout << "Detached native object tests passed\n";
    return 0;
}

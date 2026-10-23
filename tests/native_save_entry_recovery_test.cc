// Public multiplayer entrypoints must recover an interrupted publication
// before examining its potentially missing header or mismatched sidecar.
#include "game/loadsave.cc"
#include "multiplayer/character_lobby.h"

#include <fstream>
#include <iterator>

namespace fallout {
bool GNW95_isActive = false;
char GNW95_title[256];
}

namespace {

using namespace fallout;
using namespace fallout::multiplayer;
namespace fs = std::filesystem;

const std::vector<std::uint8_t> nativeBytes { 0x12, 0x34, 0x56, 0x78 };
const std::vector<std::uint8_t> mapBytes { 0x9A, 0xBC, 0xDE, 0xF0 };
std::vector<std::uint8_t> metadataBytes;

std::vector<std::uint8_t> read(const fs::path& path)
{
    std::ifstream stream(path, std::ios::binary);
    return { std::istreambuf_iterator<char>(stream), {} };
}

bool write(const fs::path& path, const std::vector<std::uint8_t>& bytes)
{
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    stream.close();
    return stream.good();
}

bool makeMetadata()
{
    MultiplayerSaveSidecar sidecar;
    sidecar.generation = 5;
    sidecar.saveDatDigest = updateMultiplayerSaveDigest(kMultiplayerSaveDigestOffset,
        nativeBytes.data(), nativeBytes.size());
    std::vector<PlayerId> players;
    for (std::uint32_t id = 1; id <= 4; ++id) {
        CharacterCreationSheet sheet;
        sheet.playerId = PlayerId { id };
        sheet.name = "Player " + std::to_string(id);
        sheet.primaryStats = { 5, 5, 5, 5, 5, 5, 10 };
        sheet.taggedSkills = { 0, 6, 14 };
        SavedPlayerCharacter player;
        player.playerId = sheet.playerId;
        player.actorId = EntityId { id };
        player.name = sheet.name;
        player.build = characterBuildFromSheet(sheet);
        if (id != 1) {
            player.objectData = { static_cast<std::uint8_t>(id), 0xAA, 0xBB, 0xCC };
            player.reconnectToken.bytes[0] = static_cast<std::uint8_t>(id);
            player.replacementAllowed = true;
        }
        sidecar.players.push_back(player);
        sidecar.ownership.push_back({ player.actorId, player.playerId });
        players.push_back(player.playerId);
    }
    LootDistributionController loot;
    if (loot.begin(players) != LootDistributionError::None) return false;
    sidecar.lootDistribution = loot.state();
    return encodeMultiplayerSave(sidecar, metadataBytes) == MultiplayerSaveError::None;
}

bool checkpoint(const fs::path& slot)
{
    fs::remove_all(slot);
    fs::create_directories(slot);
    failedSaveRestorations.clear();
    return write(slot / "SAVE.DAT", nativeBytes) && write(slot / "MAP.SAV", mapBytes)
        && write(slot / "MULTI.DAT", metadataBytes);
}

bool intact(const fs::path& slot)
{
    return read(slot / "SAVE.DAT") == nativeBytes && read(slot / "MAP.SAV") == mapBytes
        && read(slot / "MULTI.DAT") == metadataBytes;
}

bool backupsIntact(const fs::path& slot)
{
    return read(slot / "SAVE.BAK") == nativeBytes && read(slot / "MAP.BAK") == mapBytes
        && read(slot / "MULTI.RSV") == metadataBytes;
}

bool prepare(const fs::path& slot, bool recovery)
{
    if (!checkpoint(slot)) return false;
    recovery_slot_active = recovery;
    slot_cursor = recovery ? 9 : 0;
    return SaveBackup() == 0 && RecordPendingSaveRollback();
}

bool availability(const fs::path& slot, const char* corruption)
{
    if (!prepare(slot, true)) return false;
    if (strcmp(corruption, "missing_header") == 0) fs::remove(slot / "SAVE.DAT");
    else if (strcmp(corruption, "truncated_header") == 0) write(slot / "SAVE.DAT", { 0xFF });
    else write(slot / "MULTI.DAT", { 0xFF });
    recovery_slot_active = false;
    slot_cursor = 4;
    bool present = MultiplayerRecoverySaveExists();
    bool restored = intact(slot) && !fs::exists(slot / "SAVE.RBK");
    bool context = !recovery_slot_active && slot_cursor == 4;
    std::printf("NATIVE_SAVE_RECOVERY_ENTRY case=%s present=%d restored=%d context=%d\n", corruption, present, restored, context);
    return present && restored && context;
}

bool failedRecovery(const fs::path& slot, bool malformed)
{
    if (!prepare(slot, true)) return false;
    auto record = read(slot / "SAVE.RBK");
    if (malformed) write(slot / "SAVE.RBK", { 'b', 'a', 'd' });
    else {
        fs::remove(slot / "MAP.SAV");
        fs::create_directory(slot / "MAP.SAV");
        write(slot / "MAP.SAV/blocker", { 1 });
    }
    recovery_slot_active = false;
    slot_cursor = 4;
    bool refused = !MultiplayerRecoverySaveExists();
    bool retained = fs::is_regular_file(slot / "SAVE.RBK") && backupsIntact(slot)
        && read(slot / "SAVE.DAT") == nativeBytes && read(slot / "MULTI.DAT") == metadataBytes;
    bool context = !recovery_slot_active && slot_cursor == 4;
    if (malformed) write(slot / "SAVE.RBK", record);
    else fs::remove_all(slot / "MAP.SAV");
    bool retried = MultiplayerRecoverySaveExists() && intact(slot) && !fs::exists(slot / "SAVE.RBK");
    std::printf("NATIVE_SAVE_RECOVERY_REFUSAL malformed=%d refused=%d backups_retained=%d context=%d retry=%d\n",
        malformed, refused, retained, context, retried);
    return refused && retained && context && retried;
}

bool directEntry(const fs::path& slot, bool missing)
{
    if (!prepare(slot, false)) return false;
    if (missing) fs::remove(slot / "SAVE.DAT");
    else write(slot / "SAVE.DAT", { 0xFF });
    recovery_slot_active = true;
    slot_cursor = 6;
    // The four-byte fixture deliberately has no native game header. The
    // pending transaction must still recover before header validation fails.
    bool rejectedHeader = !LoadMultiplayerGameSlot(0);
    bool restored = intact(slot) && !fs::exists(slot / "SAVE.RBK");
    bool context = recovery_slot_active && slot_cursor == 6;
    std::printf("NATIVE_SAVE_DIRECT_ENTRY missing=%d header_rejected=%d restored_before_header=%d context=%d\n",
        missing, rejectedHeader, restored, context);
    return rejectedHeader && restored && context;
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 2 || db_init(nullptr, nullptr, argv[1], 0) == INVALID_DATABASE_HANDLE) return 2;
    config_init(&game_config);
    config_set_string(&game_config, GAME_CONFIG_SYSTEM_KEY, GAME_CONFIG_MASTER_PATCHES_KEY, argv[1]);
    patches = argv[1];
    if (!makeMetadata()) return 3;
    const fs::path root = argv[1];
    const fs::path recovery = root / "SAVEGAME/RECOVERY";
    bool passed = checkpoint(recovery);
    recovery_slot_active = false;
    slot_cursor = 4;
    passed = MultiplayerRecoverySaveExists() && intact(recovery)
        && !recovery_slot_active && slot_cursor == 4 && passed;
    for (const char* corruption : { "missing_header", "truncated_header", "corrupt_metadata" })
        passed = availability(recovery, corruption) && passed;
    passed = failedRecovery(recovery, false) && passed;
    passed = failedRecovery(recovery, true) && passed;
    char host[] = "--multiplayer-host=28199";
    char count[] = "--multiplayer-players=4";
    char name[] = "entry-test";
    char* arguments[] = { name, host, count };
    passed = networkRuntimeConfigure(3, arguments) && passed;
    passed = directEntry(root / "SAVEGAME/SLOT01", false) && passed;
    passed = directEntry(root / "SAVEGAME/SLOT01", true) && passed;
    db_exit();
    std::printf("NATIVE_SAVE_ENTRY_RECOVERY_%s controls=8 actual_public_entrypoints=1\n", passed ? "PASS" : "FAIL");
    return passed ? 0 : 1;
}

#include <iostream>
#include <string>

#include "multiplayer/character_lobby.h"
#include "multiplayer/save_sidecar.h"

using namespace fallout::multiplayer;

namespace {

int failures = 0;

void expect(bool condition, const std::string& description)
{
    if (!condition) {
        std::cerr << "FAIL: " << description << '\n';
        failures++;
    }
}

MultiplayerSaveSidecar makeSave(std::size_t count)
{
    MultiplayerSaveSidecar sidecar;
    sidecar.generation = 9;
    sidecar.saveDatDigest = 0x12345678;
    std::vector<PlayerId> ids;
    for (std::uint32_t id = 1; id <= count; id++) {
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
        player.build.activeHand = id % 2;
        if (id != 1) {
            player.objectData = { static_cast<std::uint8_t>(id), 0xAA, 0xBB, static_cast<std::uint8_t>(id + 1) };
            player.reconnectToken.bytes[0] = static_cast<std::uint8_t>(id);
            player.replacementAllowed = true;
        }
        sidecar.players.push_back(player);
        sidecar.ownership.push_back({ player.actorId, player.playerId });
        ids.push_back(player.playerId);
    }
    LootDistributionController loot;
    expect(loot.begin(ids) == LootDistributionError::None, "save loot roster initializes");
    sidecar.lootDistribution = loot.state();
    return sidecar;
}

void testFourPlayerVersionEight()
{
    auto sidecar = makeSave(4);
    expect(sidecar.version == 8, "four-player saves reuse version eight");
    expect(validateNativeMultiplayerSave(sidecar, 4) == MultiplayerSaveError::None, "complete four-player native metadata accepted");
    std::vector<std::uint8_t> bytes;
    expect(encodeMultiplayerSave(sidecar, bytes) == MultiplayerSaveError::None, "four-player sidecar encodes");
    auto decoded = decodeMultiplayerSave(bytes);
    expect(decoded && decoded.sidecar.players == sidecar.players, "every remote object blob and character survives round trip");
    expect(decoded && decoded.sidecar.saveDatDigest == sidecar.saveDatDigest
        && decoded.sidecar.lootDistribution.roster == sidecar.lootDistribution.roster, "save digest and roster survive round trip");
    expect(validateNativeMultiplayerSave(sidecar, 2) == MultiplayerSaveError::InvalidPlayerCount, "four-player save cannot load into two-player host");
    expect(validateNativeMultiplayerSave(sidecar, 3) == MultiplayerSaveError::InvalidPlayerCount, "four-player save cannot load into three-player host");
    for (std::size_t index = 1; index < 4; index++) {
        auto incomplete = sidecar;
        incomplete.players[index].objectData.clear();
        expect(validateNativeMultiplayerSave(incomplete, 4) == MultiplayerSaveError::InvalidPlayerObjectData, "every remote slot needs its native tree");
    }
    auto nonconsecutive = sidecar;
    nonconsecutive.players.back().playerId = PlayerId { 5 };
    nonconsecutive.ownership.back().ownerId = PlayerId { 5 };
    nonconsecutive.lootDistribution.roster.back() = PlayerId { 5 };
    expect(validateMultiplayerSave(nonconsecutive) == MultiplayerSaveError::None, "generic sidecars still support larger stable ID rosters");
    expect(validateNativeMultiplayerSave(nonconsecutive, 4) == MultiplayerSaveError::InvalidPlayerId, "native roster requires exact consecutive IDs");
    auto mismatchedLoot = sidecar;
    mismatchedLoot.lootDistribution.roster[2] = PlayerId { 4 };
    expect(validateNativeMultiplayerSave(mismatchedLoot, 4) == MultiplayerSaveError::InvalidLootState, "native save rejects changed loot roster");
}

void testLegacyTwoPlayerMigration()
{
    auto legacy = makeSave(2);
    legacy.version = 2;
    for (auto& player : legacy.players) {
        player.reconnectToken = {};
        player.build.activeHand = 0;
    }
    expect(validateNativeMultiplayerSave(legacy, 2) == MultiplayerSaveError::None, "legacy two-player save with guest tree remains accepted");
    std::vector<std::uint8_t> bytes;
    expect(encodeMultiplayerSave(legacy, bytes) == MultiplayerSaveError::None, "legacy save encodes");
    auto decoded = decodeMultiplayerSave(bytes);
    expect(decoded && validateNativeMultiplayerSave(decoded.sidecar, 2) == MultiplayerSaveError::None, "legacy decode migrates roster and native tree");
    expect(decoded && decoded.sidecar.players[1].objectData == legacy.players[1].objectData
        && decoded.sidecar.players[1].replacementAllowed, "legacy guest tree and replacement policy retained");
    expect(validateNativeMultiplayerSave(legacy, 4) == MultiplayerSaveError::InvalidPlayerCount, "legacy save does not invent two extra players");
    legacy.version = 1;
    legacy.players[1].objectData.clear();
    expect(validateMultiplayerSave(legacy) == MultiplayerSaveError::None, "metadata-only version one remains decodable");
    expect(validateNativeMultiplayerSave(legacy, 2) == MultiplayerSaveError::InvalidPlayerObjectData, "network load requires actual remote inventory data");
}

} // namespace

int main()
{
    testFourPlayerVersionEight();
    testLegacyTwoPlayerMigration();
    if (failures != 0) return 1;
    std::cout << "Native save sidecar tests passed\n";
    return 0;
}

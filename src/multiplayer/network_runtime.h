#ifndef FALLOUT_MULTIPLAYER_NETWORK_RUNTIME_H_
#define FALLOUT_MULTIPLAYER_NETWORK_RUNTIME_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "multiplayer/character_lobby.h"
#include "multiplayer/network_bootstrap.h"
#include "multiplayer/network_lobby.h"

namespace fallout {

struct Object;

namespace multiplayer {

bool networkRuntimeConfigure(int argc, char** argv);
bool networkRuntimeStart();
bool networkRuntimeHost(std::uint16_t port = kDefaultMultiplayerPort);
bool networkRuntimeJoin(const char* endpoint);
void networkRuntimeDisconnect();
NetworkLaunchMode networkRuntimeMode();
std::size_t networkRuntimePlayerCount();
std::uint16_t networkRuntimeHostPort();
bool networkRuntimeLobbySeatConnected(PlayerId playerId);
bool networkRuntimeSetPlayerCount(std::size_t playerCount);
const CharacterCreationSheet* networkRuntimeSheet(PlayerId playerId);
std::string networkRuntimePlayerName(PlayerId playerId);
bool networkRuntimeIsGuestReplica();
PlayerId networkRuntimePresentedPlayerId();
bool networkRuntimeConnected();
bool networkRuntimeHostWorldActive();
bool networkRuntimeSaveAllowed();
bool networkRuntimeSimulationStopped();
bool networkRuntimeInitialWorldWaiting();
bool networkRuntimeInitialAnimationDrainAllowed();
MultiplayerSaveError networkRuntimeCaptureSave(std::uint64_t generation,
    std::uint64_t saveDatDigest,
    MultiplayerSaveSidecar& sidecar);
bool networkRuntimeStageLoadedSave(const MultiplayerSaveSidecar& sidecar,
    Object* savedGuestActor);
bool networkRuntimeStageLoadedSave(const MultiplayerSaveSidecar& sidecar,
    const std::vector<std::pair<PlayerId, Object*>>& savedRemoteActors);
void networkRuntimeEndHostSession();
std::optional<int> networkRuntimePresentStory(StoryPresentationKind kind, int movie,
    std::uint32_t flags, const std::vector<int>& slides = {});
void networkRuntimeProcessPendingStory();
void networkRuntimeStoryTick();
bool networkRuntimeFailed();
const char* networkRuntimeStatus();
const CharacterCreationSheet* networkRuntimeLocalSheet();
const CharacterCreationSheet* networkRuntimePeerSheet();
bool networkRuntimeSendChatMessage(const char* text);
std::optional<LobbyChatMessage> networkRuntimeTakeChatMessage();
bool networkRuntimeHandleGameChatInput(int keyCode);
bool networkRuntimeHandleCombatInput(int keyCode);
void networkRuntimeRequestCombatTurnCheckpoint();
bool networkRuntimeSmokeTestEnabled();
bool networkRuntimeSmokeTestMissingMovie();
bool networkRuntimeSmokeTestPipboyScreensaver();
const char* networkRuntimeSmokeTestMap();
bool networkRuntimeRunSmokeTest();
bool networkRuntimeSubmitLocalCharacter(Object* actor);
bool networkRuntimePrepareLoadedSaveLobby();
bool networkRuntimeWaitForLobby();
bool networkRuntimeLobbyReady();
bool networkRuntimeRequestStart();
bool networkRuntimeStartRequested();
bool networkRuntimeEnterWorld();
bool networkRuntimeSubmitLocalMove(int destinationTile, int elevation, bool running);
bool networkRuntimeSubmitLocalFacing(int rotation);
bool networkRuntimeSubmitCombatAttack(EntityId targetId, std::int32_t hitMode, std::int32_t hitLocation);
bool networkRuntimeSubmitCombatItem(EntityId itemId, EntityId targetId = {});
bool networkRuntimeActivateAutomapScanner(Object* scanner);
bool networkRuntimeHandleInventoryAction(Object* item, InventoryAction action,
    Object* ammo = nullptr, std::uint32_t quantity = 1);
bool networkRuntimeHandleLocalCombatStart(Object* target = nullptr, int hitMode = 4, int hitLocation = 8);
bool networkRuntimeSubmitCharacterAdvance(const CharacterAdvanceCommand& command);
bool networkRuntimeSubmitEquipment(const EquipmentCommand& equipment);
bool networkRuntimeSubmitCombatReload(EntityId weaponId, std::int32_t hitMode);
bool networkRuntimeHandleCombatItemUse(Object* item);
bool networkRuntimeHandleCombatReload(Object* weapon, std::int32_t hitMode);
bool networkRuntimeHandleLocalDoorUse(Object* target);
bool networkRuntimeHandleLocalSceneryTransition(Object* target);
bool networkRuntimeHandleLocalPickup(Object* target);
bool networkRuntimeHandleLocalLoot(Object* target);
bool networkRuntimeHandleLocalSkillUse(Object* target, int skill);
bool networkRuntimeHandleLocalItemUse(Object* actor, Object* item, Object* target);
bool networkRuntimeSubmitLocalElevator(std::int32_t elevatorType, std::int32_t destinationLevel);
bool networkRuntimeSubmitLocalExitGrid(EntityId exitId);
bool networkRuntimeSubmitLocalSceneryTransition(EntityId transitionId);
bool networkRuntimeSubmitLocalRest(std::int32_t minutes);
bool networkRuntimeSharedRestEnabled();
std::int32_t networkRuntimePendingRestMinutes();
std::string networkRuntimePendingRestProposerName();
bool networkRuntimeLocalRestProposal();
bool networkRuntimeHandleLocalAttack(Object* target, int hitMode, int hitLocation);
bool networkRuntimeGiveItemToPlayer(EntityId destinationActorId, EntityId itemId, std::uint32_t quantity);
bool networkRuntimeRequestSharedModal(SharedModalKind kind, bool open);
bool networkRuntimeSubmitLocalWorldMapRoute(std::int32_t targetX, std::int32_t targetY, bool clear = false);
void networkRuntimeFlushWorldMapTerminalEvent();
bool networkRuntimeBlockUnsupportedSharedModal(SharedModalKind kind);
bool networkRuntimeHandleLocalTalk(Object* target);
bool networkRuntimeSubmitLocalTalk(EntityId targetId);
bool networkRuntimeBeginDialogue();
void networkRuntimeEndDialogue();
bool networkRuntimeSubmitDialogueVote(std::uint64_t revision, std::uint8_t option);
bool networkRuntimeSubmitNpcBarter(const NpcBarterCommand& command);
bool networkRuntimeBeginNpcBarter(EntityId sellerId);
bool networkRuntimeSubmitDirectTrade(const DirectTradeCommand& trade);
bool networkRuntimeBeginDirectTrade(EntityId otherActorId);
void networkRuntimeObserveDialogueDecision(std::uint64_t revision, std::uint8_t option);
bool networkRuntimeProcessPendingTalk();
bool networkRuntimeWorldPaused();
// Unwind nested native screens after an authoritative terminal party outcome.
bool networkRuntimeProcessPartyDefeat();
bool networkRuntimeHandleLocalLootTargetChange(Object* target);
bool networkRuntimeHandleLocalInventoryTransfer(Object* source,
    Object* destination,
    Object* item,
    std::uint32_t quantity,
    std::uint32_t sourceQuantity);

enum class NetworkInventoryTransferDisposition {
    ApplyLocally,
    DeferToHost,
    Reject,
};

NetworkInventoryTransferDisposition networkRuntimePrepareLocalInventoryTransfer(Object* source,
    Object* destination,
    Object* item,
    std::uint32_t quantity,
    std::uint32_t availableQuantity);

enum class NetworkItemDropDisposition {
    ApplyLocally,
    DeferToHost,
    Reject,
};

NetworkItemDropDisposition networkRuntimePrepareLocalItemDrop(Object* source,
    Object* item,
    std::uint32_t quantity,
    std::uint32_t sourceQuantity);
void networkRuntimeHandleLocalItemDrop(Object* source,
    Object* item,
    std::uint32_t quantity,
    std::uint32_t sourceQuantity);
bool networkRuntimeHandleLocalMoneyDrop(Object* source, Object* item, std::uint32_t quantity);
void networkRuntimeLeaveWorld();
void networkRuntimeStop();

} // namespace multiplayer
} // namespace fallout

#endif /* FALLOUT_MULTIPLAYER_NETWORK_RUNTIME_H_ */

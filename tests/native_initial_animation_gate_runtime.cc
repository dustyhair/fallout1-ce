#include "multiplayer/network_runtime.cc"
namespace fallout { namespace multiplayer {
bool prepareInitialAnimationRuntime(const std::vector<CharacterCreationSheet>& sheets, std::vector<NetworkPeerStream> streams)
{
    launchOptions.mode = NetworkLaunchMode::Host;
    configuredPlayers = 4;
    return lobby.startRosterHost(SessionId { 997 }, sheets, std::move(streams));
}
void initialAnimationRuntimeState(bool waiting, bool drain, bool capacity)
{
    initialHostWorldWaiting = waiting;
    initialSetupAnimationDrain = drain;
    if (capacity) lobby.abortSnapshotCapacity();
}
void finishInitialAnimationRuntime()
{
    initialHostWorldWaiting = initialSetupAnimationDrain = false;
    lobby.stop();
    launchOptions = {};
    configuredPlayers = 2;
}
} }

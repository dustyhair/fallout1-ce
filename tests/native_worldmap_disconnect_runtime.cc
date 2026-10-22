// Exercise actual host ingress up to its next native simulation tick. No UI or
// game assets are needed for the preceding lobby/connectivity work.
namespace fallout {
namespace multiplayer {
void stopWorldMapDisconnectIngress();
}
}
#define networkWorldCombatTick stopWorldMapDisconnectIngress
#include "multiplayer/network_runtime.cc"
#undef networkWorldCombatTick

namespace fallout {
namespace multiplayer {
namespace {
struct WorldMapDisconnectIngressComplete {};
}

void stopWorldMapDisconnectIngress()
{
    throw WorldMapDisconnectIngressComplete {};
}

bool prepareWorldMapDisconnectRuntime(const std::vector<CharacterCreationSheet>& sheets,
    std::vector<NetworkPeerStream> peers)
{
    launchOptions = {};
    launchOptions.mode = NetworkLaunchMode::Host;
    configuredPlayers = sheets.size();
    lobbyStarted = rosterGameplayStarted = true;
    return lobby.startRosterHost(SessionId { 991 }, sheets, std::move(peers));
}

bool pumpWorldMapDisconnectRuntime()
{
    try {
        networkRuntimeBackgroundProcess();
    } catch (const WorldMapDisconnectIngressComplete&) {
        return true;
    }
    return false;
}

bool worldMapDisconnectPeersIsolated(PlayerId dropped)
{
    if (lobby.state() != NetworkLobbyState::Ready
        || lobby.connectedPeerIds().size() != 2) return false;
    for (unsigned id = 2; id <= 4; ++id) {
        if (lobby.peerConnected(PlayerId { id }) != (id != dropped.value)) return false;
    }
    return true;
}

void stopWorldMapDisconnectRuntime()
{
    lobby.stop();
    lobbyStarted = rosterGameplayStarted = false;
    configuredPlayers = 2;
    launchOptions = {};
}
}
}

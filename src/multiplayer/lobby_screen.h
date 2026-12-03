#ifndef FALLOUT_MULTIPLAYER_LOBBY_SCREEN_H_
#define FALLOUT_MULTIPLAYER_LOBBY_SCREEN_H_

namespace fallout {
namespace multiplayer {

enum class MultiplayerLobbyScreenResult {
    Back,
    StartGame,
    ResumeRecovery,
};

MultiplayerLobbyScreenResult multiplayerLobbyScreen(bool recoveryLoadFailed = false);

} // namespace multiplayer
} // namespace fallout

#endif /* FALLOUT_MULTIPLAYER_LOBBY_SCREEN_H_ */

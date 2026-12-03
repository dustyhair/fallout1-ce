#ifndef FALLOUT_GAME_LOADSAVE_H_
#define FALLOUT_GAME_LOADSAVE_H_

#include <string>

#include "game/art.h"
#include "game/message.h"
#include "plib/db/db.h"
#include "plib/gnw/rect.h"

namespace fallout {

typedef enum LoadSaveMode {
    // Special case - loading game from main menu.
    LOAD_SAVE_MODE_FROM_MAIN_MENU,

    // Normal (full-screen) save/load screen.
    LOAD_SAVE_MODE_NORMAL,

    // Quick load/save.
    LOAD_SAVE_MODE_QUICK,
} LoadSaveMode;

void InitLoadSave();
void ResetLoadSave();
int SaveGame(int mode);
int LoadGame(int mode);
bool MultiplayerRecoverySaveExists();
// Empty when the recovery checkpoint is invalid or for a different party size.
std::string MultiplayerRecoverySaveSummary();
bool SaveMultiplayerRecoveryGame();
bool LoadMultiplayerRecoveryGame();
bool SaveMultiplayerGameSlot(int slot);
// Native smoke fixture: refuse an injected ID collision without changing a
// published slot, live object forest, scripts, or event queue.
bool TestMultiplayerSaveIdentityConservation(int slot);
bool LoadMultiplayerGameSlot(int slot);
int isLoadingGame();
void KillOldMaps();
int MapDirErase(const char* path, const char* a2);
int MapDirEraseFile(const char* a1, const char* a2);

} // namespace fallout

#endif /* FALLOUT_GAME_LOADSAVE_H_ */

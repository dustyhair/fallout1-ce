#ifndef FALLOUT_GAME_PARTY_H_
#define FALLOUT_GAME_PARTY_H_

#include "game/object_types.h"
#include "plib/db/db.h"

#include <vector>

namespace fallout {

int partyMemberAdd(Object* object);
int partyMemberRemove(Object* object);
int partyMemberPrepSave();
int partyMemberUnPrepSave();
int partyMemberSave(DB_FILE* stream);
int partyMemberPrepLoad();
int partyMemberRecoverLoad();
int partyMemberLoad(DB_FILE* stream);
void partyMemberClear();
int partyMemberSyncPosition();
int partyMemberRestingHeal(int a1);
Object* partyMemberFindObjFromPid(int pid);
bool isPartyMember(Object* object);
int getPartyMemberCount();
int partyMemberPrepItemSaveAll();
// Validate before any native map-exit effect mutates actors or carried items.
int partyMemberValidateInventoriesForMapLoad(const std::vector<Object*>& owners);
// Preserve inventory scripts through the normal native map-load recovery,
// without registering the owners as AI party members.
int partyMemberPrepInventoriesForMapLoad(const std::vector<Object*>& owners);

} // namespace fallout

#endif /* FALLOUT_GAME_PARTY_H_ */

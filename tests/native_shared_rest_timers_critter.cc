// Keep native damage, death, and timer behavior. Only asset lookup and drawing
// calls are replaced so these tests can kill actors without installed game data.
#define art_exists nativeDrugProbeArtExists
#define obj_set_frame nativeDrugProbeObjFrame
#define obj_change_fid nativeDrugProbeObjFid
#define obj_toggle_flat nativeDrugProbeObjFlat
#define obj_turn_off_light nativeDrugProbeObjLight
#define tile_refresh_rect nativeDrugProbeRefresh
#include "game/critter.cc"
#undef art_exists
#undef obj_set_frame
#undef obj_change_fid
#undef obj_toggle_flat
#undef obj_turn_off_light
#undef tile_refresh_rect

namespace fallout {
bool nativeDrugProbeArtExists(int) { return true; }
int nativeDrugProbeObjFrame(Object* object, int frame, Rect* rect) { object->frame = frame; if (rect) *rect = {}; return 0; }
int nativeDrugProbeObjFid(Object* object, int fid, Rect* rect) { object->fid = fid; if (rect) *rect = {}; return 0; }
int nativeDrugProbeObjFlat(Object* object, Rect* rect) { object->flags ^= OBJECT_FLAT; if (rect) *rect = {}; return 0; }
int nativeDrugProbeObjLight(Object*, Rect* rect) { if (rect) *rect = {}; return 0; }
void nativeDrugProbeRefresh(Rect*, int) {}
}

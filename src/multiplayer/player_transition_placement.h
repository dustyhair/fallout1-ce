#ifndef FALLOUT_MULTIPLAYER_PLAYER_TRANSITION_PLACEMENT_H_
#define FALLOUT_MULTIPLAYER_PLAYER_TRANSITION_PLACEMENT_H_

#include <utility>
#include <vector>

#include "game/map_defs.h"
#include "multiplayer/types.h"

namespace fallout {
namespace multiplayer {

// Validate the complete authoritative placement roster before moving actors
// or loading a map. The expected bindings come from the active session.
inline bool playerTransitionPlacementsMatchRoster(
    const std::vector<PlayerTransitionPlacement>& placements,
    const std::vector<std::pair<PlayerId, EntityId>>& actors)
{
    if (actors.empty() || actors.size() > kMaximumTransitionPlayers
        || placements.size() != actors.size()) return false;
    for (std::size_t index = 0; index < placements.size(); index++) {
        const auto& placement = placements[index];
        if (!isValid(placement.playerId) || !isValid(placement.actorId)
            || placement.playerId != actors[index].first
            || placement.actorId != actors[index].second
            || !hexGridTileIsValid(placement.tile)
            || !elevationIsValid(placement.elevation)
            || placement.rotation < 0 || placement.rotation >= kActorRotationCount
            || (index > 0 && placements[index - 1].playerId.value >= placement.playerId.value)) {
            return false;
        }
        for (std::size_t previous = 0; previous < index; previous++) {
            const auto& prior = placements[previous];
            if (prior.actorId == placement.actorId
                || (prior.tile == placement.tile && prior.elevation == placement.elevation)) {
                return false;
            }
        }
    }
    return true;
}

} // namespace multiplayer
} // namespace fallout

#endif /* FALLOUT_MULTIPLAYER_PLAYER_TRANSITION_PLACEMENT_H_ */

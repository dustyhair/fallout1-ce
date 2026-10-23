#ifndef FALLOUT_MULTIPLAYER_INITIAL_WORLD_CLOCK_H_
#define FALLOUT_MULTIPLAYER_INITIAL_WORLD_CLOCK_H_

#include <cstdint>

namespace fallout { namespace multiplayer {

// Freeze only the initial loading interval. Later game/reconnect time is live.
class InitialWorldClock {
public:
    std::uint64_t now(std::uint64_t wall) const { return (_frozen ? _pausedAt : wall) - _offset; }
    void freeze(std::uint64_t wall) { if (!_frozen) { _pausedAt = wall; _frozen = true; } }
    void resume(std::uint64_t wall) { if (_frozen) { _offset += wall - _pausedAt; _frozen = false; } }
    void reset() { *this = {}; }
private:
    std::uint64_t _pausedAt = 0;
    std::uint64_t _offset = 0;
    bool _frozen = false;
};

} }
#endif

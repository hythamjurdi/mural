#pragma once
// Mural: the album art of the media that is playing, for WE's system textures
// "$mediaThumbnail" and "$mediaPreviousThumbnail". The media watcher sets it (any thread);
// every renderer uploads a new picture when the generation changes.
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

namespace wallpaper::media_art
{
constexpr int kSize = 512; // pictures are square RGBA, kSize x kSize

struct Store {
    std::mutex                mutex;
    std::vector<std::uint8_t> current, previous; // empty = none
    std::uint64_t             generation { 0 };
};

inline Store& store() {
    static Store s;
    return s;
}

// rgba: kSize*kSize*4 bytes, or nullptr for "no album art"
inline void Set(const std::uint8_t* rgba) {
    auto&           s = store();
    std::lock_guard lk(s.mutex);
    std::vector<std::uint8_t> next;
    if (rgba) next.assign(rgba, rgba + (size_t)kSize * kSize * 4);
    if (next == s.current) return;
    s.previous = std::move(s.current);
    s.current  = std::move(next);
    s.generation++;
}

// Copies picture `kind` (1 current, 2 previous) into dst when the generation moved on from
// *seen. Returns 1 when copied, -1 when there is no picture (dst untouched), 0 when unchanged.
inline int Take(int kind, std::uint64_t* seen, std::uint8_t* dst) {
    auto&           s = store();
    std::lock_guard lk(s.mutex);
    if (*seen == s.generation && *seen != 0) return 0;
    *seen          = s.generation == 0 ? ~0ull : s.generation;
    const auto& v  = kind == 2 ? s.previous : s.current;
    if (v.empty()) return -1;
    std::memcpy(dst, v.data(), v.size());
    return 1;
}
} // namespace wallpaper::media_art

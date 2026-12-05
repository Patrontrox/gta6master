#pragma once

// Jenkins one-at-a-time hash as the game uses it for names (lower-cased first).

#include <cstdint>
#include <string_view>

namespace gta6master {

constexpr std::uint32_t joaat(std::string_view text) noexcept {
    std::uint32_t hash = 0;
    for (char c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        hash += static_cast<std::uint8_t>(c);
        hash += hash << 10;
        hash ^= hash >> 6;
    }
    hash += hash << 3;
    hash ^= hash >> 11;
    hash += hash << 15;
    return hash;
}

static_assert(joaat("loadout") == 0x066532DDu);
static_assert(joaat("PLAYER_JASON") == 0x072B3FF4u);

} // namespace gta6master

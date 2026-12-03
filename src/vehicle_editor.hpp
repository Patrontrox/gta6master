#pragma once

// Vehicle editor: the parts a vehicle allows (install/remove) and its RGB paint tint.
// Part list layout and the tint native from Kaxus Menu / vice-runtime
// (github.com/zzeerrzz/vice-runtime, GPL-3.0). Neither is confirmed in game yet.

#include <cstdint>
#include <string>
#include <vector>

namespace vehicle_editor {

struct Part {
    std::uint32_t hash{};
    std::uint32_t slot{};
    bool installed{};
    std::string name;   // The game's text for the part, when it has one.
};

struct Snapshot {
    bool read{};             // A read has finished.
    bool has_vehicle{};
    bool installed_known{};  // The installed list matched at least one allowed part.
    std::vector<Part> parts;
};

bool available() noexcept;
bool refresh();                                   // Reads the current vehicle's parts.
bool set_part(std::uint32_t hash, bool install);  // Then reads again.
bool paint(std::uint8_t r, std::uint8_t g, std::uint8_t b);
Snapshot snapshot();

} // namespace vehicle_editor

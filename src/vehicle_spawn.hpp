#pragma once
#include "i18n.hpp"
#include "native_invoker.hpp"
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace vehicle_spawn {
bool available() noexcept;
bool seat_available() noexcept;
bool unlocked_spawn_available() noexcept;
bool unlock_current_vehicle();
bool unlock_pending() noexcept;
bool warp_nearest_available() noexcept;
bool warp_nearest_pending() noexcept;
bool warp_into_nearest_vehicle();
bool nearby_vehicle_enumeration_available() noexcept;
bool nearby_vehicles(float x, float y, float z, float radius, bool skip_current,
    std::vector<native_invoker::Entity>& result);
bool engine_condition(native_invoker::Entity vehicle, float& current, float& maximum) noexcept;
bool busy() noexcept;
std::size_t preset_count();
// Index 0 copies the occupied model; indices 1..N use the embedded catalog.
const char* preset_name(std::size_t index, i18n::Language language);
const char* preset_internal_name(std::size_t index);
std::size_t preset_category(std::size_t index) noexcept;
bool preset_matches(std::size_t index, std::string_view search);
std::size_t category_count() noexcept;
i18n::Text category_name(std::size_t category) noexcept;
bool spawn(std::size_t preset, float distance, bool tuner = false, bool remove_tracker = true, bool make_owned = true,
    bool enter_when_ready = false, bool unlock_when_ready = false);
const char* tracker_status(i18n::Language language) noexcept;
// Current vehicle helpers. Both run on the game script thread.
bool tracker_tools_available() noexcept;
bool remove_current_tracker();
bool ownership_available() noexcept;
bool make_current_vehicle_owned();

// Persistence: marks a vehicle as a mission entity so the game does not clean it up,
// then confirms it with IS_ENTITY_A_MISSION_ENTITY. Applied with ownership.
enum class PersistResult : std::uint8_t { None, Confirmed, NotConfirmed, Unavailable };
bool persistence_available() noexcept;
PersistResult last_persistence() noexcept;
bool make_current_vehicle_persistent();

// Trainer garage stored in %LOCALAPPDATA%\gta6master\garage.txt. Delivering moves the original
// vehicle if it still exists in this session, otherwise spawns the same model (owned, persistent,
// tracker removed) in front of the player.
struct GarageEntry {
    std::uint64_t model{};
    std::string name;
};
std::vector<GarageEntry> garage_entries();
bool garage_save_current(std::string name);
bool garage_remove(std::size_t index);
bool garage_deliver(std::size_t index, float distance);

// Writes %LOCALAPPDATA%\\gta6master\\parts-dump.txt with raw part data for analysis.
bool dump_parts();
bool runtime_catalog_available() noexcept;
bool runtime_catalog_refresh_pending() noexcept;
std::size_t runtime_catalog_count();
bool refresh_runtime_catalog();
[[nodiscard]] bool collect_nearby_vehicle_models_available() noexcept;
bool collect_nearby_vehicle_models();

bool cancel();
void tick(); // Script thread only.
void shutdown(); // Script thread only; submitted requests remain owned by the game.
}

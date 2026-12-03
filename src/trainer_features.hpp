#pragma once

#include "i18n.hpp"
#include "native_invoker.hpp"
#include <cstdint>
#include <filesystem>
#include <vector>

namespace trainer_features {

enum class Toggle { NoRagdoll, Invisible, LongBreath, BulletproofTyres, VehicleInvincible, Noclip, Nitro, Count };
struct alignas(16) Vector3 { float x{}, y{}, z{}, reserved{}; };

bool available(Toggle feature) noexcept;
bool enabled(Toggle feature) noexcept;
bool set_enabled(Toggle feature, bool value);
bool armour_available() noexcept;
bool refill_armour();
bool fuel_available() noexcept;
bool refill_fuel();
void set_menu_window(void* window) noexcept;
void set_noclip_speed(float speed) noexcept;
void tick(); // Game script thread only.
void restore(); // Game script thread only.

bool teleport_available() noexcept;
bool teleport_busy() noexcept;
i18n::Text begin_teleport(native_invoker::Ped ped, native_invoker::Entity entity,
    Vector3 position, float heading, bool ground);
bool cancel_teleport();
// Script thread only. Reads the part fitted to a vehicle part category via the
// engine accessor also used by the nitro feature. Returns false if unreadable.
// Script thread only. Writes raw part data of the vehicle and the part catalogue for analysis.
bool dump_vehicle_parts(native_invoker::Entity vehicle, const std::filesystem::path& path) noexcept;
bool read_vehicle_part(native_invoker::Entity vehicle, std::uint32_t category, std::uint32_t& part) noexcept;

// Script thread only. The custom items (parts) this vehicle allows, read from its appearance
// component. Layout from Kaxus Menu / vice-runtime (github.com/zzeerrzz/vice-runtime, GPL-3.0):
// allowed definitions at +0x304/+0x308 (usable +0x19, part hash +0x20, slot +0x28), installed
// hashes at +0x290 (count +0x0C, list +0x10). Returns false when the component is unreadable.
struct VehicleItem {
    std::uint32_t hash{};
    std::uint32_t slot{};
    bool installed{};
};
bool list_vehicle_items(native_invoker::Entity vehicle, std::vector<VehicleItem>& items, bool& installed_known) noexcept;

} // namespace trainer_features

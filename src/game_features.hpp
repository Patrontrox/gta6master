#pragma once

#include "i18n.hpp"
#include "saved_locations.hpp"

#include <cstdint>
#include <optional>
#include <functional>
#include <vector>

namespace game_features {

struct PlayerHealth {
    std::int32_t current;
    std::int32_t maximum;
    std::optional<float> stamina;
    std::optional<float> maximum_stamina;
};

bool queue_action(i18n::Text queued_status, std::function<i18n::Text()> action);
void report_status(i18n::Text value);
void tick();
bool shutdown();
[[nodiscard]] bool vehicle_controls_available() noexcept;
bool set_vehicle_engine(bool enabled);
bool clean_current_vehicle();
bool upright_current_vehicle();
[[nodiscard]] bool location_controls_available() noexcept;
bool save_current_location(std::string name);
bool remove_saved_location(std::string name);
bool teleport_to_location(saved_locations::Location location);
[[nodiscard]] bool stamina_modifiers_available() noexcept;
bool set_stamina_modifiers(float depletion, float recharge);
bool reset_stamina_modifiers();
[[nodiscard]] bool infinite_ammo_available() noexcept;
[[nodiscard]] bool infinite_ammo_enabled() noexcept;
bool set_infinite_ammo(bool enabled);
[[nodiscard]] bool health_available() noexcept;
void refresh_player_health();
[[nodiscard]] std::optional<PlayerHealth> player_health();
bool restore_health();
[[nodiscard]] bool vehicle_repair_available() noexcept;
bool repair_current_vehicle();
[[nodiscard]] bool ammo_refill_available() noexcept;
bool refill_current_weapon();
[[nodiscard]] bool weapon_acquisition_available() noexcept;
[[nodiscard]] bool weapon_acquisition_pending() noexcept;
bool acquire_weapon(std::uint32_t weapon);

// "Give all weapons": requests every valid weapon one at a time, waits for each to reach the
// inventory, then equips it and refills its ammo so the weapon wheel holds a full loadout.
struct LoadoutProgress {
    std::size_t processed{};
    std::size_t total{};
    std::size_t granted{};
    std::size_t skipped{};
};
[[nodiscard]] bool give_all_weapons_available() noexcept;
[[nodiscard]] bool give_all_weapons_busy() noexcept;
[[nodiscard]] LoadoutProgress give_all_weapons_progress() noexcept;
bool give_all_weapons(std::vector<std::uint32_t> weapons);
bool cancel_give_all_weapons();
[[nodiscard]] bool invincibility_available() noexcept;
[[nodiscard]] bool invincibility_enabled() noexcept;
bool toggle_invincibility();
[[nodiscard]] bool stamina_available() noexcept;
bool restore_stamina();
[[nodiscard]] bool wanted_level_available() noexcept;
bool clear_wanted_level();
bool set_wanted_level(int level);
bool set_max_wanted_level(int level);
[[nodiscard]] bool waypoint_teleport_available() noexcept;
bool teleport_to_waypoint();
[[nodiscard]] bool cash_available() noexcept;
bool set_cash(std::int64_t amount);
[[nodiscard]] i18n::Text status() noexcept;

// Automation runs on the game script thread from tick() and survives a hidden menu.
enum class Automation { AutoHeal, AutoRepair, NeverWanted, AutoClean, Count };
[[nodiscard]] bool automation_available(Automation feature) noexcept;
[[nodiscard]] bool automation_enabled(Automation feature) noexcept;
void set_automation(Automation feature, bool enabled) noexcept;

// Relative teleport and a one-step return to the position before the last trainer teleport.
bool teleport_forward(float distance);
[[nodiscard]] bool previous_position_available() noexcept;
bool teleport_to_previous_position();

} // namespace game_features

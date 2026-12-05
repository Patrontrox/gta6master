#pragma once

// Features ported from ViceMenu (github.com/0x000NULL/vicehook, MIT licence, Copyright (c) 2026
// Ethan Aldrich). Native ids and argument layouts come from VicHook's NativeDB for the same
// Scarlett 1.0.2.1 build (data/natives-1794606036.json). All calls run on the game script thread.

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace extra_features {

enum class Toggle {
    PoliceIgnore, EveryoneIgnore, UnlimitedStamina, FastRun, Freeze, SuperJump,
    ExplosiveAmmo, OneShot,
    Seatbelt, InvisibleVehicle,
    NoCops, NoTrains, NoBoats, PedsFlee, FollowPcClock,
    // From FRO Trainer (github.com/fraustiz/fro-trainer, MIT, Copyright (c) 2026 Fraustiz).
    KeepAbilityCharged, UnlimitedBreath, NoCollision,
    Handbrake, Burnout, HazardLights, Alarm, FullBeam,
    // From Z-ROX (GPL-3.0-or-later).
    NoNpcs,
    // From scripthook-vi (GPL-3.0-or-later).
    OnlyDamagedByPlayer, NoGravity, AutoWalk, KeepWeaponsWhenDead, VehicleNoGravity, InteriorLight,
    HideWeaponsWhenUnarmed,
    // From FRO Trainer 0.2 (hooks from KillianG's gta6-mod-sdk, MIT) and VIctoryTrainer's restricted controls.
    AmmoLock, JamOtherGuns, DamageBlock, AllowWeaponControls,
    // From FRO Trainer 0.3.
    FirstPerson, KeepFuelFull,
    Count
};

enum class Action {
    HealVitals, LaunchUp, BringOtherCharacter, GoToOtherCharacter, EnterNearestVehicle, StepUp, StepDown,
    SpeedBoost, Stop, VehicleJump, FixTyres, OpenDoors, CloseDoors, LockDoors, UnlockDoors, LightsOn, LightsNormal,
    Explode, FullRepair,
    HourForward, HourBack, Morning, Noon, Evening, Midnight, ClearWeatherPersist,
    ClearArea, ExplosionAhead, ClearScreenEffects, NextRadioTrack, StopCameraShake,
    PerformancePack,
    // From FRO Trainer.
    ChargeAbility, CleanPlayer, ExtinguishPlayer,
    BurstTyres, FlipUpright, BreakDoors,
    KillNearbyPeds, StopNearbyPeds, ExplodeNearbyVehicles, RepairNearbyVehicles, LaunchNearbyVehicles, StopFires,
    // From scripthook-vi.
    Suicide, DropWeapon, RemoveAllAmmo, HideWeapons, WashVehicle, RandomWeather,
    Count
};

bool available() noexcept;
bool enabled(Toggle toggle) noexcept;
void set_enabled(Toggle toggle, bool value) noexcept;
bool run(Action action);
bool give_weapon_set(int set);          // 0 basic, 1 gunslinger, 2 heavy, 3 stealth
void set_fast_run_rate(float rate) noexcept;
void set_engine_power(float multiplier) noexcept;   // 1 = normal
void set_traffic_density(float value) noexcept;     // 1 = normal
void set_ped_density(float value) noexcept;         // 1 = normal
bool set_gravity(int level);                         // 0 normal .. 3 none
bool set_rain(float level);
bool set_wind(float speed);
bool set_max_speed(float kmh);                       // 0 = no limit
bool set_accuracy(int percent);
bool set_opacity(int alpha);                         // 255 = normal
bool set_steer_bias(float bias);                     // -1 .. 1
bool teleport_loading_area(float x, float y, float z);   // The game's own teleport: streams the area in first.

// Loadout search (FRO Trainer): gives each story weapon collection in turn, five seconds apart, and compares the
// weapons the player then has. It replaces the player's weapons. `wanted` 0: keeps the largest loadout that gave a
// new weapon; otherwise stops at the first collection that gives that weapon.
bool start_collection_search(std::uint32_t wanted);
// The same search for the listed weapons the player lacks (those "Give all weapons" could not give): the loadout
// with most of them is put on, then the whole list is given again so the other weapons come back.
bool start_missing_weapons_search(std::vector<std::uint32_t> weapons);
void stop_collection_search() noexcept;
bool collection_search_running() noexcept;
std::string collection_search_result();   // The last result, readable; empty before any.

struct Readout {
    float x{}, y{}, z{};
    float speed_kmh{};
};
std::optional<Readout> readout() noexcept;           // Updated by tick().

void tick();      // Game script thread only.
void restore();   // Game script thread only.

} // namespace extra_features

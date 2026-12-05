#include "extra_features.hpp"

#include "character_features.hpp"
#include "combat_hooks.hpp"

#include "game_features.hpp"
#include "logger.hpp"
#include "native_invoker.hpp"
#include "trainer_features.hpp"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace extra_features {
namespace {

using native_invoker::Entity;
using native_invoker::Ped;
using native_invoker::invoke;
using native_invoker::find_handler;
using trainer_features::Vector3;
using i18n::Text;

// Native ids (VicHook NativeDB, Scarlett 1.0.2.1).
constexpr std::uint64_t kGetPlayerPed = 0x2DFE46C8D8A0DAA1;
constexpr std::uint64_t kGetPlayerIndex = 0x26A8372BB81C7A4F;
constexpr std::uint64_t kDoesEntityExist = 0xD1F0E9882BD42914;
constexpr std::uint64_t kGetVehiclePedIsUsing = 0xE5D157829F6B52FE;
constexpr std::uint64_t kGetEntityCoords = 0x6C660BB25792A0F9;
constexpr std::uint64_t kGetEntitySpeed = 0x5ACC207E04945AEF;
constexpr std::uint64_t kGetEntityForwardVector = 0xA44F6468DBED263F;
constexpr std::uint64_t kGetOffsetInWorldCoords = 0x4F1ED7B7E7660CD7;
constexpr std::uint64_t kSetEntityCoords = 0xF9F5FD94F97BC258;
constexpr std::uint64_t kSetEntityVelocity = 0x91692E90E3664484;
constexpr std::uint64_t kHasPedGotWeaponX = 0x770BD74372134FD0;
constexpr std::uint64_t kSetFirstPersonView = 0xF800DCFF50A3EC2B;   // (BOOL): the game's view mode, as with the phone up
constexpr std::uint64_t kSetVehicleFuel = 0x27AF2B2CB362AC7B;
constexpr std::uint64_t kEnableControlAction = 0xA29B3EAACAEDDFDA;
constexpr std::uint64_t kSetEntityVisible = 0x37B27ED0E86B4B03;
constexpr std::uint64_t kFreezeEntityPosition = 0x294E68AB82610485;
constexpr std::uint64_t kSetEntityHealth = 0x742054EA53D89812;
constexpr std::uint64_t kOnlyDamagedByPlayer = 0xCF6A2BCFB8CA6797;
constexpr std::uint64_t kSetPedGravity = 0x495269F5600BB849;
constexpr std::uint64_t kSetPedAccuracy = 0xE2B62149851047A3;
constexpr std::uint64_t kSimulateInputGait = 0xBDD3BCAA05F3F9C3;
constexpr std::uint64_t kDropWeapon = 0x1AFD2C98310B39A2;
constexpr std::uint64_t kRemoveAllAmmo = 0x14344DEBE47C3F21;
constexpr std::uint64_t kHidePedWeapons = 0x21C39C1303337791;
constexpr std::uint64_t kGetCurrentPedWeapon = 0x465FE2ABC5781BB4;   // (ped, u32* out, int, bool) -> bool
constexpr std::uint32_t kWeaponUnarmed = 0xA2719263;
constexpr std::uint64_t kDropsWeaponsWhenDead = 0xE2E62E57B89518D3;
constexpr std::uint64_t kSetDirtLevel = 0x116EA2F58A73CB9F;
constexpr std::uint64_t kSetVehicleGravity = 0x588ADBCC60B33179;
constexpr std::uint64_t kSetInteriorLight = 0x0A0EB658A09199B2;
constexpr std::uint64_t kSetSteerBias = 0x1611B03C7B2551EE;
constexpr std::uint64_t kStartPlayerTeleport = 0xA12259A42077DD3A;
constexpr std::uint64_t kRandomWeather = 0x1354C38D91A58041;
constexpr std::uint64_t kSetEntityAlpha = 0xE2618458F20896D4;
constexpr std::uint64_t kResetEntityAlpha = 0xB88626548BB4610B;
constexpr std::uint64_t kPlayerIndex = 0x26A8372BB81C7A4F;
constexpr std::uint64_t kGetHeading = 0x91D0AAF83DCF226A;
constexpr std::uint64_t kGetEntityMaxHealth = 0x92E8F3C3EA28A89F;
constexpr std::uint64_t kIsEntityAPed = 0xD225B15A307E896E;
constexpr std::uint64_t kGetVitalMax = 0x9B2B5774602469A3;
constexpr std::uint64_t kSetVital = 0xC3357AF4A6E5DEC9;
constexpr std::uint64_t kRestoreStamina = 0x76405DE098A97F2F;
constexpr std::uint64_t kSecondaryPlayerPed = 0xDA47D31E9BE29968;
constexpr std::uint64_t kSetPoliceIgnore = 0x3CDC5451252F7504;
constexpr std::uint64_t kSetEveryoneIgnore = 0x76DA47ADCB9CF589;
constexpr std::uint64_t kSetMoveRateOverride = 0x5AF5C62EF7A407F0;
constexpr std::uint64_t kIsPedJumping = 0xFF5F4068312543A6;
constexpr std::uint64_t kIsPedShooting = 0x32F80E5ECB9E97D7;
constexpr std::uint64_t kFreeAimingAt = 0xF47CF152597E83EE;
constexpr std::uint64_t kAddExplosion = 0x6256DACF8290A709;
constexpr std::uint64_t kGiveWeaponCollection = 0x338DA2FB7665FB50;
constexpr std::uint64_t kKnockOffVehicle = 0xE4B883B7859ACA96;
constexpr std::uint64_t kGetClosestVehicle = 0xC9BAE7E4AD0BA2FC;
constexpr std::uint64_t kSetPedIntoVehicle = 0x61E3F9C208A4F29D;
constexpr std::uint64_t kSetForwardSpeed = 0x60ED09180606D50B;
constexpr std::uint64_t kSetTyreFixed = 0xE96DF8FD94B93678;
constexpr std::uint64_t kSetDoorOpen = 0x5B98DBEDAAF31C6D;
constexpr std::uint64_t kSetDoorsShut = 0xA4EE0DA55B00329B;
constexpr std::uint64_t kSetDoorsLocked = 0xF8A2AA2669087595;
constexpr std::uint64_t kSetLights = 0x6AD351829D60F5F1;
constexpr std::uint64_t kExplodeVehicle = 0x13A896288A231261;
constexpr std::uint64_t kSetVehicleFixed = 0x562E51A9867EED7D;
constexpr std::uint64_t kSetEngineHealth = 0x74B9AB107423A466;
constexpr std::uint64_t kSetBodyHealth = 0x0D73985FAA33551B;
constexpr std::uint64_t kSetPetrolTankHealth = 0x1C4136B3954D6E71;
constexpr std::uint64_t kCheatPowerIncrease = 0xAD41E5E73182066B;
constexpr std::uint64_t kGetClockHours = 0x3D4E6E6637D30DF7;
constexpr std::uint64_t kGetClockMinutes = 0x47DC2440B1E9DDCE;
constexpr std::uint64_t kSetClockTime = 0x04D21127C5AD3A60;
constexpr std::uint64_t kClearWeatherPersist = 0xECE1B51627A201A3;
constexpr std::uint64_t kSetRain = 0xD97CF029E6C203FA;
constexpr std::uint64_t kSetWindSpeed = 0x23FB56602FF3D27D;
constexpr std::uint64_t kSetGravityLevel = 0x469B4D7149A5CD26;
constexpr std::uint64_t kClearArea = 0x15882A4EC477D569;
constexpr std::uint64_t kClearTimecycleModifier = 0x29CB6E04F1C0B50D;
constexpr std::uint64_t kSkipRadioForward = 0x71D163DA92244226;
constexpr std::uint64_t kStopCamShaking = 0x6F049A061F21BC2D;
constexpr std::uint64_t kVehicleDensity = 0x03D84ECC9F9C8B14;
constexpr std::uint64_t kRandomVehicleDensity = 0x6F1E15F3E06E2BBB;
constexpr std::uint64_t kParkedVehicleDensity = 0xC729E2B501205689;
constexpr std::uint64_t kPedDensity = 0x20E10293D13ADD21;
constexpr std::uint64_t kScenarioPedDensity = 0x5E3FC76785AA9EBC;
constexpr std::uint64_t kCreateRandomCops = 0xFDB2AC92EFD1974D;
constexpr std::uint64_t kRandomTrains = 0x817D5675EEA93911;
constexpr std::uint64_t kRandomBoats = 0xB1C924780BB2BB92;
constexpr std::uint64_t kAllPedsFleeThisFrame = 0xD0E214F52A3E6759;
constexpr std::uint64_t kModAdd = 0xF8D9720AB9633C40;
// Natives used by the features from FRO Trainer (same NativeDB; FRO checked them in game on this build).
constexpr std::uint64_t kGetClosestPed = 0x58807E9B3CC54789;
constexpr std::uint64_t kIsPedAPlayer = 0x73934974EDACB3CB;
constexpr std::uint64_t kClearPedTasksImmediately = 0x834CDF67555CB075;
constexpr std::uint64_t kStopFireInRange = 0x42BDE8F724C70DB8;
constexpr std::uint64_t kStopEntityFire = 0x3BF3E1677C6F8AE2;
constexpr std::uint64_t kClearPedBloodDamage = 0x5A5BA7E8701DD98A;
constexpr std::uint64_t kClearPedWetness = 0x255BC181638DF889;
constexpr std::uint64_t kSetPedSweat = 0xA69C82E0D84FBFA0;
constexpr std::uint64_t kChargeSpecialAbility = 0x8C63A2329E25363C;
constexpr std::uint64_t kSetMaxTimeUnderwater = 0xD7261ADD945BD73A;
constexpr std::uint64_t kSetMaxTimeInWater = 0xF99DEEC2BC37AE96;
constexpr std::uint64_t kSetEntityCollision = 0xF6BAC47309907DF6;
constexpr std::uint64_t kSetTyreBurst = 0x7EBEF0D1E7E88C8D;
constexpr std::uint64_t kSetOnGroundProperly = 0xFE1F80AD8D9CCCDA;
constexpr std::uint64_t kSetDoorBroken = 0x5E39287F699930DF;
constexpr std::uint64_t kSetHandbrake = 0x3B1668EF6E41AE51;
constexpr std::uint64_t kSetBurnout = 0x59D3075D3CDA5945;
constexpr std::uint64_t kSetIndicatorLights = 0x1561A233A564614A;
constexpr std::uint64_t kSetAlarm = 0xAF1B44ADE11A2AB3;
constexpr std::uint64_t kSetFullBeam = 0x9408EC238C9C66B2;
constexpr std::uint64_t kSetVehicleMaxSpeed = 0xD264EE6C33562751;

// Performance pack. Categories are joaat(slot name); parts are the upgrade words that
// Save Garage documents for every vehicle class. Nitro (boost) is the part the trainer already installs.
struct PerformancePart {
    std::uint32_t category;
    std::uint32_t part;
    const char* name;
};
constexpr PerformancePart kPerformance[]{
    {0xDA2AA669, 0x03B0DBD7, "turbo (induction)"},
    {0x03BC4FB4, 0x20D4DD0A, "transmission"},
    {0xCF237743, 0x587B20F4, "nitrous (boost)"},
};

constexpr const char* kWeaponSets[]{"loadout_cheat_basic_weapons", "loadout_cheat_gunslinger_weapons",
    "loadout_cheat_heavy_weapons", "loadout_cheat_stealth_weapons"};

std::uint32_t joaat(const char* text) noexcept {
    std::uint32_t hash = 0;
    for (; *text; ++text) {
        hash += static_cast<std::uint8_t>(std::tolower(static_cast<unsigned char>(*text)));
        hash += hash << 10;
        hash ^= hash >> 6;
    }
    hash += hash << 3;
    hash ^= hash >> 11;
    hash += hash << 15;
    return hash;
}

constexpr auto kToggleCount = static_cast<std::size_t>(Toggle::Count);
std::atomic<bool> g_wanted[kToggleCount]{};
bool g_applied[kToggleCount]{};   // Script thread only: what tick() last applied.
std::atomic<float> g_run_rate{1.5f};
std::atomic<float> g_power{1.0f};
std::atomic<float> g_traffic{1.0f};
std::atomic<float> g_peds{1.0f};
float g_applied_power{1.0f};
bool g_jump_boosted{};
ULONGLONG g_next_slow{};
Entity g_last_vehicle{};

std::mutex g_readout_mutex;
std::optional<Readout> g_readout;

struct PackCheck {
    Entity vehicle;
    ULONGLONG at;
};
std::optional<PackCheck> g_pack_check;

struct NamedHash {
    std::uint32_t hash;
    const char* name;
};
struct CatalogWeapon {
    std::uint32_t hash;
    const char* name;
    int category;
};
constexpr CatalogWeapon kCatalog[]{
#include "weapon_catalog.inc"
};
constexpr NamedHash kCollections[]{
#include "weapon_collections.inc"
};
constexpr std::uint32_t kLoadoutType = 0x066532DDu;
constexpr std::uint32_t kUnarmedHash = 0xA2719263u;

struct CollectionSearch {
    bool active = false;
    std::uint32_t wanted = 0;
    int index = -1;
    int best = -1;
    int best_count = 0;
    ULONGLONG next = 0;
    std::vector<bool> before;
    std::vector<bool> missing;            // "Missing weapons" mode: the listed weapons the player lacked at the start.
    std::vector<std::uint32_t> restore;   // Given again at the end, so the player gets their other weapons back.
};
CollectionSearch g_search;
std::atomic<bool> g_search_requested{false}, g_search_stop{false};
std::atomic<std::uint32_t> g_search_wanted{0};
std::mutex g_search_mutex;
std::string g_search_result;
std::vector<std::uint32_t> g_missing_list;   // Under g_search_mutex; set with the request.

void set_search_result(std::string text) {
    gta6master_log::write("Loadout search: " + text);
    std::lock_guard lock(g_search_mutex);
    g_search_result = std::move(text);
}

const char* catalog_name(std::uint32_t hash) {
    for (const auto& w : kCatalog) if (w.hash == hash) return w.name;
    return "that weapon";
}

std::vector<bool> carried(Ped ped) {
    std::vector<bool> got(std::size(kCatalog));
    for (std::size_t i = 0; i < std::size(kCatalog); ++i)
        got[i] = kCatalog[i].hash != kUnarmedHash &&
            invoke<bool>(kHasPedGotWeaponX, ped, kCatalog[i].hash, std::int32_t{0}, false);
    return got;
}

void step_collection_search(Ped ped) {
    if (g_search_stop.exchange(false) && g_search.active) {
        g_search = {};
        set_search_result("stopped.");
    }
    if (g_search_requested.exchange(false) && !g_search.active) {
        g_search = {};
        g_search.active = true;
        g_search.wanted = g_search_wanted.load();
        g_search.next = GetTickCount64();
        {
            std::lock_guard lock(g_search_mutex);
            g_search.restore = std::move(g_missing_list);
            g_missing_list.clear();
        }
        int lacking = 0;
        if (!g_search.restore.empty()) {
            const auto have = carried(ped);
            g_search.missing.assign(std::size(kCatalog), false);
            for (std::size_t i = 0; i < std::size(kCatalog); ++i)
                for (const auto hash : g_search.restore)
                    if (hash == kCatalog[i].hash && !have[i]) {
                        g_search.missing[i] = true;
                        ++lacking;
                    }
            if (!lacking) {
                set_search_result("you already have every listed weapon.");
                g_search = {};
                return;
            }
        }
        set_search_result(lacking ? "looking for the " + std::to_string(lacking) + " missing weapons in the story loadouts..." :
            g_search.wanted ? std::string("looking for ") + catalog_name(g_search.wanted) + "..." : "trying every loadout...");
    }
    if (!g_search.active || GetTickCount64() < g_search.next) return;
    const int total = static_cast<int>(std::size(kCollections));
    const auto now = carried(ped);
    int count = 0;
    bool gained = false;
    for (std::size_t i = 0; i < now.size(); ++i) {
        count += now[i];
        if (now[i] && (g_search.before.empty() || !g_search.before[i])) gained = true;
    }
    if (g_search.index >= 0 && g_search.index < total) {
        const auto& col = kCollections[g_search.index];
        gta6master_log::write(std::string("Loadout search: ") + col.name + ": " + std::to_string(count) + " weapons" +
            (gained ? ", new ones." : "."));
        if (g_search.wanted) {
            for (std::size_t i = 0; i < now.size(); ++i)
                if (now[i] && kCatalog[i].hash == g_search.wanted) {
                    set_search_result(std::string(catalog_name(g_search.wanted)) + " found in the loadout \"" + col.name + "\".");
                    g_search = {};
                    return;
                }
        }
        if (!g_search.missing.empty()) {
            int score = 0;
            for (std::size_t i = 0; i < now.size(); ++i) score += now[i] && g_search.missing[i];
            if (score > g_search.best_count) {
                g_search.best_count = score;
                g_search.best = g_search.index;
            }
        } else if (gained && count > g_search.best_count) {
            g_search.best_count = count;
            g_search.best = g_search.index;
        }
    }
    const int last = g_search.index;
    if (++g_search.index < total) {
        g_search.before = now;
        invoke<void>(kGiveWeaponCollection, ped, kCollections[g_search.index].hash, kLoadoutType);
        g_search.next = GetTickCount64() + 5000;
        return;
    }
    if (!g_search.missing.empty()) {
        std::string result;
        if (g_search.best >= 0) {
            const auto& col = kCollections[g_search.best];
            if (g_search.best != last) invoke<void>(kGiveWeaponCollection, ped, col.hash, kLoadoutType);
            result = "the loadout \"" + std::string(col.name) + "\" gives " + std::to_string(g_search.best_count) +
                " of the missing weapons; giving back the others.";
        } else {
            result = "no story loadout gives the missing weapons; giving back your weapons.";
        }
        set_search_result(result);
        auto restore = std::move(g_search.restore);
        g_search = {};
        game_features::give_all_weapons(std::move(restore));
        return;
    }
    std::string result = g_search.wanted ? std::string(catalog_name(g_search.wanted)) + " not found. " : std::string();
    if (g_search.best >= 0) {
        const auto& col = kCollections[g_search.best];
        if (g_search.best != last) invoke<void>(kGiveWeaponCollection, ped, col.hash, kLoadoutType);
        result += std::string("Largest loadout with new weapons: \"") + col.name + "\" (" + std::to_string(g_search.best_count) +
            " weapons), now on.";
    } else {
        result += "No loadout gave a weapon you did not have.";
    }
    set_search_result(result);
    g_search = {};
}

bool on(Toggle toggle) noexcept { return g_wanted[static_cast<std::size_t>(toggle)].load(std::memory_order_acquire); }

Ped player() { return invoke<Ped>(kGetPlayerPed, std::int32_t{0}); }
Entity vehicle_of(Ped ped) { return invoke<Entity>(kGetVehiclePedIsUsing, ped, false); }
Entity mover(Ped ped) {
    const auto vehicle = vehicle_of(ped);
    return vehicle.IsValid() ? vehicle : ped;
}
void place(Entity entity, Vector3 position) {
    invoke<void>(kSetEntityCoords, entity, position, false, false, false, false, -1.0f);
}
Vector3 offset(Entity entity, float x, float y, float z) {
    return invoke<Vector3>(kGetOffsetInWorldCoords, entity, Vector3{x, y, z});
}
void launch(Entity entity, float forward, float up) {
    const auto direction = invoke<Vector3>(kGetEntityForwardVector, entity);
    invoke<void>(kSetEntityVelocity, entity, Vector3{direction.x * forward, direction.y * forward, up});
}
void full_repair(Entity vehicle) {
    invoke<void>(kSetVehicleFixed, vehicle);
    invoke<void>(kSetEngineHealth, vehicle, 1000.0f);
    invoke<void>(kSetBodyHealth, vehicle, 1000.0f);
    invoke<void>(kSetPetrolTankHealth, vehicle, 1000.0f);
    invoke<void>(kSetDirtLevel, vehicle, 0.0f);
}

// Undo a held toggle once when it is switched off.
void release(Toggle toggle, Ped ped) {
    const auto vehicle = vehicle_of(ped);
    switch (toggle) {
    case Toggle::PoliceIgnore: invoke<void>(kSetPoliceIgnore, ped, false); break;
    case Toggle::AmmoLock: combat_hooks::set_ammo_lock(false); break;
    case Toggle::FirstPerson: invoke<void>(kSetFirstPersonView, false); break;
    case Toggle::JamOtherGuns: combat_hooks::set_jam_others(false); break;
    case Toggle::DamageBlock: combat_hooks::set_damage_block(false); break;
    case Toggle::EveryoneIgnore: invoke<void>(kSetEveryoneIgnore, ped, false); break;
    case Toggle::FastRun: invoke<void>(kSetMoveRateOverride, ped, 1.0f); break;
    case Toggle::Freeze: invoke<void>(kFreezeEntityPosition, ped, false); break;
    case Toggle::Seatbelt: invoke<void>(kKnockOffVehicle, ped, std::int32_t{0}); break;
    case Toggle::InvisibleVehicle:
        if (vehicle.IsValid()) invoke<void>(kSetEntityVisible, vehicle, true);
        if (g_last_vehicle.IsValid() && invoke<bool>(kDoesEntityExist, g_last_vehicle))
            invoke<void>(kSetEntityVisible, g_last_vehicle, true);
        break;
    case Toggle::NoCops: invoke<void>(kCreateRandomCops, true); break;
    case Toggle::NoTrains: invoke<void>(kRandomTrains, true); break;
    case Toggle::NoBoats: invoke<void>(kRandomBoats, true); break;
    case Toggle::UnlimitedBreath:
        // The stock limits cannot be read; FRO restores the same assumed 30 s.
        invoke<void>(kSetMaxTimeUnderwater, ped, 30.0f);
        invoke<void>(kSetMaxTimeInWater, ped, 30.0f);
        break;
    case Toggle::NoCollision: invoke<void>(kSetEntityCollision, ped, true, false, false); break;
    case Toggle::Handbrake: if (vehicle.IsValid()) invoke<void>(kSetHandbrake, vehicle, false); break;
    case Toggle::Burnout: if (vehicle.IsValid()) invoke<void>(kSetBurnout, vehicle, false); break;
    case Toggle::HazardLights:
        if (vehicle.IsValid()) {
            invoke<void>(kSetIndicatorLights, vehicle, false, false);
            invoke<void>(kSetIndicatorLights, vehicle, true, false);
        }
        break;
    case Toggle::Alarm: if (vehicle.IsValid()) invoke<void>(kSetAlarm, vehicle, false); break;
    case Toggle::OnlyDamagedByPlayer: invoke<void>(kOnlyDamagedByPlayer, ped, false); break;
    case Toggle::HideWeaponsWhenUnarmed: invoke<void>(kHidePedWeapons, ped, std::int32_t{2}, false); break;
    case Toggle::NoGravity: invoke<void>(kSetPedGravity, ped, true); break;
    case Toggle::KeepWeaponsWhenDead: invoke<void>(kDropsWeaponsWhenDead, ped, std::int32_t{0}, true); break;
    case Toggle::VehicleNoGravity: if (vehicle.IsValid()) invoke<void>(kSetVehicleGravity, vehicle, true); break;
    case Toggle::InteriorLight: if (vehicle.IsValid()) invoke<void>(kSetInteriorLight, vehicle, false); break;
    case Toggle::FullBeam: if (vehicle.IsValid()) invoke<void>(kSetFullBeam, vehicle, false); break;
    default: break;
    }
}

// Ped guard (FRO Trainer 0.3.3, MIT): SET_ENTITY_HEALTH uses a ped component without checking it exists, and
// faults while holding a game lock when a ped has none, which freezes the game. The game's own component lookup is
// asked first. Build 1794606036; both functions checked byte for byte.
constexpr std::uint32_t kEntityResolveRva = 0x004372D0;
constexpr std::uint8_t kEntityResolveBytes[]{0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC,
    0x38, 0x48, 0x83, 0x39, 0x00, 0x0F, 0x84};
constexpr std::uint32_t kHealthLookupRva = 0x04E59150;
constexpr std::uint8_t kHealthLookupBytes[]{
    0x89, 0xC8, 0x25, 0x00, 0x00, 0x3E, 0x00, 0x3D, 0x00, 0x00, 0x06, 0x00, 0x75, 0x3A, 0x81, 0xE1, 0xFF, 0xFF, 0x01,
    0x00, 0x0F, 0xAF, 0x0D, 0x61, 0x5D, 0xD6, 0x05, 0x48, 0x8B, 0x05, 0x66, 0x5D, 0xD6, 0x05, 0x83, 0xC1, 0x12, 0x0F,
    0xB7, 0x04, 0x48, 0x48, 0x3D, 0xFF, 0xFF, 0x00, 0x00, 0x74, 0x17, 0x48, 0x8B, 0x0D, 0x60, 0x5D, 0xD6, 0x05, 0x48,
    0x0F, 0xAF, 0x81, 0x28, 0x01, 0x00, 0x00, 0x48, 0x03, 0x81, 0x20, 0x01, 0x00, 0x00, 0xC3, 0x31, 0xC0, 0xC3};
constexpr std::uint32_t kHealthUseRva = 0x04BEFB12;
constexpr std::uint8_t kHealthUseBytes[]{0x89, 0xE9, 0xE8, 0x37, 0x96, 0x26, 0x00, 0xF6, 0x40, 0x2B, 0x02};

using ResolveFn = void* (*)(const std::uint64_t* ref);
using LookupFn = std::uintptr_t (*)(std::uint32_t id);

bool guard_bytes(std::uintptr_t at, const std::uint8_t* want, std::size_t n) {
    __try {
        return std::memcmp(reinterpret_cast<const void*>(at), want, n) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// 1 has the component, 0 has none (SET_ENTITY_HEALTH would freeze the game), -1 unknown.
int guard_has(ResolveFn resolve, LookupFn lookup, const std::uint64_t* ref) {
    __try {
        const auto p = reinterpret_cast<std::uintptr_t>(resolve(ref));
        if (p < 0x10000 || p >= 0x7FFFFFFF0000ull || (p & 7) != 0) return -1;
        if (*reinterpret_cast<const std::uint8_t*>(p + 0x30) != 3) return -1;   // Not a ped.
        return lookup(*reinterpret_cast<const std::uint32_t*>(p + 0x9C)) != 0 ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

// Whether SET_ENTITY_HEALTH is safe on this ped. When the check can't be made (other build), it isn't called.
bool health_safe(Entity ped) {
    static ResolveFn resolve = nullptr;
    static LookupFn lookup = nullptr;
    static bool checked = false;
    if (!checked) {
        checked = true;
        const auto base = native_invoker::game_image_base();
        if (base && guard_bytes(base + kEntityResolveRva, kEntityResolveBytes, sizeof(kEntityResolveBytes)) &&
            guard_bytes(base + kHealthLookupRva, kHealthLookupBytes, sizeof(kHealthLookupBytes)) &&
            guard_bytes(base + kHealthUseRva, kHealthUseBytes, sizeof(kHealthUseBytes))) {
            resolve = reinterpret_cast<ResolveFn>(base + kEntityResolveRva);
            lookup = reinterpret_cast<LookupFn>(base + kHealthLookupRva);
        }
        gta6master_log::write(std::string("Ped guard: ") + (lookup ? "on." : "off (game code differs); kills are skipped."));
    }
    if (!lookup || !ped.IsValid()) return false;
    alignas(16) const std::uint64_t ref[2]{ped.Low, ped.High};
    return guard_has(resolve, lookup, ref) == 1;
}

void aimed_shots(Ped ped) {
    if (!invoke<bool>(kIsPedShooting, ped)) return;
    alignas(16) Entity target{};
    const auto index = invoke<std::int32_t>(kGetPlayerIndex);
    if (!invoke<bool>(kFreeAimingAt, index, reinterpret_cast<std::uint64_t>(&target)) || !target.IsValid()) return;
    if (on(Toggle::OneShot) && invoke<bool>(kIsEntityAPed, target) && health_safe(target))
        invoke<void>(kSetEntityHealth, target, std::int32_t{0}, ped, false, false);
    if (on(Toggle::ExplosiveAmmo))
        invoke<void>(kAddExplosion, invoke<Vector3>(kGetEntityCoords, target, false), std::int32_t{2}, 1.0f, true, false, 0.5f);
}

void check_performance_pack() {
    if (!g_pack_check || GetTickCount64() < g_pack_check->at) return;
    const auto vehicle = g_pack_check->vehicle;
    g_pack_check.reset();
    if (!invoke<bool>(kDoesEntityExist, vehicle)) return;
    int installed = 0;
    for (const auto& item : kPerformance) {
        std::uint32_t part{};
        const bool ok = trainer_features::read_vehicle_part(vehicle, item.category, part) && part == item.part;
        installed += ok;
        gta6master_log::write(std::string("Performance pack: ") + item.name + (ok ? " installed." : " not confirmed."));
    }
    game_features::report_status(installed == static_cast<int>(std::size(kPerformance))
        ? Text::PerformanceInstalled : installed ? Text::PerformancePartial : Text::PerformanceFailed);
}

// Entities around the player. The pool-walking natives (GET_PED_NEARBY_*) take an array whose layout
// for 16-byte GUIDs is not documented, so this samples the documented "closest" natives on a grid and
// keeps the distinct results. Up to 25 entities within about 30 m per press.
constexpr int kGridHalf = 2;
constexpr float kGridStep = 12.0f;
constexpr float kGridRadius = 9.0f;

template<typename Add>
void sample_grid(Vector3 centre, Add add) {
    for (int gx = -kGridHalf; gx <= kGridHalf; ++gx)
        for (int gy = -kGridHalf; gy <= kGridHalf; ++gy)
            add(Vector3{centre.x + gx * kGridStep, centre.y + gy * kGridStep, centre.z});
}

void add_unique(std::vector<Entity>& list, Entity entity) {
    if (!entity.IsValid()) return;
    for (const auto& known : list) if (known == entity) return;
    list.push_back(entity);
}

// The game's own entity pools (scripthook-vi, GPL-3.0-or-later): every live ped or vehicle, not just
// those a nearest-entity query happens to return. Scarlett build ts 0x6AF783D4.
constexpr std::uintptr_t kPoolPeds = 0x0ABB6918, kPoolVehicles = 0x0ABBE8C8;
constexpr std::uintptr_t kEntityToHandle = 0x002A6520;
constexpr std::uint8_t kEntityToHandleBytes[]{0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xEC, 0x38, 0xC5, 0xF8,
    0x57, 0xC0, 0x48, 0x89, 0xD6};
constexpr float kNearbyRadius = 60.0f;
constexpr std::size_t kPoolMax = 2048;

struct PoolWalk {
    std::uint64_t handles[kPoolMax][2];
    std::size_t count;
};

bool pool_code_ok() noexcept {
    static int cached = -1;
    if (cached < 0) {
        const auto base = native_invoker::game_image_base();
        MEMORY_BASIC_INFORMATION info{};
        cached = base && VirtualQuery(reinterpret_cast<void*>(base + kEntityToHandle), &info, sizeof(info)) &&
            info.State == MEM_COMMIT &&
            std::memcmp(reinterpret_cast<void*>(base + kEntityToHandle), kEntityToHandleBytes,
                sizeof(kEntityToHandleBytes)) == 0 ? 1 : 0;
    }
    return cached == 1;
}

// No C++ objects here: SEH only.
bool walk_pool(std::uintptr_t global, PoolWalk* out) noexcept {
    out->count = 0;
    const auto base = native_invoker::game_image_base();
    __try {
        const auto pool = *reinterpret_cast<const std::uintptr_t*>(base + global);
        if (!pool) return false;
        const auto items = *reinterpret_cast<const std::uint64_t*>(pool + 0x0);
        const auto stride = *reinterpret_cast<const std::uint32_t*>(pool + 0x8);
        const auto capacity = *reinterpret_cast<const std::uint32_t*>(pool + 0xC);
        const auto info = *reinterpret_cast<const std::uintptr_t*>(pool + 0x28);
        const auto need = *reinterpret_cast<const std::uint32_t*>(pool + 0x30);
        if (!items || !stride || !info) return false;
        const auto to_handle = reinterpret_cast<void (*)(std::uintptr_t, std::uint64_t*, int)>(base + kEntityToHandle);
        for (std::uint32_t i = 0; i < capacity && i < 0x1FFFF && out->count < kPoolMax; ++i) {
            if (need & ~*reinterpret_cast<const std::uint32_t*>(info + 4ull * i)) continue;
            auto* handle = out->handles[out->count];
            handle[0] = handle[1] = 0;
            to_handle(static_cast<std::uintptr_t>(items + std::uint64_t{stride} * i), handle, 2);
            if (handle[0] || handle[1]) ++out->count;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool pool_entities(std::uintptr_t global, Ped ped, std::vector<Entity>& found) {
    if (!pool_code_ok()) return false;
    static PoolWalk walk;   // Script thread only.
    if (!walk_pool(global, &walk)) return false;
    const auto centre = invoke<Vector3>(kGetEntityCoords, ped, false);
    for (std::size_t i = 0; i < walk.count; ++i) {
        const Entity entity{walk.handles[i][0], walk.handles[i][1]};
        if (!invoke<bool>(kDoesEntityExist, entity)) continue;
        const auto at = invoke<Vector3>(kGetEntityCoords, entity, false);
        const float dx = at.x - centre.x, dy = at.y - centre.y, dz = at.z - centre.z;
        if (dx * dx + dy * dy + dz * dz <= kNearbyRadius * kNearbyRadius) add_unique(found, entity);
    }
    return true;
}

std::vector<Entity> nearby_vehicles(Ped ped, bool include_own) {
    std::vector<Entity> found;
    if (pool_entities(kPoolVehicles, ped, found)) {
        const auto own = vehicle_of(ped);
        if (!include_own) std::erase(found, own);
        return found;
    }
    const auto own = vehicle_of(ped);
    sample_grid(invoke<Vector3>(kGetEntityCoords, ped, false), [&](Vector3 point) {
        const auto vehicle = invoke<Entity>(kGetClosestVehicle, point, kGridRadius, std::uint32_t{0}, std::int32_t{70});
        if (!vehicle.IsValid() || (!include_own && vehicle == own) || !invoke<bool>(kDoesEntityExist, vehicle)) return;
        add_unique(found, vehicle);
    });
    return found;
}

std::vector<Entity> nearby_peds(Ped ped) {
    std::vector<Entity> found;
    const auto other = invoke<Ped>(kSecondaryPlayerPed);
    // The player's own character, hidden while the trainer has them play as someone else, is never touched.
    Entity kept{};
    character_features::kept_original(kept.Low, kept.High);
    if (pool_entities(kPoolPeds, ped, found)) {
        std::erase_if(found, [&](const Entity& e) {
            return e == ped || e == other || (kept.IsValid() && e == kept) || invoke<bool>(kIsPedAPlayer, e);
        });
        return found;
    }
    sample_grid(invoke<Vector3>(kGetEntityCoords, ped, false), [&](Vector3 point) {
        alignas(16) Entity out{};
        if (!invoke<bool>(kGetClosestPed, point, kGridRadius, true, true, reinterpret_cast<std::uint64_t>(&out),
                false, false, false, std::int32_t{-1}))
            return;
        if (!out.IsValid() || out == ped || out == other || (kept.IsValid() && out == kept) ||
            !invoke<bool>(kDoesEntityExist, out) ||
            invoke<bool>(kIsPedAPlayer, out))
            return;
        add_unique(found, out);
    });
    return found;
}

Text report_nearby(const char* what, std::size_t count) {
    gta6master_log::write(std::string("Nearby ") + what + ": " + std::to_string(count) + " affected.");
    return count ? Text::ExtraDone : Text::NothingNearby;
}

Text perform(Action action) {
    const auto ped = player();
    if (!ped.IsValid() || !invoke<bool>(kDoesEntityExist, ped)) return Text::LocalPlayerNotReady;
    const auto vehicle = vehicle_of(ped);
    const auto need_vehicle = [&] { return !vehicle.IsValid(); };
    switch (action) {
    case Action::HealVitals: {
        invoke<void>(kSetEntityHealth, ped, invoke<std::int32_t>(kGetEntityMaxHealth, ped, false), Entity{}, false, false);
        for (std::int32_t i = 0; i < 6; ++i) {
            const auto maximum = invoke<float>(kGetVitalMax, ped, i);
            if (std::isfinite(maximum) && maximum > 0) invoke<void>(kSetVital, ped, maximum, i);
        }
        return Text::ExtraDone;
    }
    case Action::LaunchUp: launch(ped, 0.0f, 25.0f); return Text::ExtraDone;
    case Action::BringOtherCharacter: {
        const auto other = invoke<Ped>(kSecondaryPlayerPed);
        if (!other.IsValid()) return Text::OtherCharacterUnavailable;
        place(other, offset(ped, 0.0f, 2.5f, 0.0f));
        return Text::ExtraDone;
    }
    case Action::GoToOtherCharacter: {
        const auto other = invoke<Ped>(kSecondaryPlayerPed);
        if (!other.IsValid()) return Text::OtherCharacterUnavailable;
        const auto position = invoke<Vector3>(kGetEntityCoords, other, false);
        if (!std::isfinite(position.z) || position.z < -100.0f || position.z > 3000.0f) return Text::OtherCharacterUnavailable;
        place(mover(ped), offset(other, 0.0f, -2.5f, 0.0f));
        return Text::ExtraDone;
    }
    case Action::EnterNearestVehicle: {
        const auto position = invoke<Vector3>(kGetEntityCoords, ped, false);
        const auto nearest = invoke<Entity>(kGetClosestVehicle, position, 50.0f, std::uint32_t{0}, std::int32_t{70});
        if (!nearest.IsValid()) return Text::NoNearbyVehicle;
        invoke<void>(kSetPedIntoVehicle, ped, nearest, std::int32_t{-1});
        return Text::ExtraDone;
    }
    case Action::StepUp: place(mover(ped), offset(mover(ped), 0.0f, 0.0f, 5.0f)); return Text::ExtraDone;
    case Action::StepDown: place(mover(ped), offset(mover(ped), 0.0f, 0.0f, -5.0f)); return Text::ExtraDone;
    case Action::SpeedBoost:
        if (need_vehicle()) return Text::VehicleRequired;
        invoke<void>(kSetForwardSpeed, vehicle, invoke<float>(kGetEntitySpeed, vehicle) + 15.0f, false);
        return Text::ExtraDone;
    case Action::Stop:
        if (need_vehicle()) return Text::VehicleRequired;
        invoke<void>(kSetForwardSpeed, vehicle, 0.0f, false);
        return Text::ExtraDone;
    case Action::VehicleJump:
        if (need_vehicle()) return Text::VehicleRequired;
        launch(vehicle, invoke<float>(kGetEntitySpeed, vehicle), 9.0f);
        return Text::ExtraDone;
    case Action::FixTyres:
        if (need_vehicle()) return Text::VehicleRequired;
        for (std::int32_t tyre = 0; tyre < 8; ++tyre) invoke<void>(kSetTyreFixed, vehicle, tyre);
        return Text::ExtraDone;
    case Action::OpenDoors:
        if (need_vehicle()) return Text::VehicleRequired;
        for (std::int32_t door = 0; door < 6; ++door) invoke<void>(kSetDoorOpen, vehicle, door, false, false);
        return Text::ExtraDone;
    case Action::CloseDoors:
        if (need_vehicle()) return Text::VehicleRequired;
        invoke<void>(kSetDoorsShut, vehicle, false);
        return Text::ExtraDone;
    case Action::LockDoors:
        if (need_vehicle()) return Text::VehicleRequired;
        invoke<void>(kSetDoorsLocked, vehicle, std::int32_t{2});
        return Text::ExtraDone;
    case Action::UnlockDoors:
        if (need_vehicle()) return Text::VehicleRequired;
        invoke<void>(kSetDoorsLocked, vehicle, std::int32_t{1});
        return Text::ExtraDone;
    case Action::LightsOn:
        if (need_vehicle()) return Text::VehicleRequired;
        invoke<void>(kSetLights, vehicle, std::int32_t{3});
        return Text::ExtraDone;
    case Action::LightsNormal:
        if (need_vehicle()) return Text::VehicleRequired;
        invoke<void>(kSetLights, vehicle, std::int32_t{0});
        return Text::ExtraDone;
    case Action::Explode:
        if (need_vehicle()) return Text::VehicleRequired;
        invoke<void>(kExplodeVehicle, vehicle, true, false, Entity{});
        return Text::ExtraDone;
    case Action::FullRepair:
        if (need_vehicle()) return Text::VehicleRequired;
        full_repair(vehicle);
        return Text::ExtraDone;
    case Action::HourForward:
    case Action::HourBack: {
        const int step = action == Action::HourForward ? 1 : -1;
        const int hour = ((invoke<std::int32_t>(kGetClockHours) + step) % 24 + 24) % 24;
        invoke<void>(kSetClockTime, std::int32_t{hour}, invoke<std::int32_t>(kGetClockMinutes), std::int32_t{0}, false);
        return Text::ExtraDone;
    }
    case Action::Morning: invoke<void>(kSetClockTime, 7, 0, 0, false); return Text::ExtraDone;
    case Action::Noon: invoke<void>(kSetClockTime, 12, 0, 0, false); return Text::ExtraDone;
    case Action::Evening: invoke<void>(kSetClockTime, 19, 0, 0, false); return Text::ExtraDone;
    case Action::Midnight: invoke<void>(kSetClockTime, 0, 0, 0, false); return Text::ExtraDone;
    case Action::ClearWeatherPersist: invoke<void>(kClearWeatherPersist); return Text::ExtraDone;
    case Action::ClearArea:
        invoke<void>(kClearArea, invoke<Vector3>(kGetEntityCoords, ped, false), 50.0f, std::int32_t{0});
        return Text::ExtraDone;
    case Action::ExplosionAhead:
        invoke<void>(kAddExplosion, offset(ped, 0.0f, 12.0f, 0.0f), std::int32_t{2}, 1.0f, true, false, 1.0f);
        return Text::ExtraDone;
    case Action::ClearScreenEffects: invoke<void>(kClearTimecycleModifier); return Text::ExtraDone;
    case Action::NextRadioTrack: invoke<void>(kSkipRadioForward); return Text::ExtraDone;
    case Action::StopCameraShake: invoke<void>(kStopCamShaking, true); return Text::ExtraDone;
    case Action::PerformancePack: {
        if (need_vehicle()) return Text::VehicleRequired;
        if (!find_handler(kModAdd)) return Text::PerformanceFailed;
        for (const auto& item : kPerformance) {
            std::uint32_t current{};
            if (trainer_features::read_vehicle_part(vehicle, item.category, current) && current == item.part) continue;
            invoke<void>(kModAdd, vehicle, item.part);
        }
        // Parts are applied asynchronously: read them back a moment later.
        g_pack_check = PackCheck{vehicle, GetTickCount64() + 1500};
        return Text::PerformanceInstalling;
    }
    case Action::ChargeAbility:
        // Types 0 and 1 are the two the game's scripts charge.
        for (std::int32_t type = 0; type < 2; ++type) invoke<void>(kChargeSpecialAbility, ped, type, 1.0f, false, false);
        return Text::ExtraDone;
    case Action::Suicide:
        invoke<void>(kSetEntityHealth, ped, std::int32_t{0}, Entity{}, false, false);
        return Text::ExtraDone;
    case Action::DropWeapon:
        invoke<Entity>(kDropWeapon, ped, true, std::int32_t{0}, false, false);
        return Text::ExtraDone;
    case Action::RemoveAllAmmo:
        invoke<void>(kRemoveAllAmmo, ped);
        return Text::ExtraDone;
    case Action::HideWeapons:
        invoke<void>(kHidePedWeapons, ped, std::int32_t{2}, true);
        return Text::ExtraDone;
    case Action::WashVehicle:
        if (need_vehicle()) return Text::VehicleRequired;
        invoke<void>(kSetDirtLevel, vehicle, 0.0f);
        return Text::ExtraDone;
    case Action::RandomWeather:
        invoke<void>(kRandomWeather, false, false);
        return Text::ExtraDone;
    case Action::CleanPlayer:
        invoke<void>(kClearPedBloodDamage, ped);
        invoke<void>(kClearPedWetness, ped);
        invoke<void>(kSetPedSweat, ped, 0.0f);
        return Text::ExtraDone;
    case Action::ExtinguishPlayer:
        invoke<void>(kStopEntityFire, ped, false, true);
        if (vehicle.IsValid()) invoke<void>(kStopEntityFire, vehicle, false, true);
        return Text::ExtraDone;
    case Action::BurstTyres:
        if (need_vehicle()) return Text::VehicleRequired;
        for (std::int32_t tyre = 0; tyre < 8; ++tyre) invoke<void>(kSetTyreBurst, vehicle, tyre, true, 1000.0f);
        return Text::ExtraDone;
    case Action::FlipUpright:
        if (need_vehicle()) return Text::VehicleRequired;
        invoke<bool>(kSetOnGroundProperly, vehicle, true, std::int32_t{0}, false);
        return Text::ExtraDone;
    case Action::BreakDoors:
        if (need_vehicle()) return Text::VehicleRequired;
        for (std::int32_t door = 0; door < 6; ++door) invoke<void>(kSetDoorBroken, vehicle, door, false);
        return Text::ExtraDone;
    case Action::KillNearbyPeds: {
        const auto peds = nearby_peds(ped);
        std::size_t killed = 0;
        for (const auto& target : peds)
            if (invoke<bool>(kDoesEntityExist, target) && health_safe(target)) {
                invoke<void>(kSetEntityHealth, target, std::int32_t{0}, Entity{}, false, false);
                ++killed;
            }
        if (killed < peds.size())
            gta6master_log::write("Kill nearby: " + std::to_string(peds.size() - killed) + " pedestrians skipped (no health component).");
        return report_nearby("pedestrians killed", killed);
    }
    case Action::StopNearbyPeds: {
        const auto peds = nearby_peds(ped);
        for (const auto& target : peds)
            if (invoke<bool>(kDoesEntityExist, target)) invoke<void>(kClearPedTasksImmediately, target, false, false);
        return report_nearby("pedestrians stopped", peds.size());
    }
    case Action::ExplodeNearbyVehicles: {
        const auto vehicles = nearby_vehicles(ped, false);
        for (const auto& target : vehicles)   // An explosion can take the next car with it: check each one still exists.
            if (invoke<bool>(kDoesEntityExist, target)) invoke<void>(kExplodeVehicle, target, true, false, Entity{});
        return report_nearby("vehicles exploded", vehicles.size());
    }
    case Action::RepairNearbyVehicles: {
        const auto vehicles = nearby_vehicles(ped, true);
        for (const auto& target : vehicles)
            if (invoke<bool>(kDoesEntityExist, target)) full_repair(target);
        return report_nearby("vehicles repaired", vehicles.size());
    }
    case Action::LaunchNearbyVehicles: {
        const auto vehicles = nearby_vehicles(ped, false);
        for (const auto& target : vehicles)
            if (invoke<bool>(kDoesEntityExist, target)) invoke<void>(kSetEntityVelocity, target, Vector3{0.0f, 0.0f, 25.0f});
        return report_nearby("vehicles launched", vehicles.size());
    }
    case Action::StopFires:
        invoke<void>(kStopFireInRange, invoke<Vector3>(kGetEntityCoords, ped, false), 50.0f);
        invoke<void>(kStopEntityFire, ped, false, true);
        return Text::ExtraDone;
    default: return Text::ActionFailed;
    }
}

} // namespace

bool available() noexcept {
    return native_invoker::ready() && find_handler(kGetPlayerPed) && find_handler(kGetVehiclePedIsUsing);
}

bool enabled(Toggle toggle) noexcept { return toggle < Toggle::Count && on(toggle); }

void set_enabled(Toggle toggle, bool value) noexcept {
    if (toggle >= Toggle::Count) return;
    g_wanted[static_cast<std::size_t>(toggle)].store(value, std::memory_order_release);
}

bool run(Action action) {
    if (!available()) return false;
    return game_features::queue_action(Text::ActionQueued, [action] { return perform(action); });
}

bool give_weapon_set(int set) {
    if (!available() || set < 0 || set >= static_cast<int>(std::size(kWeaponSets)) || !find_handler(kGiveWeaponCollection))
        return false;
    return game_features::queue_action(Text::ActionQueued, [set] {
        const auto ped = player();
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        invoke<void>(kGiveWeaponCollection, ped, joaat(kWeaponSets[set]), joaat("loadout"));
        return Text::WeaponSetGiven;
    });
}

bool start_collection_search(std::uint32_t wanted) {
    if (!available() || !find_handler(kGiveWeaponCollection) || !find_handler(kHasPedGotWeaponX)) return false;
    g_search_wanted.store(wanted);
    g_search_requested.store(true);
    return true;
}

bool start_missing_weapons_search(std::vector<std::uint32_t> weapons) {
    if (weapons.empty() || g_search.active || g_search_requested.load()) return false;
    {
        std::lock_guard lock(g_search_mutex);
        g_missing_list = std::move(weapons);   // Before the request, so the search starts with it.
    }
    if (start_collection_search(0)) return true;
    std::lock_guard lock(g_search_mutex);
    g_missing_list.clear();
    return false;
}

void stop_collection_search() noexcept { g_search_stop.store(true); }
bool collection_search_running() noexcept { return g_search.active || g_search_requested.load(); }

std::string collection_search_result() {
    std::lock_guard lock(g_search_mutex);
    return g_search_result;
}

void set_fast_run_rate(float rate) noexcept { g_run_rate.store(std::clamp(rate, 1.0f, 3.0f)); }
void set_engine_power(float multiplier) noexcept { g_power.store(std::clamp(multiplier, 1.0f, 50.0f)); }
void set_traffic_density(float value) noexcept { g_traffic.store(std::clamp(value, 0.0f, 2.0f)); }
void set_ped_density(float value) noexcept { g_peds.store(std::clamp(value, 0.0f, 2.0f)); }

bool set_gravity(int level) {
    if (!available()) return false;
    level = std::clamp(level, 0, 3);
    return game_features::queue_action(Text::ActionQueued, [level] {
        invoke<void>(kSetGravityLevel, std::int32_t{level});
        return Text::ExtraDone;
    });
}

bool set_rain(float level) {
    if (!available()) return false;
    return game_features::queue_action(Text::ActionQueued, [level] {
        invoke<void>(kSetRain, std::clamp(level, 0.0f, 1.0f));
        return Text::ExtraDone;
    });
}

bool set_wind(float speed) {
    if (!available()) return false;
    return game_features::queue_action(Text::ActionQueued, [speed] {
        invoke<void>(kSetWindSpeed, std::clamp(speed, 0.0f, 12.0f));
        return Text::ExtraDone;
    });
}

bool set_max_speed(float kmh) {
    if (!available() || !find_handler(kSetVehicleMaxSpeed)) return false;
    const float speed = kmh <= 0.0f ? 0.0f : std::clamp(kmh, 10.0f, 1000.0f) / 3.6f;
    return game_features::queue_action(Text::ActionQueued, [speed] {
        const auto ped = player();
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        const auto vehicle = vehicle_of(ped);
        if (!vehicle.IsValid()) return Text::VehicleRequired;
        invoke<void>(kSetVehicleMaxSpeed, vehicle, speed);   // 0 lifts the limit
        return Text::ExtraDone;
    });
}

bool set_accuracy(int percent) {
    if (!available()) return false;
    return game_features::queue_action(Text::ActionQueued, [percent] {
        const auto ped = player();
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        invoke<void>(kSetPedAccuracy, ped, std::int32_t{std::clamp(percent, 0, 100)});
        return Text::ExtraDone;
    });
}

bool set_opacity(int alpha) {
    if (!available()) return false;
    return game_features::queue_action(Text::ActionQueued, [alpha] {
        const auto ped = player();
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        if (alpha >= 255) invoke<void>(kResetEntityAlpha, ped);
        else invoke<void>(kSetEntityAlpha, ped, std::int32_t{std::clamp(alpha, 0, 255)}, false);
        return Text::ExtraDone;
    });
}

bool set_steer_bias(float bias) {
    if (!available()) return false;
    return game_features::queue_action(Text::ActionQueued, [bias] {
        const auto ped = player();
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        const auto vehicle = vehicle_of(ped);
        if (!vehicle.IsValid()) return Text::VehicleRequired;
        invoke<void>(kSetSteerBias, vehicle, std::clamp(bias, -1.0f, 1.0f));
        return Text::ExtraDone;
    });
}

bool teleport_loading_area(float x, float y, float z) {
    if (!available() || !find_handler(kStartPlayerTeleport)) return false;
    return game_features::queue_action(Text::ActionQueued, [x, y, z] {
        const auto ped = player();
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        invoke<void>(kStartPlayerTeleport, invoke<std::int32_t>(kPlayerIndex), Vector3{x, y, z},
            invoke<float>(kGetHeading, ped), false, false, false, false, false, false);
        return Text::ExtraDone;
    });
}

std::optional<Readout> readout() noexcept {
    std::lock_guard lock(g_readout_mutex);
    return g_readout;
}

void tick() {
    if (!available()) return;
    check_performance_pack();
    const auto ped = player();
    if (!ped.IsValid() || !invoke<bool>(kDoesEntityExist, ped)) return;
    const auto vehicle = vehicle_of(ped);

    // Switched-off toggles are undone once.
    for (std::size_t i = 0; i < kToggleCount; ++i) {
        const bool wanted = g_wanted[i].load(std::memory_order_acquire);
        if (g_applied[i] && !wanted) release(static_cast<Toggle>(i), ped);
        if (!g_applied[i] && wanted) {
            switch (static_cast<Toggle>(i)) {
            case Toggle::AmmoLock: combat_hooks::set_ammo_lock(true); break;
            case Toggle::JamOtherGuns: combat_hooks::set_jam_others(true); break;
            case Toggle::DamageBlock: combat_hooks::set_damage_block(true); break;
            case Toggle::FirstPerson: invoke<void>(kSetFirstPersonView, true); break;
            default: break;
            }
        }
        g_applied[i] = wanted;
    }
    combat_hooks::tick();
    step_collection_search(ped);
    if (on(Toggle::AllowWeaponControls) && !vehicle.IsValid()) {
        // Some missions keep the weapon wheel, quick equip, aim and fire off on foot; enabling them again each
        // frame lets them through (FRO Trainer, after VIctoryTrainer).
        static const std::uint32_t kRestricted[] = {joaat("INPUT_OPEN_WHEEL_MENU"), joaat("INPUT_QUICK_EQUIP_ITEM"),
                                                    joaat("INPUT_AIM"), joaat("INPUT_ATTACK")};
        for (const auto action : kRestricted) invoke<void>(kEnableControlAction, std::int32_t{0}, action, false);
    }

    // Every script update: "this frame" natives and input-driven effects.
    if (on(Toggle::FastRun)) invoke<void>(kSetMoveRateOverride, ped, g_run_rate.load());
    const float traffic = g_traffic.load();
    if (traffic != 1.0f) {
        invoke<void>(kVehicleDensity, traffic);
        invoke<void>(kRandomVehicleDensity, traffic);
        invoke<void>(kParkedVehicleDensity, traffic);
    }
    const float peds = g_peds.load();
    if (peds != 1.0f) {
        invoke<void>(kPedDensity, peds);
        invoke<void>(kScenarioPedDensity, peds);
    }
    if (on(Toggle::NoNpcs)) {
        // Z-ROX: no traffic, parked cars or people, and the area around the player cleared now and then.
        invoke<void>(kVehicleDensity, 0.0f);
        invoke<void>(kRandomVehicleDensity, 0.0f);
        invoke<void>(kParkedVehicleDensity, 0.0f);
        invoke<void>(kPedDensity, 0.0f);
        invoke<void>(kScenarioPedDensity, 0.0f);
        static ULONGLONG next_clear = 0;
        if (GetTickCount64() >= next_clear) {
            next_clear = GetTickCount64() + 250;
            invoke<void>(kClearArea, invoke<Vector3>(kGetEntityCoords, ped, false), 500.0f, std::int32_t{0});
        }
    }
    if (on(Toggle::PedsFlee)) invoke<void>(kAllPedsFleeThisFrame, ped);
    if (on(Toggle::SuperJump)) {
        const bool jumping = invoke<bool>(kIsPedJumping, ped);
        if (jumping && !g_jump_boosted) launch(ped, 8.0f, 16.0f);
        g_jump_boosted = jumping;
    }
    if (on(Toggle::ExplosiveAmmo) || on(Toggle::OneShot)) aimed_shots(ped);
    const float power = g_power.load();
    if (vehicle.IsValid() && (power != 1.0f || g_applied_power != 1.0f)) {
        invoke<void>(kCheatPowerIncrease, vehicle, power);
        g_applied_power = power;
    }

    // Every 500 ms: state the game's own scripts reset from time to time.
    const auto now = GetTickCount64();
    if (now < g_next_slow) return;
    g_next_slow = now + 500;
    {
        const auto entity = vehicle.IsValid() ? vehicle : ped;
        const auto position = invoke<Vector3>(kGetEntityCoords, entity, false);
        const auto speed = invoke<float>(kGetEntitySpeed, entity);
        std::lock_guard lock(g_readout_mutex);
        if (std::isfinite(position.x) && std::isfinite(speed))
            g_readout = Readout{position.x, position.y, position.z, speed * 3.6f};
    }
    if (on(Toggle::PoliceIgnore)) invoke<void>(kSetPoliceIgnore, ped, true);
    if (on(Toggle::EveryoneIgnore)) invoke<void>(kSetEveryoneIgnore, ped, true);
    if (on(Toggle::UnlimitedStamina)) invoke<void>(kRestoreStamina, ped, 100.0f);
    if (on(Toggle::Freeze)) invoke<void>(kFreezeEntityPosition, ped, true);
    if (on(Toggle::Seatbelt)) invoke<void>(kKnockOffVehicle, ped, std::int32_t{1});
    if (on(Toggle::InvisibleVehicle) && vehicle.IsValid()) {
        invoke<void>(kSetEntityVisible, vehicle, false);
        if (g_last_vehicle.IsValid() && !(g_last_vehicle == vehicle) && invoke<bool>(kDoesEntityExist, g_last_vehicle))
            invoke<void>(kSetEntityVisible, g_last_vehicle, true);
    }
    if (vehicle.IsValid()) g_last_vehicle = vehicle;
    if (on(Toggle::NoCops)) invoke<void>(kCreateRandomCops, false);
    if (on(Toggle::NoTrains)) invoke<void>(kRandomTrains, false);
    if (on(Toggle::NoBoats)) invoke<void>(kRandomBoats, false);
    if (on(Toggle::KeepAbilityCharged))
        for (std::int32_t type = 0; type < 2; ++type) invoke<void>(kChargeSpecialAbility, ped, type, 1.0f, false, false);
    if (on(Toggle::UnlimitedBreath)) {
        invoke<void>(kSetMaxTimeUnderwater, ped, 100000.0f);
        invoke<void>(kSetMaxTimeInWater, ped, 100000.0f);
    }
    if (on(Toggle::NoCollision)) invoke<void>(kSetEntityCollision, ped, false, false, false);
    if (on(Toggle::OnlyDamagedByPlayer)) invoke<void>(kOnlyDamagedByPlayer, ped, true);
    if (on(Toggle::NoGravity)) invoke<void>(kSetPedGravity, ped, false);
    if (on(Toggle::AutoWalk))
        invoke<void>(kSimulateInputGait, invoke<std::int32_t>(kPlayerIndex), 1.0f, std::int32_t{1000}, 0.0f, false, false);
    if (on(Toggle::HideWeaponsWhenUnarmed)) {
        // With the hand chosen in the weapon wheel, the carried guns are hidden from police and people; picking a
        // weapon shows them again. Re-applied every second in case the game shows them on its own.
        alignas(16) std::uint32_t current = 0;
        const bool holding = invoke<bool>(kGetCurrentPedWeapon, ped, reinterpret_cast<std::uint64_t>(&current),
            std::int32_t{0}, true);
        const bool unarmed = !holding || current == 0 || current == kWeaponUnarmed;
        static int hidden = -1;
        static ULONGLONG next = 0;
        const auto now = GetTickCount64();
        if (static_cast<int>(unarmed) != hidden || (unarmed && now >= next)) {
            invoke<void>(kHidePedWeapons, ped, std::int32_t{2}, unarmed);
            hidden = unarmed;
            next = now + 1000;
        }
    }
    if (on(Toggle::KeepFuelFull) && vehicle.IsValid()) invoke<void>(kSetVehicleFuel, vehicle, 1.0f);
    if (on(Toggle::KeepWeaponsWhenDead)) invoke<void>(kDropsWeaponsWhenDead, ped, std::int32_t{0}, false);
    if (vehicle.IsValid()) {
        if (on(Toggle::VehicleNoGravity)) invoke<void>(kSetVehicleGravity, vehicle, false);
        if (on(Toggle::InteriorLight)) invoke<void>(kSetInteriorLight, vehicle, true);
        if (on(Toggle::Handbrake)) invoke<void>(kSetHandbrake, vehicle, true);
        if (on(Toggle::Burnout)) invoke<void>(kSetBurnout, vehicle, true);
        if (on(Toggle::HazardLights)) {
            invoke<void>(kSetIndicatorLights, vehicle, false, true);
            invoke<void>(kSetIndicatorLights, vehicle, true, true);
        }
        if (on(Toggle::Alarm)) invoke<void>(kSetAlarm, vehicle, true);
        if (on(Toggle::FullBeam)) invoke<void>(kSetFullBeam, vehicle, true);
    }
    if (on(Toggle::FollowPcClock)) {
        SYSTEMTIME time{};
        GetLocalTime(&time);
        invoke<void>(kSetClockTime, std::int32_t{time.wHour}, std::int32_t{time.wMinute}, std::int32_t{time.wSecond}, false);
    }
}

void restore() {
    const auto ped = player();
    for (std::size_t i = 0; i < kToggleCount; ++i) {
        g_wanted[i].store(false);
        if (g_applied[i] && ped.IsValid()) release(static_cast<Toggle>(i), ped);
        g_applied[i] = false;
    }
    if (g_applied_power != 1.0f && ped.IsValid()) {
        const auto vehicle = vehicle_of(ped);
        if (vehicle.IsValid()) invoke<void>(kCheatPowerIncrease, vehicle, 1.0f);
    }
    g_pack_check.reset();
}

} // namespace extra_features

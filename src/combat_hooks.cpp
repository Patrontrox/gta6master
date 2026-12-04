#include "combat_hooks.hpp"

#include "logger.hpp"
#include "native_invoker.hpp"

#include <Windows.h>
#include <MinHook.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>

namespace combat_hooks {
namespace {

// Addresses and checked bytes from FRO Trainer's vi_combat_hooks.h (build 1794606036).
constexpr std::uint32_t kSetClipRva = 0x00DFA360;
constexpr std::uint8_t kSetClipBytes[40] = {
    0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x28, 0xF6, 0x81, 0xCB, 0x11, 0x00, 0x00, 0x02, 0x0F,
    0x84, 0xA5, 0x00, 0x00, 0x00, 0x0F, 0xB7, 0x81, 0x30, 0x03, 0x00, 0x00, 0x44, 0x8B, 0x89, 0x38, 0x03, 0x00, 0x00, 0x44};
constexpr std::uint32_t kSetTotalRva = 0x00DFB290;
constexpr std::uint8_t kSetTotalBytes[40] = {
    0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xEC, 0x78, 0xC5, 0xF8, 0x29, 0x7C, 0x24, 0x60, 0xC5, 0xF8,
    0x29, 0x74, 0x24, 0x50, 0xB8, 0xFF, 0x7F, 0x00, 0x00, 0x81, 0xFA, 0xFF, 0x7F, 0x00, 0x00, 0x48, 0x89, 0xCE, 0xBF, 0xFF};
constexpr std::uint32_t kDamageEventRva = 0x026D22A0;
constexpr std::uint8_t kDamageEventBytes[40] = {
    0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0x68, 0x01, 0x00, 0x00, 0xC5,
    0x78, 0x29, 0x8C, 0x24, 0x50, 0x01, 0x00, 0x00, 0xC5, 0x78, 0x29, 0x84, 0x24, 0x40, 0x01, 0x00, 0x00, 0xC5, 0xF8, 0x29};
constexpr std::uint32_t kEntityFromHandleRva = 0x050AB0D0;
constexpr std::uint8_t kEntityFromHandleBytes[27] = {0x48, 0x83, 0xEC, 0x28, 0xE8, 0x17, 0x00, 0x00, 0x00, 0x48, 0x85, 0xC0, 0x74, 0x09,
                                                     0x48, 0x8B, 0x40, 0x18, 0x48, 0x83, 0xC4, 0x28, 0xC3, 0x31, 0xC0, 0xEB, 0xF7};
constexpr std::uint32_t kAmmoStoreVtableRva = 0x06396DB0;
constexpr std::uint32_t kPlayerPedGlobalRva = 0x0AB56E38;   // The player's CPed (info) object, 0 when none.

constexpr std::uintptr_t kWeaponFlags = 0x11CB;
constexpr std::uintptr_t kWeaponPlainTotal = 0x31A;
constexpr std::uintptr_t kWeaponRecords = 0x328;
constexpr std::uintptr_t kWeaponRecordCount = 0x330;
constexpr std::uintptr_t kWeaponCurrentRecord = 0x338;
constexpr std::uintptr_t kWeaponStore = 0x348;
constexpr std::size_t kRecordSize = 20;
constexpr std::uintptr_t kRecordClip = 0x0C, kRecordTotal = 0x10;
constexpr std::uintptr_t kEntityHandle = 0x9C;

using SetterFn = std::uintptr_t (*)(std::uintptr_t weapon, std::int32_t value, std::int32_t record);
using DamageEventFn = void (*)(std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t,
                               std::uintptr_t, std::uintptr_t, std::uintptr_t, std::uintptr_t);
using EntityFromHandleFn = std::uintptr_t (*)(std::uint32_t handle);

std::uintptr_t g_ammo_vtable = 0, g_player_global = 0;
EntityFromHandleFn g_from_handle = nullptr;
void* g_clip_target = nullptr;
void* g_total_target = nullptr;
void* g_damage_target = nullptr;
SetterFn g_clip_original = nullptr, g_total_original = nullptr;
DamageEventFn g_damage_original = nullptr;
bool g_tried = false, g_ammo_ready = false, g_damage_ready = false;
bool g_ammo_enabled = false, g_damage_enabled = false;
std::atomic<bool> g_jam{false}, g_lock{false}, g_block{false};
std::atomic<std::uintptr_t> g_cached_info{0}, g_cached_ped{0};
std::atomic<int> g_inside{0};
std::mutex g_mutex;

bool bytes_match(std::uintptr_t at, const std::uint8_t* want, std::size_t n) {
    __try {
        return std::memcmp(reinterpret_cast<const void*>(at), want, n) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool read_ptr(std::uintptr_t at, std::uintptr_t* out) {
    __try {
        *out = *reinterpret_cast<const volatile std::uintptr_t*>(at);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *out = 0;
        return false;
    }
}

bool read_holder(std::uintptr_t weapon, std::uintptr_t* vtable, std::uintptr_t* holder) {
    *vtable = *holder = 0;
    __try {
        const std::uintptr_t store = *reinterpret_cast<const std::uintptr_t*>(weapon + kWeaponStore);
        if (!store) return true;
        *vtable = *reinterpret_cast<const std::uintptr_t*>(store);
        if (*vtable == g_ammo_vtable) *holder = *reinterpret_cast<const std::uintptr_t*>(store - 8);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *vtable = *holder = 0;
        return false;
    }
}

bool count_now(std::uintptr_t weapon, std::int32_t record, bool total, std::int32_t* now) {
    __try {
        if (!(*reinterpret_cast<const std::uint8_t*>(weapon + kWeaponFlags) & 0x02)) {
            if (!total) return false;
            *now = *reinterpret_cast<const std::int16_t*>(weapon + kWeaponPlainTotal);
            return true;
        }
        const std::uint32_t count = *reinterpret_cast<const std::uint16_t*>(weapon + kWeaponRecordCount);
        const std::int32_t current = *reinterpret_cast<const std::int32_t*>(weapon + kWeaponCurrentRecord);
        std::int32_t index = record >= 0 && static_cast<std::uint32_t>(record) < count ? record : current;
        if (index < 0 || static_cast<std::uint32_t>(index) >= count) return false;
        const std::uintptr_t list = *reinterpret_cast<const std::uintptr_t*>(weapon + kWeaponRecords);
        if (!list) return false;
        *now = *reinterpret_cast<const std::int32_t*>(list + static_cast<std::size_t>(index) * kRecordSize +
                                                      (total ? kRecordTotal : kRecordClip));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool victim_is_player(std::uintptr_t victim) {
    __try {
        const std::uintptr_t info = *reinterpret_cast<const volatile std::uintptr_t*>(g_player_global);
        if (!info || !victim) return false;
        if (victim == info) return true;
        const auto info_handle = *reinterpret_cast<const std::uint32_t*>(info + kEntityHandle);
        return info_handle != 0 && *reinterpret_cast<const std::uint32_t*>(victim + kEntityHandle) == info_handle;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool read_player(std::uintptr_t* info, std::uintptr_t* ped) {
    *info = *ped = 0;
    __try {
        *info = *reinterpret_cast<const volatile std::uintptr_t*>(g_player_global);
        if (!*info) return true;
        const std::uint32_t handle = *reinterpret_cast<const std::uint32_t*>(*info + kEntityHandle);
        if (handle && g_from_handle) *ped = g_from_handle(handle);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *info = *ped = 0;
        return false;
    }
}

std::uintptr_t player_ped_for(std::uintptr_t info) {
    const auto a = g_cached_info.load(std::memory_order_acquire);
    const auto ped = g_cached_ped.load(std::memory_order_acquire);
    const auto b = g_cached_info.load(std::memory_order_acquire);
    return info && a == info && b == info ? ped : 0;
}

void refresh_player() {
    std::uintptr_t info = 0, ped = 0;
    if (!read_player(&info, &ped)) info = ped = 0;
    if (g_cached_info.load(std::memory_order_relaxed) != info) {
        g_cached_ped.store(0, std::memory_order_release);
        g_cached_info.store(info, std::memory_order_release);
    }
    g_cached_ped.store(ped, std::memory_order_release);
}

// The value handed to the game's setter: 0 for somebody else's gun while jamming; for the player's own gun, the
// present count instead of any write that would lower it.
std::int32_t ammo_write(std::uintptr_t weapon, std::int32_t value, std::int32_t record, bool total) {
    const bool jam = g_jam.load(std::memory_order_relaxed), lock = g_lock.load(std::memory_order_relaxed);
    if ((!jam && !lock) || !weapon) return value;
    std::uintptr_t info = 0, vtable = 0, holder = 0;
    if (!read_ptr(g_player_global, &info) || !read_holder(weapon, &vtable, &holder)) return value;
    if (!info || vtable != g_ammo_vtable || !holder) return value;   // Nobody known holds it.
    const std::uintptr_t ped = player_ped_for(info);
    const bool players = (ped && holder == ped) || holder == info;
    if (!players) return jam && ped && value > 0 ? 0 : value;
    std::int32_t now = 0;
    if (lock && count_now(weapon, record, total, &now) && value < now) return now;
    return value;
}

std::uintptr_t clip_detour(std::uintptr_t weapon, std::int32_t value, std::int32_t record) {
    g_inside.fetch_add(1);
    const auto result = g_clip_original(weapon, ammo_write(weapon, value, record, false), record);
    g_inside.fetch_sub(1);
    return result;
}

std::uintptr_t total_detour(std::uintptr_t weapon, std::int32_t value, std::int32_t record) {
    g_inside.fetch_add(1);
    const auto result = g_total_original(weapon, ammo_write(weapon, value, record, true), record);
    g_inside.fetch_sub(1);
    return result;
}

void damage_detour(std::uintptr_t event, std::uintptr_t victim, std::uintptr_t a3, std::uintptr_t result,
                   std::uintptr_t a5, std::uintptr_t a6, std::uintptr_t a7, std::uintptr_t a8, std::uintptr_t a9) {
    g_inside.fetch_add(1);
    // The whole event is dropped for the player: no health change and no "killed" bit.
    if (!(g_block.load(std::memory_order_relaxed) && victim_is_player(victim)))
        g_damage_original(event, victim, a3, result, a5, a6, a7, a8, a9);
    g_inside.fetch_sub(1);
}

// Checks the game's code and creates the hooks, disabled. Once per session.
void install() {
    if (g_tried) return;
    g_tried = true;
    const auto base = native_invoker::game_image_base();
    if (!base) return;
    const auto init = MH_Initialize();
    if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED) return;
    g_player_global = base + kPlayerPedGlobalRva;
    const std::uintptr_t clip = base + kSetClipRva, total = base + kSetTotalRva;
    const std::uintptr_t from_handle = base + kEntityFromHandleRva, damage = base + kDamageEventRva;
    if (bytes_match(clip, kSetClipBytes, sizeof(kSetClipBytes)) &&
        bytes_match(total, kSetTotalBytes, sizeof(kSetTotalBytes)) &&
        bytes_match(from_handle, kEntityFromHandleBytes, sizeof(kEntityFromHandleBytes))) {
        void* clip_original = nullptr;
        void* total_original = nullptr;
        if (MH_CreateHook(reinterpret_cast<void*>(clip), reinterpret_cast<void*>(&clip_detour), &clip_original) == MH_OK) {
            if (MH_CreateHook(reinterpret_cast<void*>(total), reinterpret_cast<void*>(&total_detour), &total_original) == MH_OK) {
                g_clip_original = reinterpret_cast<SetterFn>(clip_original);
                g_total_original = reinterpret_cast<SetterFn>(total_original);
                g_clip_target = reinterpret_cast<void*>(clip);
                g_total_target = reinterpret_cast<void*>(total);
                g_from_handle = reinterpret_cast<EntityFromHandleFn>(from_handle);
                g_ammo_vtable = base + kAmmoStoreVtableRva;
                g_ammo_ready = true;
            } else {
                MH_RemoveHook(reinterpret_cast<void*>(clip));
            }
        }
    }
    if (bytes_match(damage, kDamageEventBytes, sizeof(kDamageEventBytes))) {
        void* original = nullptr;
        if (MH_CreateHook(reinterpret_cast<void*>(damage), reinterpret_cast<void*>(&damage_detour), &original) == MH_OK) {
            g_damage_original = reinterpret_cast<DamageEventFn>(original);
            g_damage_target = reinterpret_cast<void*>(damage);
            g_damage_ready = true;
        }
    }
    gta6master_log::write(std::string("Combat hooks: ammo ") + (g_ammo_ready ? "ready" : "unavailable") +
        ", damage " + (g_damage_ready ? "ready" : "unavailable") + ".");
}

bool enable_ammo() {
    std::lock_guard lock(g_mutex);
    install();
    if (g_ammo_enabled) return true;
    if (!g_ammo_ready || MH_EnableHook(g_clip_target) != MH_OK) return false;
    if (MH_EnableHook(g_total_target) != MH_OK) {
        MH_DisableHook(g_clip_target);
        return false;
    }
    g_ammo_enabled = true;
    return true;
}

bool enable_damage() {
    std::lock_guard lock(g_mutex);
    install();
    if (g_damage_enabled) return true;
    if (!g_damage_ready || MH_EnableHook(g_damage_target) != MH_OK) return false;
    g_damage_enabled = true;
    return true;
}

} // namespace

bool available() noexcept {
    if (!native_invoker::ready()) return false;
    std::lock_guard lock(g_mutex);
    install();
    return g_ammo_ready || g_damage_ready;
}

void set_ammo_lock(bool on) noexcept {
    if (on && !enable_ammo()) on = false;
    if (on) refresh_player();
    g_lock.store(on);
}

void set_jam_others(bool on) noexcept {
    if (on && !enable_ammo()) on = false;
    if (on) refresh_player();
    g_jam.store(on);
}

void set_damage_block(bool on) noexcept {
    if (on && !enable_damage()) on = false;
    g_block.store(on);
}

void tick() noexcept {
    if (g_jam.load(std::memory_order_relaxed) || g_lock.load(std::memory_order_relaxed)) refresh_player();
}

void shutdown() noexcept {
    g_jam.store(false);
    g_lock.store(false);
    g_block.store(false);
    std::lock_guard lock(g_mutex);
    if (g_ammo_enabled) {
        MH_DisableHook(g_clip_target);
        MH_DisableHook(g_total_target);
        g_ammo_enabled = false;
    }
    if (g_damage_enabled) {
        MH_DisableHook(g_damage_target);
        g_damage_enabled = false;
    }
    for (int idle = 0; idle < 10; Sleep(10)) idle = g_inside.load() == 0 ? idle + 1 : 0;
    if (g_clip_target) MH_RemoveHook(g_clip_target);
    if (g_total_target) MH_RemoveHook(g_total_target);
    if (g_damage_target) MH_RemoveHook(g_damage_target);
    g_clip_target = g_total_target = g_damage_target = nullptr;
    g_ammo_ready = g_damage_ready = false;
    g_tried = false;
}

} // namespace combat_hooks

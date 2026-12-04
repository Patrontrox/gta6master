#include "personal_vehicle.hpp"

#include "game_features.hpp"
#include "i18n.hpp"
#include "logger.hpp"
#include "native_invoker.hpp"

#include <Windows.h>
#include <MinHook.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace personal_vehicle {
namespace {

using i18n::Text;
using native_invoker::Entity;
using native_invoker::invoke;

constexpr std::uint64_t kGetPlayerPed = 0x2DFE46C8D8A0DAA1;
constexpr std::uint64_t kGetVehiclePedIsUsing = 0xE5D157829F6B52FE;
constexpr std::uint64_t kDoesEntityExist = 0xD1F0E9882BD42914;
constexpr std::uint64_t kDecorGetInt = 0x889D0264BB249D8D;
constexpr std::uint64_t kGetPlayerIndex = 0x26A8372BB81C7A4F;
constexpr std::uint64_t kPlayerCharacterHash = 0x6BB683FC651CCE47;

constexpr std::uint32_t kJason = 0x072B3FF4;   // joaat("player_jason")
constexpr std::uint32_t kLucia = 0xD058819F;   // joaat("player_lucia")
constexpr std::uint32_t kSerialDecor = 0x45EEBD7D;
constexpr std::uint32_t kMainStory = 0x5B5EEFFE;

// script_call (thread, fnRef*, argc, args*, ret*, retc); Scarlett build ts 0x6AF783D4.
constexpr std::uintptr_t kScriptCallRva = 0x03DE1F10;
constexpr std::uint8_t kScriptCallBytes[]{0x41, 0x57, 0x41, 0x56, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83,
    0xEC, 0x30, 0x48, 0x8B, 0x41, 0x08, 0x48, 0x89, 0xCE};

// Script runtime layout (scripthook-vi vi_script.h).
constexpr std::size_t kThreadState = 0x10, kThreadStatics = 0x18, kThreadRoot = 0x20;
constexpr std::size_t kProgramName = 0x10, kProgramVersion = 0x18, kProgramTypeCount = 0x2C, kProgramTypes = 0x30;
constexpr std::size_t kProgramImportCount = 0x144, kProgramImports = 0x148;
constexpr std::size_t kImportStride = 24, kImportProgram = 0x00, kImportName = 0x08, kImportStatic = 0x0C;
constexpr std::size_t kTypeStride = 136, kTypeOwner = 0x50;

using ScriptCall = std::int64_t (*)(void*, void*, std::uint32_t, const void*, void*, std::uint32_t);

struct FnRef {
    std::uint32_t offset;
    std::uint32_t pad;
    std::uintptr_t program;
};

std::atomic<bool> g_installed{false};
std::atomic<bool> g_failed{false};
std::atomic<int> g_inside{0};
void* g_target{};
ScriptCall g_original{};
thread_local int t_depth = 0;
thread_local void* t_thread = nullptr;   // The story thread while a job runs on it.

// --- Registration job: written by the game script thread, run on the main story thread. ---
std::atomic<bool> g_pending{false};
std::uint32_t g_character = kJason;   // Whose personal vehicle the job sets.
Entity g_vehicle;
ULONGLONG g_started{}, g_checked{}, g_granted{};
std::uint32_t g_serial{}, g_previous{};
bool g_sent{}, g_finalized{};

// --- SEH-only helpers (no C++ objects) ----------------------------------------------------

std::uint32_t read_u32(std::uintptr_t address) { return *reinterpret_cast<const std::uint32_t*>(address); }
std::uintptr_t read_ptr(std::uintptr_t address) { return *reinterpret_cast<const std::uintptr_t*>(address); }

bool program_named(std::uintptr_t program, std::uint32_t name) {
    return program && *reinterpret_cast<const std::uint16_t*>(program + kProgramVersion) == 111 &&
        read_u32(program + kProgramName) == name;
}

// The import entry of `name` in `program`: entry 0 is the program itself, then sorted by name.
std::uintptr_t find_import(std::uintptr_t program, std::uint32_t name) {
    const auto count = read_u32(program + kProgramImportCount);
    const auto table = read_ptr(program + kProgramImports);
    if (!table || !count || count > 4096) return 0;
    if (read_u32(program + kProgramName) == name) return table;
    std::uint32_t lo = 1, hi = count;
    while (lo < hi) {
        const auto mid = lo + (hi - lo) / 2;
        const auto entry = table + kImportStride * mid;
        const auto hash = read_u32(entry + kImportName);
        if (hash == name) return entry;
        if (hash < name) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}

bool is_main_story(void* thread) {
    __try {
        return thread && program_named(read_ptr(reinterpret_cast<std::uintptr_t>(thread) + kThreadRoot), kMainStory);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

std::uintptr_t program_of(void* thread, std::uint32_t name) {
    __try {
        const auto root = read_ptr(reinterpret_cast<std::uintptr_t>(thread) + kThreadRoot);
        const auto entry = root ? find_import(root, name) : 0;
        const auto program = entry ? read_ptr(entry + kImportProgram) : 0;
        return program_named(program, name) ? program : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

bool is_story_object(std::uintptr_t object, std::uint32_t program, std::uint32_t type_index) {
    if (!object) return false;
    const auto type = read_ptr(object);
    if (!type) return false;
    const auto owner = read_ptr(type + kTypeOwner);
    if (!program_named(owner, program) || read_u32(owner + kProgramTypeCount) <= type_index) return false;
    return type == read_ptr(owner + kProgramTypes) + type_index * kTypeStride;
}

std::uint64_t vehicle_service(void* thread) {
    __try {
        const auto t = reinterpret_cast<std::uintptr_t>(thread);
        const auto statics = read_ptr(t + kThreadStatics), root = read_ptr(t + kThreadRoot);
        const auto entry = statics && root ? find_import(root, 0x08D17348) : 0;
        if (!entry) return 0;
        const auto services = read_ptr(statics + read_u32(entry + kImportStatic) + 0x4868);
        if (!is_story_object(services, 0xC3607FD5, 0x41A)) return 0;
        // Jason's manager is at +0x58. Other characters' managers, when the story keeps one, are looked for
        // among the services' other fields: the same story type, owned by that character.
        const auto manager = read_ptr(services + 0x58);
        if (is_story_object(manager, 0x0E8E47D1, 0x4D1) && read_u32(manager + 0x124) == g_character) return manager;
        for (std::uintptr_t offset = 0x08; offset < 0x400; offset += 8) {
            const auto other = read_ptr(services + offset);
            if (other && other != manager && is_story_object(other, 0x0E8E47D1, 0x4D1) &&
                read_u32(other + 0x124) == g_character)
                return other;
        }
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

// Diagnostics for a character without a service: every vehicle-manager object among the services' fields
// and the character that owns it.
int list_managers(void* thread, std::uint32_t* offsets, std::uint32_t* owners, int most) {
    int found = 0;
    __try {
        const auto t = reinterpret_cast<std::uintptr_t>(thread);
        const auto statics = read_ptr(t + kThreadStatics), root = read_ptr(t + kThreadRoot);
        const auto entry = statics && root ? find_import(root, 0x08D17348) : 0;
        if (!entry) return -1;
        const auto services = read_ptr(statics + read_u32(entry + kImportStatic) + 0x4868);
        if (!is_story_object(services, 0xC3607FD5, 0x41A)) return -2;
        for (std::uintptr_t offset = 0x08; offset < 0x400 && found < most; offset += 8) {
            const auto other = read_ptr(services + offset);
            if (other && is_story_object(other, 0x0E8E47D1, 0x4D1)) {
                offsets[found] = static_cast<std::uint32_t>(offset);
                owners[found] = read_u32(other + 0x124);
                ++found;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -3; }
    return found;
}

std::uint32_t item_serial(std::uintptr_t item) {
    __try {
        if (!is_story_object(item, 0x48391B87, 0x972)) return 0;
        const auto* data = reinterpret_cast<const std::uint32_t*>(item + sizeof(std::uintptr_t));
        return data[2] == g_character && (data[7] & (1u << 11)) ? data[3] : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

bool raw_call(void* thread, FnRef* ref, std::uint32_t argc, const std::uint64_t* args, std::uint64_t* ret,
    std::uint32_t retc) {
    __try {
        // The VM runs only while the state byte is 1; after the game's own call it is 2.
        *(reinterpret_cast<std::uint8_t*>(thread) + kThreadState) = 1;
        g_original(thread, ref, argc, args, ret, retc);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

// --- Calls into story functions -----------------------------------------------------------

bool call(std::uint32_t program, std::uint32_t offset, const std::uint64_t* args, std::uint32_t argc,
    std::uint64_t* ret = nullptr, std::uint32_t retc = 0) {
    if (!t_thread) return false;
    const auto address = program_of(t_thread, program);
    if (!address) return false;
    FnRef ref{offset, 0, address};
    std::uint64_t scratch[8]{};
    ++t_depth;   // Our own nested calls must not run the job again.
    const bool ok = raw_call(t_thread, &ref, argc, args, ret ? ret : scratch, retc);
    --t_depth;
    return ok;
}

std::uint32_t garage_item_serial(std::uint64_t inventory, const std::uint64_t* guid) {
    if (!guid[0] && !guid[1]) return 0;
    alignas(16) std::uint64_t item = 0;
    std::uint64_t valid = 0, detail = 0;
    const std::uint64_t lookup[]{inventory, guid[0], guid[1], reinterpret_cast<std::uint64_t>(&item)};
    if (!call(0x08D17348, 0x6F19F, lookup, 4, &valid, 1) || !static_cast<std::uint32_t>(valid) || !item) return 0;
    if (!call(0x08D17348, 0x2756B9, &item, 1, &detail, 1) || !detail) return 0;
    return item_serial(static_cast<std::uintptr_t>(detail));
}

bool equipped_serial(std::uint64_t manager, std::uint64_t (&guid)[2], std::uint32_t& serial) {
    alignas(16) std::uint64_t inventory = 0;
    std::uint64_t ready = 0;
    const std::uint64_t lookup[]{manager, g_character, reinterpret_cast<std::uint64_t>(&inventory), 0};
    if (!call(0x0E8E47D1, 0x4C5B7, lookup, 4, &ready, 1) || !static_cast<std::uint32_t>(ready) || !inventory)
        return false;
    if (!call(0x08D17348, 0x6E0BD, &inventory, 1, guid, 2)) return false;
    serial = garage_item_serial(inventory, guid);
    if (serial) return true;
    // After loading a save the cached GUID can point at a demoted car: walk the owned list.
    alignas(16) std::uint64_t list = 0;
    std::uint64_t count = 0;
    const std::uint64_t owned[]{inventory, reinterpret_cast<std::uint64_t>(&list)};
    if (!call(0x08D17348, 0x612CD5, owned, 2, &ready, 1) || !list || !call(0xB6CB0CEB, 0x81050, &list, 1, &count, 1))
        return false;
    for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(count) && i < 512; ++i) {
        std::uint64_t row[8]{};
        const std::uint64_t index[]{list, i};
        if (!call(0xB6CB0CEB, 0x810A2, index, 2, row, 8)) return false;
        serial = garage_item_serial(inventory, row);
        if (serial) {
            guid[0] = row[0];
            guid[1] = row[1];
            return true;
        }
    }
    return !(guid[0] || guid[1]);
}

void finish(Text message) {
    g_pending.store(false, std::memory_order_release);
    game_features::report_status(message);
    gta6master_log::write(std::string("Personal vehicle: ") + i18n::utf8(i18n::Language::English, message));
}

std::uint32_t player_character() { return invoke<std::uint32_t>(kPlayerCharacterHash, invoke<std::int32_t>(kGetPlayerIndex)); }

void step() {
    const auto now = GetTickCount64();
    if (!g_sent) {
        const auto ped = invoke<Entity>(kGetPlayerPed, std::int32_t{0});
        if (invoke<Entity>(kGetVehiclePedIsUsing, ped, false) != g_vehicle || player_character() != g_character)
            return finish(Text::PersonalStayInVehicle);
    }
    if (now - g_started >= 10000) return finish(g_sent ? Text::PersonalNotConfirmed : Text::PersonalServiceMissing);
    if (g_sent && now - g_checked < 200) return;
    const auto manager = vehicle_service(t_thread);
    if (!manager && !g_sent) {
        std::uint32_t offsets[16]{}, owners[16]{};
        const int found = list_managers(t_thread, offsets, owners, 16);
        std::string line = "Personal vehicle: no service for this character; managers found: " + std::to_string(found);
        for (int i = 0; i < found; ++i) {
            char part[48];
            std::snprintf(part, sizeof(part), " [+0x%X owner 0x%08X]", offsets[i], owners[i]);
            line += part;
        }
        gta6master_log::write(line);
    }
    if (!manager) {
        if (!g_sent) finish(Text::PersonalServiceMissing);
        return;
    }
    g_checked = now;
    if (!g_serial && invoke<bool>(kDoesEntityExist, g_vehicle))
        g_serial = static_cast<std::uint32_t>(invoke<std::int32_t>(kDecorGetInt, g_vehicle, kSerialDecor));
    std::uint32_t equipped = 0;
    alignas(16) std::uint64_t guid[2]{};
    if (!equipped_serial(manager, guid, equipped)) {
        if (!g_sent) finish(Text::PersonalReadFailed);
        return;
    }
    const std::uint64_t lookup[]{manager, g_character};
    std::uint64_t result = 0;
    if (!call(0x0E8E47D1, 0x2373F9, lookup, 2, &result, 1)) {
        if (!g_sent) finish(Text::PersonalReadFailed);
        return;
    }
    const auto tracked = static_cast<std::uint32_t>(result);
    if (!g_sent) g_previous = tracked;
    if (g_serial && g_serial != UINT32_MAX && g_serial == equipped) {
        if (tracked == equipped) return finish(g_sent ? Text::PersonalDone : Text::PersonalAlready);
        if (g_finalized || (g_sent && now - g_granted < 1000)) return;
        if (tracked && tracked != UINT32_MAX && tracked != g_previous) return finish(Text::PersonalChanged);
        if (player_character() != g_character || !invoke<bool>(kDoesEntityExist, g_vehicle) ||
            static_cast<std::uint32_t>(invoke<std::int32_t>(kDecorGetInt, g_vehicle, kSerialDecor)) != equipped)
            return;
        const auto previous = tracked == UINT32_MAX ? 0u : tracked;
        const std::uint64_t args[]{manager, g_vehicle.Low, g_vehicle.High, 1, equipped, guid[0], guid[1], previous,
            previous ? 1u : 0u};
        g_finalized = g_sent = true;
        if (!call(0x0E8E47D1, 0x3A1A82, args, 9)) finish(Text::PersonalRefused);
        return;
    }
    if (g_sent) return;
    g_sent = true;
    g_granted = now;
    // The shop's own grant, with the story grant cost.
    const std::uint64_t args[]{manager, g_vehicle.Low, g_vehicle.High, 0, 0, 0, 1, 0, 1, 1, 0, 0, 0, 0x8DDD3E99};
    if (!call(0x0E8E47D1, 0x3B079C, args, 14)) finish(Text::PersonalRefused);
}

std::int64_t detour(void* thread, void* fn, std::uint32_t argc, const void* args, void* ret, std::uint32_t retc) {
    g_inside.fetch_add(1, std::memory_order_acq_rel);
    ++t_depth;
    const auto result = g_original(thread, fn, argc, args, ret, retc);
    --t_depth;
    if (t_depth == 0 && g_pending.load(std::memory_order_acquire) && is_main_story(thread)) {
        static std::atomic_flag busy = ATOMIC_FLAG_INIT;
        if (!busy.test_and_set(std::memory_order_acquire)) {
            t_thread = thread;
            step();
            t_thread = nullptr;
            busy.clear(std::memory_order_release);
        }
    }
    g_inside.fetch_sub(1, std::memory_order_acq_rel);
    return result;
}

bool install() {
    if (g_installed.load()) return true;
    if (g_failed.load()) return false;
    const auto base = native_invoker::game_image_base();
    if (!base) return false;
    auto* target = reinterpret_cast<void*>(base + kScriptCallRva);
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(target, &info, sizeof(info)) || info.State != MEM_COMMIT ||
        std::memcmp(target, kScriptCallBytes, sizeof(kScriptCallBytes)) != 0) {
        gta6master_log::write("Personal vehicle: script_call does not match this game build.");
        g_failed.store(true);
        return false;
    }
    void* original{};
    if (MH_CreateHook(target, reinterpret_cast<void*>(&detour), &original) != MH_OK) {
        g_failed.store(true);
        return false;
    }
    g_original = reinterpret_cast<ScriptCall>(original);
    if (MH_EnableHook(target) != MH_OK) {
        MH_RemoveHook(target);
        g_failed.store(true);
        return false;
    }
    g_target = target;
    g_installed.store(true);
    gta6master_log::write("Personal vehicle: script_call hook installed.");
    return true;
}

} // namespace

bool available() noexcept {
    return native_invoker::ready() && !g_failed.load() && native_invoker::find_handler(kPlayerCharacterHash) &&
        native_invoker::find_handler(kDecorGetInt);
}

bool make_current_vehicle_personal() {
    if (!available() || g_pending.load()) return false;
    return game_features::queue_action(Text::ActionQueued, [] {
        if (!install()) return Text::PersonalUnavailable;
        const auto ped = invoke<Entity>(kGetPlayerPed, std::int32_t{0});
        const auto vehicle = invoke<Entity>(kGetVehiclePedIsUsing, ped, false);
        if (!vehicle.IsValid()) return Text::PersonalEnterVehicle;
        const auto character = player_character();
        if (character != kJason && character != kLucia) return Text::PersonalJasonOnly;
        g_character = character;
        gta6master_log::write(character == kJason ? "Personal vehicle: for Jason." :
            "Personal vehicle: for Lucia (experimental: looking for her vehicle service).");
        g_vehicle = vehicle;
        g_started = GetTickCount64();
        g_checked = g_granted = 0;
        g_serial = g_previous = 0;
        g_sent = g_finalized = false;
        g_pending.store(true, std::memory_order_release);
        return Text::PersonalChecking;
    });
}

void shutdown() noexcept {
    g_pending.store(false);
    if (!g_installed.load() || !g_target) return;
    MH_DisableHook(g_target);
    for (int idle = 0; idle < 10; Sleep(10)) idle = g_inside.load() == 0 ? idle + 1 : 0;
    MH_RemoveHook(g_target);
    g_target = nullptr;
    g_installed.store(false);
}

} // namespace personal_vehicle

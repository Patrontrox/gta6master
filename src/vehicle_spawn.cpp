#include "vehicle_spawn.hpp"
#include "game_features.hpp"
#include "native_invoker.hpp"
#include "process_memory.hpp"
#include "trainer_features.hpp"
#include "logger.hpp"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <mutex>
#include <fstream>
#include <filesystem>
#include <cstdio>
#include <limits>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace vehicle_spawn {
namespace {
using namespace native_invoker;
using i18n::Text;
using trainer_features::Vector3;
constexpr std::uint64_t get_player = 0x2DFE46C8D8A0DAA1, current_vehicle = 0xE5D157829F6B52FE;
constexpr std::uint64_t set_ped_into_vehicle = 0xEE3A097B6582F6EB;
constexpr std::uint64_t ped_in_vehicle_seat = 0x011502588BA7C4E6;
constexpr std::uint64_t set_vehicle_lock_state = 0xF8A2AA2669087595;
constexpr std::uint64_t clear_vehicle_hotwire_a = 0xE0EF4FFB6A7C23C7;
constexpr std::uint64_t clear_vehicle_hotwire_b = 0xEF7185CF3B34C7C6;
constexpr std::uint64_t coordinates = 0x6C660BB25792A0F9, heading = 0x91D0AAF83DCF226A;
constexpr std::uint64_t entity_model = 0x6DEF2C9A2589560C, exists = 0xD1F0E9882BD42914;
constexpr std::uint64_t model_valid = 0xF848F103C6D37271, model_vehicle = 0xD21824F5CAB09D98;
constexpr std::uint64_t model_display_name = 0x18E48FD30685E9FA;
constexpr std::uint64_t model_request = 0x9DB903CF05D701C5, model_loaded = 0x622A2E49ED7C4747;
constexpr std::uint64_t model_release = 0xD742B065B5269106, collision_request = 0xAF2E76B07C5728E9;
constexpr std::uint64_t get_mod_item = 0x5F92584040AFFA8B;
constexpr std::uint64_t remove_mod_item = 0xBAF45734DD937C4E;
constexpr std::uint32_t tracker_slot = 0x8C570222;
// Vehicle flags also used by examples/vehicle_flags.lua: stolen flag and "has been owned by player".
constexpr std::uint64_t set_stolen = 0x200DA36593CD037E, set_owned_by_player = 0x12C6863A44A5C057;
constexpr int tracker_max_attempts = 5;
// Persistence. 0xF7D1A79123E63D77 is the unnamed handler that sorts between SET_ENTITY_ANGULAR_VELOCITY
// and SET_ENTITY_CAN_BE_DAMAGED and has the same 98-byte (Entity, BOOL, BOOL) stub as SET_ENTITY_VISIBLE,
// matching SET_ENTITY_AS_MISSION_ENTITY. It is only trusted after IS_ENTITY_A_MISSION_ENTITY confirms it.
constexpr std::uint64_t set_mission_entity = 0xF7D1A79123E63D77, is_mission_entity = 0xB24B442EEC7E6F09;
constexpr std::uint64_t move_entity = 0xA3DF0FC3F6E71CA9;
constexpr ULONGLONG tracker_readback_delay = 250;
constexpr std::uintptr_t model_catalog_rva = 0x0A922F30;
constexpr std::uintptr_t model_storage_rva = 0x0AB83EC0;
constexpr std::uintptr_t lookup_label_rva = 0x010FBF80;
struct Preset {
    std::uint64_t model;
    const char* internal_name;
    const char* display_name;
    std::size_t category;
};
// Source: data/vehicles.tsv. PS5 categories are joined by full model key at import time.
constexpr Preset presets[]{
#include "vehicle_catalog.inc"
};
struct RuntimePreset {
    std::uint64_t model{};
    std::string internal_name;
    std::string display_name;
};
struct RuntimeCatalogScan {
    std::uintptr_t catalog{};
    std::uintptr_t storage{};
    std::uintptr_t offsets{};
    std::uint32_t count{};
    std::uint32_t next_index{};
    std::uint32_t accepted{};
    std::uint32_t rejected{};
    ULONGLONG next_batch{};
    bool active{};
} runtime_catalog_scan;
std::deque<RuntimePreset> runtime_presets;
std::unordered_set<std::uint64_t> runtime_known_models;
std::mutex runtime_presets_mutex;
std::atomic<bool> runtime_catalog_pending{};
constexpr Text categories[]{
    Text::VehicleClassSuper, Text::VehicleClassSports, Text::VehicleClassSportsClassics,
    Text::VehicleClassMuscle, Text::VehicleClassCoupes, Text::VehicleClassSedans,
    Text::VehicleClassCompacts, Text::VehicleClassSUVs, Text::VehicleClassPickups,
    Text::VehicleClassOffRoad, Text::VehicleClassVans, Text::VehicleClassMotorcycles,
    Text::VehicleClassCycles, Text::VehicleClassBoats, Text::VehicleClassHelicopters,
    Text::VehicleClassPlanes, Text::VehicleClassEmergency, Text::VehicleClassMilitary,
    Text::VehicleClassTrucks, Text::VehicleClassService, Text::VehicleClassIndustrial,
    Text::VehicleClassUtility, Text::VehicleClassTrailers, Text::VehicleClassTrains,
    Text::VehicleClassOther
};
bool contains(std::string_view value, std::string_view search) noexcept {
    const auto lower = [](unsigned char ch) { return ch >= 'A' && ch <= 'Z' ? ch + ('a' - 'A') : ch; };
    return std::search(value.begin(), value.end(), search.begin(), search.end(),
        [lower](unsigned char a, unsigned char b) { return lower(a) == lower(b); }) != value.end();
}

// Scarlett's request extends the PS5 request. See analysis/vehicle-spawn-scarlett.md.
struct alignas(16) Request {
    std::uint64_t model{};
    std::uint32_t random_type{}, reserved0{};
    void* variation{};
    std::uint32_t variation_hash{};
    std::int32_t region{-1};
    Vector3 position{}; // +0x20
    float heading{}, ground_offset{}; // Heading is radians, as in worker 0x02084FA0.
    std::uint8_t flags[0x18]{}; // +0x38 .. +0x4F
    float tuning{}, placement_radius{3.0f};
    std::uint64_t reserved1{};
    std::uint32_t mod_capacity{9}, mod_count{};
    std::uint32_t* mods{}; // +0x68, points at inline_mods even when count == 0.
    std::uint32_t inline_mods[9]{};
    std::uint32_t reserved2[3]{};
    Vector3 rotation{}; // +0xA0
    std::uint32_t script_hash{};
    std::int32_t source_index{-1};
    float extra_tuning{}; // +0xB8: PC worker reads this, outside PS5's 0xB0-byte request.
    std::uint32_t reserved3{};
};
static_assert(sizeof(Request) == 0xC0);
static_assert(offsetof(Request, position) == 0x20 && offsetof(Request, mods) == 0x68);
static_assert(offsetof(Request, inline_mods) == 0x70 && offsetof(Request, extra_tuning) == 0xB8);
struct Pool {
    std::uintptr_t storage{};
    std::uint32_t stride{}, capacity{}, used{}, reserved{};
    std::uintptr_t pages{};
    std::uint64_t free_head{};
    std::uintptr_t slots{};
    std::uint32_t mask{}, padding{};
};
static_assert(sizeof(Pool) == 0x38 && offsetof(Pool, slots) == 0x28);
struct Work {
    Ped ped{};
    std::uint64_t model{};
    Vector3 target{};
    float heading{};
    bool enter_when_ready{};
    bool unlock_when_ready{};
    bool postprocessing_started{};
    bool seating_requested{};
    Entity result_vehicle{};
    ULONGLONG postprocessing_started_at{};
    ULONGLONG started{}, submitted{}, next_poll{};
    std::uint32_t request_id{};
    bool tuner{};
    bool remove_tracker{};
    bool make_owned{};
    int garage_slot{-1};
    Pool pool{};
    std::vector<std::uint32_t> before;
} work;
std::atomic<bool> active{};
enum class TrackerResult : std::uint8_t {
    None, NotChecked, Absent, Detected, Removing, Removed, RemovalFailed, Unavailable
};
std::atomic<TrackerResult> last_tracker{};
std::atomic<bool> unlock_active{};
struct WarpWork {
    Ped ped{};
    Entity vehicle{};
    ULONGLONG started{};
    ULONGLONG next_attempt{};
    bool active{};
} warp_work;
std::atomic<bool> warp_pending{};
std::atomic<ULONGLONG> warp_last_request{};
bool stopping{};
struct UnlockWork {
    Ped ped{};
    Entity vehicle{};
    ULONGLONG started{};
    ULONGLONG next_check{};
} unlock_work;

// Tracker removal runs independently of spawn detection so it also serves the current vehicle.
struct TrackerJob {
    Entity vehicle{};
    bool remove{};
    int attempts{};
    ULONGLONG next{};
    ULONGLONG deadline{};
};
std::optional<TrackerJob> tracker_job;
std::atomic<bool> tracker_job_active{};

// Reads the tracker category. Prefers the engine part accessor already used for nitro
// (documented in analysis/ps5-feature-port.md); the unnamed Native 0x5F92584040AFFA8B is
// only a fallback because its signature is not documented in the handler table.
bool read_tracker(Entity vehicle, std::uint32_t& part) {
    std::uint32_t accessor{};
    const bool accessor_ok = trainer_features::read_vehicle_part(vehicle, tracker_slot, accessor);
    const bool native_ok = find_handler(get_mod_item) != nullptr;
    const auto native = native_ok ? invoke<std::uint32_t>(get_mod_item, vehicle, tracker_slot) : 0u;
    if (accessor_ok && native_ok && accessor != native)
        gta6master_log::write("Tracker readback mismatch: accessor=" + std::to_string(accessor) +
            ", native=" + std::to_string(native) + ". Using the accessor value.");
    if (accessor_ok) { part = accessor; return true; }
    if (native_ok) { part = native; return true; }
    return false;
}

void start_tracker_job(Entity vehicle, bool remove) {
    tracker_job = TrackerJob{vehicle, remove, 0, 0, GetTickCount64() + 5000};
    tracker_job_active.store(true);
    last_tracker.store(TrackerResult::NotChecked);
}

void finish_tracker_job(TrackerResult result) {
    last_tracker.store(result);
    tracker_job.reset();
    tracker_job_active.store(false);
    Text status{};
    switch (result) {
    case TrackerResult::Absent: status = Text::TrackerAbsent; break;
    case TrackerResult::Detected: status = Text::TrackerDetected; break;
    case TrackerResult::Removed: status = Text::TrackerRemoved; break;
    case TrackerResult::RemovalFailed: status = Text::TrackerRemovalFailed; break;
    case TrackerResult::Unavailable: status = Text::TrackerUnavailable; break;
    default: return;
    }
    game_features::report_status(status);
}

void tracker_tick(ULONGLONG now) {
    if (!tracker_job) return;
    auto& job = *tracker_job;
    if (!invoke<bool>(exists, job.vehicle)) { finish_tracker_job(TrackerResult::NotChecked); return; }
    if (now < job.next) return;
    std::uint32_t part{};
    if (!read_tracker(job.vehicle, part)) { finish_tracker_job(TrackerResult::Unavailable); return; }
    gta6master_log::write("Tracker slot readback item=" + std::to_string(part) +
        ", attempts=" + std::to_string(job.attempts));
    if (!part) { finish_tracker_job(job.attempts ? TrackerResult::Removed : TrackerResult::Absent); return; }
    if (!job.remove) { finish_tracker_job(TrackerResult::Detected); return; }
    if (!find_handler(remove_mod_item)) { finish_tracker_job(TrackerResult::Unavailable); return; }
    // Each attempt is followed by a delayed readback, including the last one.
    if (job.attempts >= tracker_max_attempts || now > job.deadline) {
        finish_tracker_job(TrackerResult::RemovalFailed);
        return;
    }
    invoke<void>(remove_mod_item, job.vehicle, part);
    ++job.attempts;
    job.next = now + tracker_readback_delay;
    last_tracker.store(TrackerResult::Removing);
    gta6master_log::write("Requested removal of tracker item=" + std::to_string(part) +
        ", attempt=" + std::to_string(job.attempts));
}

std::atomic<PersistResult> last_persist{PersistResult::None};

bool make_persistent(Entity vehicle) {
    if (!find_handler(set_mission_entity) || !find_handler(is_mission_entity)) {
        last_persist.store(PersistResult::Unavailable);
        return false;
    }
    const bool before = invoke<bool>(is_mission_entity, vehicle);
    if (!before) invoke<void>(set_mission_entity, vehicle, true, true);
    const bool after = invoke<bool>(is_mission_entity, vehicle);
    gta6master_log::write("Persistence: mission entity before=" + std::to_string(before) +
        ", after=" + std::to_string(after) + ", GUID low=" + std::to_string(vehicle.Low));
    last_persist.store(after ? PersistResult::Confirmed : PersistResult::NotConfirmed);
    return after;
}

// ---- Trainer garage ------------------------------------------------------------------------
std::mutex garage_mutex;
std::vector<GarageEntry> garage;              // Guarded by garage_mutex.
std::vector<Entity> garage_entities;          // Session handles, parallel to garage.
bool garage_loaded{};

std::filesystem::path garage_path() {
    wchar_t directory[MAX_PATH]{};
    const auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", directory, MAX_PATH);
    if (!length || length >= MAX_PATH) return {};
    return std::filesystem::path(directory) / L"gta6master" / L"garage.txt";
}

void load_garage_locked() {
    if (garage_loaded) return;
    garage_loaded = true;
    std::ifstream file(garage_path());
    std::string line;
    while (std::getline(file, line)) {
        const auto tab = line.find('\t');
        if (tab == std::string::npos) continue;
        try {
            const auto model = std::stoull(line.substr(0, tab));
            if (model) garage.push_back({model, line.substr(tab + 1)});
        } catch (...) {}
    }
    garage_entities.assign(garage.size(), Entity{});
}

bool save_garage_locked() {
    const auto path = garage_path();
    if (path.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream file(path, std::ios::trunc);
    for (const auto& entry : garage) file << entry.model << '\t' << entry.name << '\n';
    return static_cast<bool>(file);
}

void bind_garage_entity(int slot, Entity vehicle) {
    std::lock_guard lock(garage_mutex);
    if (slot >= 0 && static_cast<std::size_t>(slot) < garage_entities.size()) garage_entities[slot] = vehicle;
}

bool make_owned(Entity vehicle) {
    if (!find_handler(set_stolen) || !find_handler(set_owned_by_player)) return false;
    invoke<void>(set_stolen, vehicle, false);
    invoke<void>(set_owned_by_player, vehicle, true);
    gta6master_log::write("Vehicle marked as player-owned and not stolen: GUID low=" + std::to_string(vehicle.Low));
    return true;
}

template<class T> bool read(std::uintptr_t address, T& value) noexcept {
    return address && !process_memory::read(address, {reinterpret_cast<char*>(&value), sizeof(value)});
}
bool executable(std::uintptr_t rva) noexcept;
constexpr std::uintptr_t kEntityResolverRva = 0x00D35050;
constexpr std::uintptr_t kVehicleLockRecordResolverRva = 0x000F7490;

// The GUID resolver applies the target's 0xF820AAA9 Vehicle vtable check.
template<std::size_t Size>
bool code_signature_matches(std::uintptr_t rva, const std::array<std::uint8_t, Size>& signature,
    std::size_t wildcard_begin, std::size_t wildcard_end) noexcept {
    const auto base = game_image_base();
    if (!base || !executable(rva)) return false;

    std::array<std::uint8_t, Size> actual{};
    if (!read(base + rva, actual)) return false;
    for (std::size_t i = 0; i < signature.size(); ++i) {
        if (i >= wildcard_begin && i < wildcard_end) continue;
        if (actual[i] != signature[i]) return false;
    }
    return true;
}

bool vehicle_lock_accessors_match() noexcept {
    constexpr std::array<std::uint8_t, 64> lock_record_signature{
        0xB8, 0x11, 0x05, 0x00, 0x00, 0x48, 0x8D, 0x15,
        0x00, 0x00, 0x00, 0x00,
        0xC4, 0xE2, 0x78, 0xF7, 0xC1, 0x4C, 0x69, 0xC0,
        0x38, 0x02, 0x00, 0x00, 0x41, 0x8B, 0x44, 0x10,
        0x14, 0x85, 0xC0, 0x74, 0x41, 0x4C, 0x01, 0xC2,
        0x44, 0x0F, 0xB6, 0x42, 0x77, 0x41, 0x81, 0xF8,
        0xFF, 0x00, 0x00, 0x00, 0x74, 0x30, 0x81, 0xE1,
        0xFF, 0xFF, 0x01, 0x00, 0x4C, 0x8B, 0x4A, 0x20,
        0x0F, 0xAF, 0xC1, 0x44
    };
    constexpr std::array<std::uint8_t, 49> vehicle_entity_resolver_signature{
        0x56, 0x48, 0x83, 0xEC, 0x20, 0xE8, 0x00, 0x00,
        0x00, 0x00, 0x48, 0x85, 0xC0, 0x74, 0x1E, 0x48,
        0x89, 0xC6, 0x48, 0x8B, 0x00, 0xBA, 0xA9, 0xAA,
        0x20, 0xF8, 0x48, 0x89, 0xF1, 0xFF, 0x50, 0x08,
        0x84, 0xC0, 0x74, 0x09, 0x48, 0x89, 0xF0, 0x48,
        0x83, 0xC4, 0x20, 0x5E, 0xC3, 0x31, 0xF6, 0xEB, 0xF3
    };
    return code_signature_matches(kEntityResolverRva, vehicle_entity_resolver_signature, 6, 10) &&
        code_signature_matches(kVehicleLockRecordResolverRva, lock_record_signature, 8, 12);
}

std::uintptr_t vehicle_lock_record(Entity vehicle) noexcept {
    const auto base = game_image_base();
    if (!vehicle.IsValid() || !base || !vehicle_lock_accessors_match()) return 0;

    std::uintptr_t entity{};
    __try {
        entity = reinterpret_cast<std::uintptr_t (*)(const Entity*)>(base + kEntityResolverRva)(&vehicle);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }

    std::uint32_t handle{};
    if (!read(entity ? entity + 0x9C : 0, handle) || (handle & 0x3E0000) != 0x40000) return 0;
    __try {
        return reinterpret_cast<std::uintptr_t (*)(std::uint32_t)>(base + kVehicleLockRecordResolverRva)(handle);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

std::uintptr_t component_by_type(Entity guid, std::uint32_t type) noexcept {
    const auto base = game_image_base();
    if (!base) return 0;
    const auto entity = [&]() -> std::uintptr_t {
        if (!guid.IsValid() || !executable(0x007BA630)) return 0;
        __try {
            return reinterpret_cast<std::uintptr_t (*)(const Entity*)>(base + 0x007BA630)(&guid);
        } __except(EXCEPTION_EXECUTE_HANDLER) { return 0; }
    }();
    std::uint32_t handle{}, count{};
    std::uintptr_t index_table{}, data_table{};
    if (!read(entity ? entity + 0x9C : 0, handle) || (handle & 0x3E0000) != 0x40000 ||
        !read(base + 0x0ABBDFF0, index_table) || !index_table ||
        !read(base + 0x0ABBDfe4, count) || count == 0 || count > 256 || type >= count ||
        !read(base + 0x0ABBE000, data_table) || !data_table) return 0;

    const auto row = static_cast<std::uint64_t>(type) +
        static_cast<std::uint64_t>(count) * (handle & 0x1FFFF);
    if (row > (std::numeric_limits<std::uintptr_t>::max() - index_table) / sizeof(std::uint16_t)) return 0;
    std::uint16_t component_index{};
    if (!read(index_table + static_cast<std::uintptr_t>(row * sizeof(component_index)), component_index) ||
        component_index == 0xFFFF) return 0;

    const auto record = data_table + static_cast<std::uintptr_t>(type) * 16;
    std::uintptr_t page{};
    std::uint64_t stride{};
    if (!read(record, page) || !read(record + 8, stride) || !page || stride == 0 || stride > 0x100000 ||
        component_index > (std::numeric_limits<std::uintptr_t>::max() - page) / stride) return 0;
    return page + static_cast<std::uintptr_t>(component_index * stride);
}
bool vehicle_unlocked(Entity vehicle, bool& unlocked) noexcept {
    // Read the same record reached by the target lock-state Native's setter.
    const auto lock_record = vehicle_lock_record(vehicle);
    const auto engine_record = component_by_type(vehicle, 18);
    std::uint32_t lock_state{}, hotwire_flags{};
    if (!read(lock_record ? lock_record + 0xF4C : 0, lock_state) ||
        !read(engine_record ? engine_record + 0x10 : 0, hotwire_flags)) return false;
    unlocked = lock_state == 1 && (hotwire_flags & 0x3000) == 0;
    return true;
}
bool submit_vehicle_unlock(Entity vehicle) noexcept {
    bool unlocked{};
    if (!vehicle_unlocked(vehicle, unlocked)) return false;
    if (unlocked) return true;
    std::uint32_t lock_state{}, hotwire_flags{};
    const auto lock_record = vehicle_lock_record(vehicle);
    const auto engine_record = component_by_type(vehicle, 18);
    if (!read(lock_record ? lock_record + 0xF4C : 0, lock_state) ||
        !read(engine_record ? engine_record + 0x10 : 0, hotwire_flags)) return false;
    if (lock_state != 1) invoke<void>(set_vehicle_lock_state, vehicle, std::int32_t{1});
    if (hotwire_flags & 0x2000) invoke<void>(clear_vehicle_hotwire_a, vehicle, false);
    if (hotwire_flags & 0x1000) invoke<void>(clear_vehicle_hotwire_b, vehicle, false);
    return true;
}
bool executable(std::uintptr_t rva) noexcept {
    const auto base = game_image_base();
    MEMORY_BASIC_INFORMATION info{};
    return base && VirtualQuery(reinterpret_cast<void*>(base + rva), &info, sizeof(info)) &&
        info.State == MEM_COMMIT && info.AllocationBase == reinterpret_cast<void*>(base) &&
        !(info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
        (info.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}
bool finite(Vector3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool static_model(std::uint64_t model) noexcept {
    return std::any_of(std::begin(presets), std::end(presets), [model](const auto& preset) {
        return preset.model == model;
    });
}
std::string model_key_text(std::uint64_t model) {
    char text[19]{};
    sprintf_s(text, sizeof(text), "0x%016llX", static_cast<unsigned long long>(model));
    return text;
}
std::uintptr_t lookup_model_label_text(std::uint32_t label) noexcept {
    const auto base = game_image_base();
    if (!base || !label || !executable(lookup_label_rva)) return 0;
    __try {
        using LookupLabel = const char*(__fastcall*)(std::uint32_t, bool);
        const auto lookup = reinterpret_cast<LookupLabel>(base + lookup_label_rva);
        return reinterpret_cast<std::uintptr_t>(lookup(label, false));
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}
bool copy_model_label(std::uintptr_t address, std::string& label) {
    if (!address) return false;
    std::array<char, 128> bytes{};
    if (process_memory::read(address, {bytes.data(), bytes.size()})) return false;
    const auto end = std::find(bytes.begin(), bytes.end(), '\0');
    if (end == bytes.begin() || end == bytes.end()) return false;
    label.assign(bytes.begin(), end);
    return true;
}
bool begin_runtime_catalog_scan() {
    if (runtime_catalog_scan.active) return false;
    const auto base = game_image_base();
    std::uintptr_t catalog{}, storage{}, offsets{};
    std::uint32_t capacity{}, count{};
    if (!base || !executable(lookup_label_rva) ||
        !read(base + model_catalog_rva, catalog) || !catalog ||
        !read(base + model_storage_rva, storage) || !storage ||
        !read(catalog + 0x10, capacity) || !read(catalog + 0x14, count) ||
        !read(catalog + 0x18, offsets) || count > 65536 || capacity > 65536 || count > capacity ||
        (count && !offsets) || offsets > std::numeric_limits<std::uintptr_t>::max() -
            static_cast<std::uintptr_t>(count) * sizeof(std::uint32_t)) return false;

    runtime_known_models.clear();
    for (const auto& preset : presets) runtime_known_models.insert(preset.model);
    {
        std::lock_guard lock(runtime_presets_mutex);
        for (const auto& preset : runtime_presets) runtime_known_models.insert(preset.model);
    }
    runtime_catalog_scan = {catalog, storage, offsets, count, 0, 0, 0, 0, count != 0};
    if (!count) {
        runtime_catalog_pending.store(false, std::memory_order_release);
        gta6master_log::write("Runtime vehicle catalog is available but currently empty.");
        game_features::report_status(Text::RuntimeVehicleCatalogRefreshed);
        return true;
    }
    gta6master_log::write("Runtime vehicle catalog scan started. entries=" + std::to_string(count));
    return true;
}
void finish_runtime_catalog_scan(bool stable) {
    const auto accepted = runtime_catalog_scan.accepted;
    const auto rejected = runtime_catalog_scan.rejected;
    runtime_catalog_scan = {};
    runtime_catalog_pending.store(false, std::memory_order_release);
    gta6master_log::write("Runtime vehicle catalog scan " + std::string(stable ? "finished" : "stopped") +
        ". added=" + std::to_string(accepted) + ", skipped=" + std::to_string(rejected));
    game_features::report_status(stable ? Text::RuntimeVehicleCatalogRefreshed : Text::RuntimeVehicleCatalogUnavailable);
}
void runtime_catalog_tick() {
    if (!runtime_catalog_scan.active) return;
    const auto base = game_image_base();
    std::uintptr_t catalog{}, storage{}, offsets{};
    std::uint32_t count{};
    if (!base || !read(base + model_catalog_rva, catalog) || !read(base + model_storage_rva, storage) ||
        !read(runtime_catalog_scan.catalog + 0x14, count) || !read(runtime_catalog_scan.catalog + 0x18, offsets) ||
        catalog != runtime_catalog_scan.catalog || storage != runtime_catalog_scan.storage ||
        offsets != runtime_catalog_scan.offsets || count != runtime_catalog_scan.count) {
        finish_runtime_catalog_scan(false);
        return;
    }

    const auto now = GetTickCount64();
    if (now < runtime_catalog_scan.next_batch) return;
    runtime_catalog_scan.next_batch = now + 100;
    constexpr std::uint32_t entries_per_batch = 16;
    std::uint32_t processed{};
    while (runtime_catalog_scan.next_index < runtime_catalog_scan.count && processed++ < entries_per_batch) {
        const auto index = runtime_catalog_scan.next_index++;
        std::uint32_t offset{};
        if (!read(runtime_catalog_scan.offsets + static_cast<std::uintptr_t>(index) * sizeof(offset), offset) || !offset ||
            offset > std::numeric_limits<std::uintptr_t>::max() - runtime_catalog_scan.storage) {
            ++runtime_catalog_scan.rejected;
            continue;
        }

        const auto entry = runtime_catalog_scan.storage + offset;
        if (entry > std::numeric_limits<std::uintptr_t>::max() - 0x28) {
            ++runtime_catalog_scan.rejected;
            continue;
        }
        std::uint8_t ready{};
        std::uint64_t model{};
        if (!read(entry + 0x19, ready) || ready != 1 || !read(entry + 0x20, model) || !model) {
            ++runtime_catalog_scan.rejected;
            continue;
        }
        if (!runtime_known_models.insert(model).second) continue;
        if (!invoke<bool>(model_valid, model) || !invoke<bool>(model_vehicle, model)) {
            ++runtime_catalog_scan.rejected;
            continue;
        }

        std::string display_name;
        const auto label = invoke<std::uint32_t>(model_display_name, model);
        if (label) copy_model_label(lookup_model_label_text(label), display_name);
        const auto fallback_name = model_key_text(model);
        RuntimePreset discovered{model, fallback_name, display_name.empty() ? fallback_name : std::move(display_name)};
        {
            std::lock_guard lock(runtime_presets_mutex);
            runtime_presets.push_back(std::move(discovered));
        }
        ++runtime_catalog_scan.accepted;
    }
    if (runtime_catalog_scan.next_index >= runtime_catalog_scan.count) finish_runtime_catalog_scan(true);
}
bool pool(Pool& result) {
    std::uintptr_t address{};
    return read(game_image_base() + 0x0ABBE8C8, address) && read(address, result) &&
        result.storage && result.slots && result.stride == 0x100 &&
        result.capacity > 0 && result.capacity <= 16384 && result.mask == 0x1FFFF;
}
bool slots(const Pool& pool, std::vector<std::uint32_t>& result);
Entity guid(std::uintptr_t entity) noexcept;
bool collect_nearby_vehicles(float x, float y, float z, float radius, bool skip_current,
    std::vector<Entity>& result) {
    result.clear();
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
        !std::isfinite(radius) || radius < 5.0f || radius > 300.0f || !nearby_vehicle_enumeration_available())
        return false;

    Pool current{};
    std::vector<std::uint32_t> states;
    if (!pool(current) || !slots(current, states)) return false;
    const auto base = game_image_base();
    const auto ped = invoke<Ped>(get_player, std::int32_t{0});
    const auto own_vehicle = ped.IsValid() ? invoke<Entity>(current_vehicle, ped, false) : Entity{};
    const Vector3 center{x, y, z, 0.0f};
    const float radius_squared = radius * radius;
    std::vector<std::pair<float, Entity>> ordered;
    ordered.reserve(128);

    for (std::size_t i = 0; i < states.size(); ++i) {
        if ((states[i] & current.mask) == current.mask ||
            i > (std::numeric_limits<std::uintptr_t>::max() - current.storage) / current.stride ||
            i > (std::numeric_limits<std::uintptr_t>::max() - current.slots) / sizeof(std::uint32_t)) continue;
        const auto entity_address = current.storage + i * current.stride;
        std::uint8_t entity_type{};
        if (!read(entity_address + 0x30, entity_type) || entity_type != 2) continue;

        const auto vehicle = guid(entity_address);
        if (!vehicle.IsValid() || !invoke<bool>(exists, vehicle) ||
            (skip_current && ped.IsValid() && (vehicle == ped || vehicle == own_vehicle))) continue;
        const auto position = invoke<Vector3>(coordinates, vehicle, false);
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z)) continue;
        const float dx = position.x - center.x;
        const float dy = position.y - center.y;
        const float dz = position.z - center.z;
        const float distance_squared = dx * dx + dy * dy + dz * dz;
        if (distance_squared > radius_squared) continue;

        std::uint32_t state_after{};
        std::uintptr_t archetype{};
        std::uint64_t model{};
        if (!read(current.slots + i * sizeof(state_after), state_after) || state_after != states[i] ||
            !read(entity_address + 0x20, archetype) || !read(archetype ? archetype + 0x60 : 0, model) || !model ||
            !invoke<bool>(model_valid, model) || !invoke<bool>(model_vehicle, model)) continue;
        ordered.emplace_back(distance_squared, vehicle);
        if (ordered.size() == 512) break;
    }

    std::uintptr_t current_pool_address{};
    Pool current_check{};
    if (!read(base + 0x0ABBE8C8, current_pool_address) || !current_pool_address ||
        !read(current_pool_address, current_check) || current_check.storage != current.storage ||
        current_check.slots != current.slots || current_check.capacity != current.capacity) return false;

    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    result.reserve(ordered.size());
    for (const auto& [distance_squared, vehicle] : ordered) {
        (void)distance_squared;
        if (invoke<bool>(exists, vehicle)) result.push_back(vehicle);
    }
    return true;
}
bool nearest_vehicle(Entity& result, Vector3 player_position) {
    Pool current{};
    std::vector<std::uint32_t> states;
    if (!pool(current) || !slots(current, states)) return false;

    const auto base = game_image_base();
    float nearest_distance = 75.0f;
    bool found{};
    for (std::size_t i = 0; i < states.size(); ++i) {
        if ((states[i] & current.mask) == current.mask) continue;
        if (i > (std::numeric_limits<std::uintptr_t>::max() - current.storage) / current.stride ||
            i > (std::numeric_limits<std::uintptr_t>::max() - current.slots) / sizeof(std::uint32_t)) continue;
        const auto entity_address = current.storage + i * current.stride;
        std::uint8_t entity_type{};
        if (!read(entity_address + 0x30, entity_type) || entity_type != 2) continue;

        const auto vehicle = guid(entity_address);
        if (!vehicle.IsValid() || !invoke<bool>(exists, vehicle)) continue;

        const auto position = invoke<Vector3>(coordinates, vehicle, true);
        if (!finite(position)) continue;
        const auto distance = std::hypot(position.x - player_position.x,
            position.y - player_position.y, position.z - player_position.z);
        if (distance > nearest_distance) continue;

        std::uintptr_t archetype{};
        std::uint64_t model{};
        if (!read(entity_address + 0x20, archetype) ||
            !read(archetype ? archetype + 0x60 : 0, model) || !model ||
            !invoke<bool>(model_valid, model) || !invoke<bool>(model_vehicle, model) ||
            invoke<Entity>(ped_in_vehicle_seat, vehicle, std::int32_t{-1}).IsValid()) continue;

        std::uint32_t state_after{};
        if (!read(current.slots + i * sizeof(state_after), state_after) || state_after != states[i]) continue;
        std::uintptr_t catalog_address{};
        Pool current_check{};
        if (!read(base + 0x0ABBE8C8, catalog_address) || !catalog_address ||
            !read(catalog_address, current_check) || current_check.storage != current.storage ||
            current_check.slots != current.slots || current_check.capacity != current.capacity) return false;

        result = vehicle;
        nearest_distance = static_cast<float>(distance);
        found = true;
    }
    return found;
}
bool slots(const Pool& pool, std::vector<std::uint32_t>& result) {
    result.resize(pool.capacity);
    return !process_memory::read(pool.slots,
        {reinterpret_cast<char*>(result.data()), result.size() * sizeof(result[0])});
}
std::uint32_t submit(Request* request, int* status) noexcept {
    // All three callbacks are optional; no DLL code/data is retained by the game.
    alignas(16) std::array<std::uintptr_t, 12> callbacks{};
    __try {
        return reinterpret_cast<std::uint32_t (*)(Request*, const void*, int*)>(
            game_image_base() + 0x04ABE250)(request, callbacks.data(), status);
    } __except(EXCEPTION_EXECUTE_HANDLER) { *status = -1; return UINT32_MAX; }
}
Entity guid(std::uintptr_t entity) noexcept {
    Entity result{};
    __try {
        reinterpret_cast<void (*)(void*, Entity*, int)>(game_image_base() + 0x002A6520)(
            reinterpret_cast<void*>(entity), &result, 2);
    } __except(EXCEPTION_EXECUTE_HANDLER) { result = {}; }
    return result;
}
void finish(Text status) {
    if (work.model) invoke<void>(model_release, work.model);
    work = {};
    active.store(false);
    game_features::report_status(status);
}
// Returns -1 if pool changed, 0 while waiting, 1 for a unique new matching vehicle, 2 if ambiguous.
int find_result(Entity& result) {
    Pool current{};
    if (!pool(current) || current.storage != work.pool.storage || current.slots != work.pool.slots ||
        current.capacity != work.pool.capacity) return -1;
    std::vector<std::uint32_t> after;
    if (!slots(current, after)) return -1;
    int found{};
    for (std::size_t i = 0; i < after.size(); ++i) {
        if (after[i] == work.before[i] || (after[i] & current.mask) != current.mask) continue;
        const auto entity = current.storage + i * current.stride;
        std::uintptr_t archetype{};
        std::uint64_t model{};
        std::uint8_t type{};
        if (!read(entity + 0x30, type) || type != 2 || !read(entity + 0x20, archetype) ||
            !read(archetype ? archetype + 0x60 : 0, model) || model != work.model) continue;
        const auto candidate = guid(entity);
        if (!candidate.IsValid() || !invoke<bool>(exists, candidate)) continue;
        const auto position = invoke<Vector3>(coordinates, candidate, true);
        if (!finite(position) || std::hypot(position.x - work.target.x, position.y - work.target.y,
            position.z - work.target.z) > 20.0f) continue;
        std::uint32_t stable{};
        if (!read(current.slots + i * sizeof(stable), stable) || stable != after[i]) continue;
        result = candidate;
        if (++found > 1) return 2;
    }
    return found;
}
void tick_unlock() {
    if (!unlock_active.load(std::memory_order_acquire)) return;
    const auto now = GetTickCount64();
    if (now < unlock_work.next_check) return;
    unlock_work.next_check = now + 100;
    const auto ped = invoke<Ped>(get_player, 0);
    const auto vehicle = ped.IsValid() ? invoke<Entity>(current_vehicle, ped, false) : Entity{};
    if (!(ped == unlock_work.ped) || !(vehicle == unlock_work.vehicle) || !invoke<bool>(exists, vehicle)) {
        unlock_work = {};
        unlock_active.store(false, std::memory_order_release);
        game_features::report_status(Text::VehicleUnlockCancelled);
        return;
    }
    bool unlocked{};
    if (vehicle_unlocked(vehicle, unlocked) && unlocked) {
        unlock_work = {};
        unlock_active.store(false, std::memory_order_release);
        game_features::report_status(Text::VehicleUnlockConfirmed);
    } else if (now - unlock_work.started >= 2000) {
        unlock_work = {};
        unlock_active.store(false, std::memory_order_release);
        game_features::report_status(Text::VehicleUnlockUnconfirmed);
    }
}
void tick_warp() {
    if (!warp_work.active || GetTickCount64() < warp_work.next_attempt) return;
    warp_work.next_attempt = GetTickCount64() + 100;
    const auto ped = invoke<Ped>(get_player, 0);
    if (!(ped == warp_work.ped) || !invoke<bool>(exists, warp_work.ped)) {
        warp_work = {};
        warp_pending.store(false, std::memory_order_release);
        game_features::report_status(Text::WarpVehicleCancelled);
        return;
    }
    if (invoke<Entity>(current_vehicle, ped, false) == warp_work.vehicle) {
        warp_work = {};
        warp_pending.store(false, std::memory_order_release);
        game_features::report_status(Text::WarpVehicleConfirmed);
        return;
    }
    if (GetTickCount64() - warp_work.started >= 2000) {
        warp_work = {};
        warp_pending.store(false, std::memory_order_release);
        game_features::report_status(Text::WarpVehicleUnconfirmed);
    }
}
} // namespace

bool nearby_vehicles(float x, float y, float z, float radius, bool skip_current,
    std::vector<Entity>& result) {
    return collect_nearby_vehicles(x, y, z, radius, skip_current, result);
}

bool available() noexcept {
    if (!ready()) return false;
    for (auto hash : {get_player, current_vehicle, coordinates, heading, entity_model, exists,
            model_valid, model_vehicle, model_request, model_loaded, model_release, collision_request})
        if (!find_handler(hash)) return false;
    return executable(0x04ABE250) && executable(0x002A6520);
}
bool seat_available() noexcept {
    return ready() && find_handler(set_ped_into_vehicle) && find_handler(current_vehicle);
}
bool unlocked_spawn_available() noexcept {
    return ready() && find_handler(set_vehicle_lock_state) &&
        find_handler(clear_vehicle_hotwire_a) && find_handler(clear_vehicle_hotwire_b) &&
        vehicle_lock_accessors_match();
}
bool unlock_pending() noexcept { return unlock_active.load(std::memory_order_acquire); }
bool unlock_current_vehicle() {
    if (!unlocked_spawn_available() || unlock_pending()) return false;
    return game_features::queue_action(Text::VehicleUnlockQueued, [] {
        if (unlock_pending()) return Text::VehicleUnlockPending;
        const auto ped = invoke<Ped>(get_player, 0);
        if (!ped.IsValid() || !invoke<bool>(exists, ped)) return Text::LocalPlayerNotReady;
        const auto vehicle = invoke<Entity>(current_vehicle, ped, false);
        if (!vehicle.IsValid() || !invoke<bool>(exists, vehicle)) return Text::VehicleRequired;
        bool unlocked{};
        if (!vehicle_unlocked(vehicle, unlocked)) return Text::VehicleUnlockReadFailed;
        if (unlocked) return Text::VehicleUnlockConfirmed;
        if (!submit_vehicle_unlock(vehicle)) return Text::VehicleUnlockReadFailed;
        const auto now = GetTickCount64();
        unlock_work = {ped, vehicle, now, now};
        unlock_active.store(true, std::memory_order_release);
        gta6master_log::write("Current vehicle unlock request submitted. GUID low=" +
            std::to_string(vehicle.Low) + ", high=" + std::to_string(vehicle.High));
        return Text::VehicleUnlockPending;
    });
}
bool warp_nearest_available() noexcept {
    Pool current{};
    return ready() && find_handler(get_player) && find_handler(current_vehicle) &&
        find_handler(coordinates) && find_handler(exists) && find_handler(model_valid) &&
        find_handler(model_vehicle) && find_handler(ped_in_vehicle_seat) &&
        find_handler(set_ped_into_vehicle) && pool(current);
}
bool nearby_vehicle_enumeration_available() noexcept {
    Pool current{};
    return ready() && find_handler(get_player) && find_handler(current_vehicle) &&
        find_handler(coordinates) && find_handler(exists) && find_handler(model_valid) &&
        find_handler(model_vehicle) && pool(current);
}
bool warp_nearest_pending() noexcept {
    return warp_pending.load(std::memory_order_acquire);
}
bool warp_into_nearest_vehicle() {
    if (!warp_nearest_available() || warp_pending.exchange(true, std::memory_order_acq_rel)) return false;
    const auto now = GetTickCount64();
    const auto last_request = warp_last_request.load(std::memory_order_acquire);
    if (last_request && now - last_request < 1000) {
        warp_pending.store(false, std::memory_order_release);
        game_features::report_status(Text::WarpVehicleRateLimited);
        return false;
    }
    if (!game_features::queue_action(Text::WarpVehicleQueued, [] {
        if (stopping || busy() || warp_work.active) {
            warp_pending.store(false, std::memory_order_release);
            return Text::SpawnBusy;
        }
        const auto ped = invoke<Ped>(get_player, 0);
        if (!ped.IsValid() || !invoke<bool>(exists, ped)) {
            warp_pending.store(false, std::memory_order_release);
            return Text::LocalPlayerNotReady;
        }
        if (invoke<Entity>(current_vehicle, ped, false).IsValid()) {
            warp_pending.store(false, std::memory_order_release);
            return Text::WarpVehicleAlreadySeated;
        }
        const auto player_position = invoke<Vector3>(coordinates, ped, true);
        Entity vehicle{};
        if (!finite(player_position) || !nearest_vehicle(vehicle, player_position)) {
            warp_pending.store(false, std::memory_order_release);
            return Text::WarpVehicleNotFound;
        }
        const auto occupant = invoke<Entity>(ped_in_vehicle_seat, vehicle, std::int32_t{-1});
        if (occupant.IsValid() || !invoke<bool>(exists, vehicle)) {
            warp_pending.store(false, std::memory_order_release);
            return Text::WarpVehicleUnavailable;
        }
        invoke<void>(set_ped_into_vehicle, ped, vehicle, std::int32_t{-1});
        const auto submitted = GetTickCount64();
        warp_last_request.store(submitted, std::memory_order_release);
        warp_work = {ped, vehicle, submitted, submitted + 100, true};
        gta6master_log::write("Nearest-vehicle warp requested for vehicle GUID " +
            std::to_string(vehicle.Low) + ":" + std::to_string(vehicle.High) + ".");
        return Text::WarpVehiclePending;
    })) {
        warp_pending.store(false, std::memory_order_release);
        return false;
    }
    return true;
}
bool engine_condition(Entity vehicle, float& current, float& maximum) noexcept {
    current = 0.0f;
    maximum = 0.0f;
    const auto component = component_by_type(vehicle, 18);
    std::uint32_t count{};
    std::uintptr_t records{};
    if (!component || component > std::numeric_limits<std::uintptr_t>::max() - 200 ||
        !read(component + 196, count) || count == 0 || count > 16 ||
        !read(component + 200, records) || !records ||
        records > std::numeric_limits<std::uintptr_t>::max() - static_cast<std::uintptr_t>(count) * 20)
        return false;

    std::array<float, 80> values{};
    const auto bytes = static_cast<std::size_t>(count) * 20;
    if (process_memory::read(records, {reinterpret_cast<char*>(values.data()), bytes})) return false;

    // Scarlett's pair order is current at +0, maximum at +4. The PC DLL uses the reverse order.
    for (std::uint32_t i = 0; i < count; ++i) {
        // Scarlett type-18 consumers aggregate max(maximum - current, 0) from these fields.
        const float component_maximum = values[i * 5];
        const float component_current = values[i * 5 + 1];
        if (!std::isfinite(component_maximum) || !std::isfinite(component_current) ||
            component_maximum < 0.0f || component_current < 0.0f) return false;
        maximum += component_maximum;
        current += component_current;
    }
    if (!std::isfinite(maximum) || !std::isfinite(current) || maximum <= 0.0f) {
        current = 0.0f;
        maximum = 0.0f;
        return false;
    }
    return true;
}
bool postprocess_complete(Entity vehicle, Ped ped, bool unlock_requested, bool seat_requested,
    ULONGLONG started, bool& successful) {
    bool complete = true;
    if (unlock_requested) {
        bool unlocked{};
        if (!vehicle_unlocked(vehicle, unlocked) || !unlocked) complete = false;
    }
    if (seat_requested && !(invoke<Entity>(current_vehicle, ped, false) == vehicle)) complete = false;
    if (complete) {
        successful = true;
        return true;
    }
    if (GetTickCount64() - started < 2000) return false;
    successful = false;
    return true;
}
bool busy() noexcept { return active.load(); }
std::size_t preset_count() {
    std::lock_guard lock(runtime_presets_mutex);
    return std::size(presets) + runtime_presets.size() + 1;
}
const char* preset_name(std::size_t index, i18n::Language language) {
    if (index == 0) return i18n::utf8(language, Text::SpawnCurrentModelName);
    if (index <= std::size(presets)) return presets[index - 1].display_name;
    std::lock_guard lock(runtime_presets_mutex);
    const auto dynamic_index = index - std::size(presets) - 1;
    return dynamic_index < runtime_presets.size() ? runtime_presets[dynamic_index].display_name.c_str() :
        i18n::utf8(language, Text::SpawnCurrentModelName);
}
const char* preset_internal_name(std::size_t index) {
    if (index == 0) return "";
    if (index <= std::size(presets)) return presets[index - 1].internal_name;
    std::lock_guard lock(runtime_presets_mutex);
    const auto dynamic_index = index - std::size(presets) - 1;
    return dynamic_index < runtime_presets.size() ? runtime_presets[dynamic_index].internal_name.c_str() : "";
}
std::size_t preset_category(std::size_t index) noexcept {
    if (index > 0 && index <= std::size(presets)) return presets[index - 1].category;
    return std::size(categories) - 1;
}
bool preset_matches(std::size_t index, std::string_view search) {
    if (index == 0) return false;
    if (index <= std::size(presets)) {
        return search.empty() || contains(presets[index - 1].display_name, search) ||
            contains(presets[index - 1].internal_name, search);
    }
    std::lock_guard lock(runtime_presets_mutex);
    const auto dynamic_index = index - std::size(presets) - 1;
    if (dynamic_index >= runtime_presets.size()) return false;
    const auto& preset = runtime_presets[dynamic_index];
    return search.empty() || contains(preset.display_name, search) || contains(preset.internal_name, search);
}
std::size_t category_count() noexcept { return std::size(categories); }
Text category_name(std::size_t category) noexcept {
    return categories[category < std::size(categories) ? category : std::size(categories) - 1];
}
bool runtime_catalog_available() noexcept {
    return ready() && find_handler(model_valid) && find_handler(model_vehicle) &&
        find_handler(model_display_name) && executable(lookup_label_rva);
}
bool runtime_catalog_refresh_pending() noexcept {
    return runtime_catalog_pending.load(std::memory_order_acquire);
}
std::size_t runtime_catalog_count() {
    std::lock_guard lock(runtime_presets_mutex);
    return runtime_presets.size();
}
bool refresh_runtime_catalog() {
    if (!runtime_catalog_available() || runtime_catalog_pending.exchange(true, std::memory_order_acq_rel)) return false;
    if (!game_features::queue_action(Text::ActionQueued, [] {
        if (!begin_runtime_catalog_scan()) {
            runtime_catalog_pending.store(false, std::memory_order_release);
            return Text::RuntimeVehicleCatalogUnavailable;
        }
        if (!runtime_catalog_pending.load(std::memory_order_acquire)) return Text::RuntimeVehicleCatalogRefreshed;
        return Text::RuntimeVehicleCatalogPending;
    })) {
        runtime_catalog_pending.store(false, std::memory_order_release);
        return false;
    }
    return true;
}
bool collect_nearby_vehicle_models_available() noexcept {
    return available() && nearby_vehicle_enumeration_available() && !busy() &&
        !runtime_catalog_pending.load(std::memory_order_acquire);
}
bool collect_nearby_vehicle_models() {
    if (!collect_nearby_vehicle_models_available()) return false;
    return game_features::queue_action(Text::ActionQueued, [] {
        const auto ped = invoke<Ped>(get_player, 0);
        if (!ped.IsValid() || !invoke<bool>(exists, ped)) return Text::LocalPlayerNotReady;
        const auto position = invoke<Vector3>(coordinates, ped, true);
        std::vector<Entity> vehicles;
        if (!finite(position) || !nearby_vehicles(position.x, position.y, position.z,
                150.0f, false, vehicles)) return Text::ActionFailed;

        for (const auto& preset : presets) runtime_known_models.insert(preset.model);
        {
            std::lock_guard lock(runtime_presets_mutex);
            for (const auto& preset : runtime_presets) runtime_known_models.insert(preset.model);
        }

        std::vector<RuntimePreset> discovered;
        discovered.reserve(vehicles.size());
        for (const auto vehicle : vehicles) {
            if (!invoke<bool>(exists, vehicle)) continue;
            const auto model = invoke<std::uint64_t>(entity_model, vehicle);
            if (!model || !runtime_known_models.insert(model).second) continue;
            auto key = model_key_text(model);
            discovered.push_back({model, key, std::move(key)});
        }
        const auto added = discovered.size();
        if (added) {
            std::lock_guard lock(runtime_presets_mutex);
            for (auto& preset : discovered) runtime_presets.push_back(std::move(preset));
        }
        gta6master_log::write("Nearby vehicle model collection finished. added=" +
            std::to_string(added) + ", total runtime models=" + std::to_string(runtime_catalog_count()));
        return Text::RuntimeVehicleCatalogRefreshed;
    });
}
const char* tracker_status(i18n::Language language) noexcept {
    Text message{};
    switch (last_tracker.load()) {
    case TrackerResult::NotChecked: message = Text::TrackerNotChecked; break;
    case TrackerResult::Absent: message = Text::TrackerAbsent; break;
    case TrackerResult::Detected: message = Text::TrackerDetected; break;
    case TrackerResult::Removing: message = Text::TrackerRemoving; break;
    case TrackerResult::Removed: message = Text::TrackerRemoved; break;
    case TrackerResult::RemovalFailed: message = Text::TrackerRemovalFailed; break;
    case TrackerResult::Unavailable: message = Text::TrackerUnavailable; break;
    default: return nullptr;
    }
    return i18n::utf8(language, message);
}
// Script thread only.
static Text begin_spawn(std::uint64_t model, float distance, bool tuner, bool remove_tracker, bool owned, int garage_slot,
    bool enter_when_ready = false, bool unlock_when_ready = false) {
    if (stopping || busy()) return Text::SpawnBusy;
    const auto ped = invoke<Ped>(get_player, 0);
    if (!ped.IsValid() || !invoke<bool>(exists, ped)) return Text::LocalPlayerNotReady;
    if (!model) {
        const auto vehicle = invoke<Entity>(current_vehicle, ped, false);
        if (!vehicle.IsValid()) return Text::VehicleRequired;
        model = invoke<std::uint64_t>(entity_model, vehicle);
    }
    if (!model || !invoke<bool>(model_valid, model) || !invoke<bool>(model_vehicle, model))
        return Text::SpawnInvalidModel;
    const auto position = invoke<Vector3>(coordinates, ped, true);
    const auto angle = invoke<float>(heading, ped);
    if (!finite(position) || !std::isfinite(angle)) return Text::ActionFailed;
    work = {};
    work.ped = ped;
    work.model = model;
    work.heading = angle;
    work.target = {position.x - std::sin(angle) * distance,
        position.y + std::cos(angle) * distance, position.z + 1.0f};
    work.started = GetTickCount64();
    work.tuner = tuner;
    work.remove_tracker = remove_tracker;
    work.make_owned = owned;
    work.garage_slot = garage_slot;
    work.enter_when_ready = enter_when_ready;
    work.unlock_when_ready = unlock_when_ready;
    last_tracker.store(TrackerResult::None);
    active.store(true);
    invoke<void>(model_request, model);
    gta6master_log::write("Vehicle model requested: " + std::to_string(model));
    return Text::SpawnLoading;
}

bool spawn(std::size_t preset, float distance, bool tuner, bool remove_tracker, bool owned,
    bool enter_when_ready, bool unlock_when_ready) {
    if (!available() || busy() || (enter_when_ready && !seat_available()) ||
        (unlock_when_ready && !unlocked_spawn_available()) ||
        preset >= preset_count() || !std::isfinite(distance)) return false;
    distance = std::clamp(distance, 5.0f, 30.0f);
    std::uint64_t model{};
    if (preset > 0) {
        if (preset <= std::size(presets)) {
            model = presets[preset - 1].model;
        } else {
            std::lock_guard lock(runtime_presets_mutex);
            const auto dynamic_index = preset - std::size(presets) - 1;
            if (dynamic_index < runtime_presets.size()) model = runtime_presets[dynamic_index].model;
        }
        if (!model) return false;
    }
    tuner = tuner && std::string_view(preset_internal_name(preset)) == "vitello";
    return game_features::queue_action(Text::ActionQueued, [=] {
        return begin_spawn(model, distance, tuner, remove_tracker, owned, -1, enter_when_ready, unlock_when_ready);
    });
}
void tick() {
    if (stopping) return;
    runtime_catalog_tick();
    tick_unlock();
    tick_warp();
    const auto now = GetTickCount64();
    tracker_tick(now);
    if (!busy()) return;
    if (!(invoke<Ped>(get_player, 0) == work.ped) || !invoke<bool>(exists, work.ped)) {
        finish(work.submitted ? Text::SpawnStoppedAfterSubmit : Text::SpawnCancelled); return;
    }
    if (now - work.started > 20000) {
        finish(work.submitted ? Text::SpawnUnconfirmed : Text::SpawnLoadTimeout); return;
    }
    if (now < work.next_poll) return;
    work.next_poll = now + 100;
    invoke<void>(collision_request, work.target);
    if (!work.submitted) {
        if (!invoke<bool>(model_loaded, work.model)) return;
        if (!pool(work.pool) || !slots(work.pool, work.before)) { finish(Text::SpawnPoolUnavailable); return; }
        Request request{};
        request.model = work.model;
        request.position = work.target;
        request.heading = work.heading;
        request.mods = request.inline_mods;
        if (work.tuner) {
            request.inline_mods[0] = 0xFACCDDEB;
            request.mod_count = 1;
        }
        request.flags[0x3A - 0x38] = 1;
        request.flags[0x45 - 0x38] = 1;
        int status{};
        const auto id = submit(&request, &status);
        if (status == 1 && id == UINT32_MAX) { work.next_poll = now + 250; return; }
        gta6master_log::write("Vehicle create request=" + std::to_string(id) + ", status=" + std::to_string(status));
        if (status != 5 || id == UINT32_MAX) { finish(Text::SpawnRejected); return; }
        work.request_id = id;
        work.submitted = now;
        game_features::report_status(Text::SpawnSubmitted);
        return; // Never submit again after the game accepts this request.
    }
    if (work.postprocessing_started) {
        bool successful{};
        if (postprocess_complete(work.result_vehicle, work.ped, work.unlock_when_ready,
                work.enter_when_ready, work.postprocessing_started_at, successful)) {
            if (successful) {
                gta6master_log::write("Spawn options confirmed. vehicle low=" +
                    std::to_string(work.result_vehicle.Low) + ", high=" +
                    std::to_string(work.result_vehicle.High) + ", unlocked=" +
                    (work.unlock_when_ready ? "yes" : "not requested") + ", seated=" +
                    (work.enter_when_ready ? "yes" : "not requested"));
                finish(Text::SpawnPostprocessApplied);
            } else {
                gta6master_log::write("Spawned vehicle was detected, but one or more requested options could not be confirmed.");
                finish(Text::SpawnPostprocessUnconfirmed);
            }
        }
        return;
    }
    Entity result{};
    const auto match = find_result(result);
    if (match < 0) finish(Text::SpawnStoppedAfterSubmit);
    else if (match > 1) {
        gta6master_log::write("Multiple new matching vehicles near destination for request " +
            std::to_string(work.request_id) + "; result attribution is ambiguous.");
        finish(Text::SpawnAmbiguous);
    }
    else if (match == 1) {
        if (work.make_owned && !make_owned(result))
            gta6master_log::write("Vehicle ownership flags are unavailable in this game build.");
        if (work.make_owned) make_persistent(result);
        bind_garage_entity(work.garage_slot, result);
        start_tracker_job(result, work.remove_tracker);
        gta6master_log::write("New matching vehicle detected for request " + std::to_string(work.request_id) +
            ": GUID low=" + std::to_string(result.Low) + ", high=" + std::to_string(result.High));
        if (!work.enter_when_ready && !work.unlock_when_ready) {
            finish(Text::SpawnDetected);
        } else {
            work.result_vehicle = result;
            work.postprocessing_started = true;
            work.postprocessing_started_at = now;
            if (work.unlock_when_ready) {
                if (!submit_vehicle_unlock(result))
                    gta6master_log::write("Could not read vehicle lock and hotwire state before unlock request.");
            }
            if (work.enter_when_ready) {
                if (find_handler(set_ped_into_vehicle)) {
                    invoke<void>(set_ped_into_vehicle, work.ped, result, std::int32_t{-1});
                    work.seating_requested = true;
                } else {
                    gta6master_log::write("SET_PED_INTO_VEHICLE handler disappeared before seating request.");
                }
            }
            game_features::report_status(Text::SpawnPostprocessPending);
        }
    }
}
bool cancel() {
    if (!ready() || !busy()) return false;
    return queue([] { if (busy()) finish(work.submitted ? Text::SpawnStoppedAfterSubmit : Text::SpawnCancelled); });
}
bool tracker_tools_available() noexcept {
    return available() && (find_handler(get_mod_item) || executable(0x01244DC0)) && find_handler(remove_mod_item);
}
bool remove_current_tracker() {
    if (!tracker_tools_available() || tracker_job_active.load()) return false;
    return game_features::queue_action(Text::ActionQueued, [] {
        const auto ped = invoke<Ped>(get_player, 0);
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        const auto vehicle = invoke<Entity>(current_vehicle, ped, false);
        if (!vehicle.IsValid()) return Text::VehicleRequired;
        start_tracker_job(vehicle, true);
        return Text::TrackerRemoving;
    });
}
bool ownership_available() noexcept {
    return ready() && find_handler(get_player) && find_handler(current_vehicle) &&
        find_handler(set_stolen) && find_handler(set_owned_by_player);
}
bool make_current_vehicle_owned() {
    if (!ownership_available()) return false;
    return game_features::queue_action(Text::ActionQueued, [] {
        const auto ped = invoke<Ped>(get_player, 0);
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        const auto vehicle = invoke<Entity>(current_vehicle, ped, false);
        if (!vehicle.IsValid()) return Text::VehicleRequired;
        return make_owned(vehicle) ? Text::VehicleOwned : Text::ActionFailed;
    });
}
bool persistence_available() noexcept {
    return ready() && find_handler(set_mission_entity) && find_handler(is_mission_entity) &&
        find_handler(get_player) && find_handler(current_vehicle);
}
PersistResult last_persistence() noexcept { return last_persist.load(); }
bool make_current_vehicle_persistent() {
    if (!persistence_available()) return false;
    return game_features::queue_action(Text::ActionQueued, [] {
        const auto ped = invoke<Ped>(get_player, 0);
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        const auto vehicle = invoke<Entity>(current_vehicle, ped, false);
        if (!vehicle.IsValid()) return Text::VehicleRequired;
        return make_persistent(vehicle) ? Text::VehiclePersistent : Text::VehiclePersistenceFailed;
    });
}

std::vector<GarageEntry> garage_entries() {
    std::lock_guard lock(garage_mutex);
    load_garage_locked();
    return garage;
}
bool garage_save_current(std::string name) {
    if (!available()) return false;
    return game_features::queue_action(Text::ActionQueued, [name = std::move(name)]() mutable {
        const auto ped = invoke<Ped>(get_player, 0);
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        const auto vehicle = invoke<Entity>(current_vehicle, ped, false);
        if (!vehicle.IsValid()) return Text::VehicleRequired;
        const auto model = invoke<std::uint64_t>(entity_model, vehicle);
        if (!model) return Text::ActionFailed;
        if (name.empty() || name.find_first_not_of(" \t") == std::string::npos) {
            name = "Vehicle " + std::to_string(model);
            for (const auto& preset : presets)
                if (preset.model == model) { name = preset.display_name; break; }
        }
        for (auto& c : name) if (c == '\t' || c == '\r' || c == '\n') c = ' ';
        make_owned(vehicle);
        make_persistent(vehicle);
        std::lock_guard lock(garage_mutex);
        load_garage_locked();
        garage.push_back({model, name});
        garage_entities.push_back(vehicle);
        return save_garage_locked() ? Text::GarageSaved : Text::GarageFileFailed;
    });
}
bool garage_remove(std::size_t index) {
    std::lock_guard lock(garage_mutex);
    load_garage_locked();
    if (index >= garage.size()) return false;
    garage.erase(garage.begin() + static_cast<std::ptrdiff_t>(index));
    garage_entities.erase(garage_entities.begin() + static_cast<std::ptrdiff_t>(index));
    const bool saved = save_garage_locked();
    game_features::report_status(saved ? Text::GarageRemoved : Text::GarageFileFailed);
    return saved;
}
bool garage_deliver(std::size_t index, float distance) {
    if (!available() || busy() || !std::isfinite(distance)) return false;
    distance = std::clamp(distance, 5.0f, 30.0f);
    return game_features::queue_action(Text::ActionQueued, [index, distance] {
        GarageEntry entry{};
        Entity existing{};
        {
            std::lock_guard lock(garage_mutex);
            load_garage_locked();
            if (index >= garage.size()) return Text::ActionFailed;
            entry = garage[index];
            existing = garage_entities[index];
        }
        // The original vehicle still exists in this session: bring it instead of creating a copy.
        if (existing.IsValid() && invoke<bool>(exists, existing) &&
            invoke<std::uint64_t>(entity_model, existing) == entry.model) {
            const auto ped = invoke<Ped>(get_player, 0);
            if (!ped.IsValid()) return Text::LocalPlayerNotReady;
            if (invoke<Entity>(current_vehicle, ped, false) == existing) return Text::GarageAlreadyInside;
            const auto position = invoke<Vector3>(coordinates, ped, true);
            const auto angle = invoke<float>(heading, ped);
            if (!finite(position) || !std::isfinite(angle)) return Text::ActionFailed;
            const Vector3 target{position.x - std::sin(angle) * distance,
                position.y + std::cos(angle) * distance, position.z + 0.5f};
            invoke<void>(move_entity, existing, target, angle, false, std::int32_t{0}, 0.0f);
            make_owned(existing);
            make_persistent(existing);
            gta6master_log::write("Garage vehicle moved to the player: " + entry.name);
            return Text::GarageDelivered;
        }
        return begin_spawn(entry.model, distance, false, true, true, static_cast<int>(index));
    });
}

bool dump_parts() {
    if (!ready()) return false;
    return game_features::queue_action(Text::ActionQueued, [] {
        const auto ped = invoke<Ped>(get_player, 0);
        const auto vehicle = ped.IsValid() ? invoke<Entity>(current_vehicle, ped, false) : Entity{};
        const auto path = garage_path().parent_path() / L"parts-dump.txt";
        return trainer_features::dump_vehicle_parts(vehicle, path) ? Text::PartsDumpSaved : Text::PartsDumpFailed;
    });
}

void shutdown() {
    tracker_job.reset();
    tracker_job_active.store(false);
    stopping = true;
    runtime_catalog_scan = {};
    runtime_catalog_pending.store(false, std::memory_order_release);
    unlock_work = {};
    unlock_active.store(false, std::memory_order_release);
    warp_work = {};
    warp_pending.store(false, std::memory_order_release);
    if (busy()) finish(work.submitted ? Text::SpawnStoppedAfterSubmit : Text::SpawnCancelled);
}
} // namespace vehicle_spawn

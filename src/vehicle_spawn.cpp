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
#include <string>
#include <vector>

namespace vehicle_spawn {
namespace {
using namespace native_invoker;
using i18n::Text;
using trainer_features::Vector3;
constexpr std::uint64_t get_player = 0x2DFE46C8D8A0DAA1, current_vehicle = 0xE5D157829F6B52FE;
constexpr std::uint64_t coordinates = 0x6C660BB25792A0F9, heading = 0x91D0AAF83DCF226A;
constexpr std::uint64_t entity_model = 0x6DEF2C9A2589560C, exists = 0xD1F0E9882BD42914;
constexpr std::uint64_t model_valid = 0xF848F103C6D37271, model_vehicle = 0xD21824F5CAB09D98;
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
bool stopping{};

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
bool executable(std::uintptr_t rva) noexcept {
    const auto base = game_image_base();
    MEMORY_BASIC_INFORMATION info{};
    return base && VirtualQuery(reinterpret_cast<void*>(base + rva), &info, sizeof(info)) &&
        info.State == MEM_COMMIT && info.AllocationBase == reinterpret_cast<void*>(base) &&
        !(info.Protect & (PAGE_GUARD | PAGE_NOACCESS)) &&
        (info.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}
bool finite(Vector3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool pool(Pool& result) {
    std::uintptr_t address{};
    return read(game_image_base() + 0x0ABBE8C8, address) && read(address, result) &&
        result.storage && result.slots && result.stride == 0x100 &&
        result.capacity > 0 && result.capacity <= 16384 && result.mask == 0x1FFFF;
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
} // namespace

bool available() noexcept {
    if (!ready()) return false;
    for (auto hash : {get_player, current_vehicle, coordinates, heading, entity_model, exists,
            model_valid, model_vehicle, model_request, model_loaded, model_release, collision_request})
        if (!find_handler(hash)) return false;
    return executable(0x04ABE250) && executable(0x002A6520);
}
bool busy() noexcept { return active.load(); }
std::size_t preset_count() noexcept { return std::size(presets) + 1; }
const char* preset_name(std::size_t index, i18n::Language language) noexcept {
    return index > 0 && index < preset_count() ? presets[index - 1].display_name :
        i18n::utf8(language, Text::SpawnCurrentModelName);
}
const char* preset_internal_name(std::size_t index) noexcept {
    return index > 0 && index < preset_count() ? presets[index - 1].internal_name : "";
}
std::size_t preset_category(std::size_t index) noexcept {
    return index > 0 && index < preset_count() ? presets[index - 1].category : std::size(categories) - 1;
}
bool preset_matches(std::size_t index, std::string_view search) noexcept {
    if (index == 0 || index >= preset_count()) return false;
    return search.empty() || contains(presets[index - 1].display_name, search) ||
        contains(presets[index - 1].internal_name, search);
}
std::size_t category_count() noexcept { return std::size(categories); }
Text category_name(std::size_t category) noexcept {
    return categories[category < std::size(categories) ? category : std::size(categories) - 1];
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
static Text begin_spawn(std::uint64_t model, float distance, bool tuner, bool remove_tracker, bool owned, int garage_slot) {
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
    last_tracker.store(TrackerResult::None);
    active.store(true);
    invoke<void>(model_request, model);
    gta6master_log::write("Vehicle model requested: " + std::to_string(model));
    return Text::SpawnLoading;
}

bool spawn(std::size_t preset, float distance, bool tuner, bool remove_tracker, bool owned) {
    if (!available() || busy() || preset >= preset_count() || !std::isfinite(distance)) return false;
    distance = std::clamp(distance, 5.0f, 30.0f);
    const auto model = preset ? presets[preset - 1].model : std::uint64_t{};
    tuner = tuner && std::string_view(preset_internal_name(preset)) == "vitello";
    return game_features::queue_action(Text::ActionQueued, [=] {
        return begin_spawn(model, distance, tuner, remove_tracker, owned, -1);
    });
}
void tick() {
    if (stopping) return;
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
        finish(Text::SpawnDetected);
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
    if (busy()) finish(work.submitted ? Text::SpawnStoppedAfterSubmit : Text::SpawnCancelled);
}
} // namespace vehicle_spawn

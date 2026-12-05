#include "character_features.hpp"

#include "game_features.hpp"
#include "i18n.hpp"
#include "logger.hpp"
#include "native_invoker.hpp"
#include "trainer_features.hpp"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace character_features {
namespace {

using native_invoker::Entity;
using native_invoker::Ped;
using native_invoker::find_handler;
using native_invoker::invoke;
using trainer_features::Vector3;
using i18n::Text;

// ---------------------------------------------------------------------------------------------
// Natives (ids as Z-ROX's command table and the NativeDB give them for this build)
// ---------------------------------------------------------------------------------------------
constexpr std::uint64_t kGetPlayerPed = 0x2DFE46C8D8A0DAA1;
constexpr std::uint64_t kDoesEntityExist = 0xD1F0E9882BD42914;
constexpr std::uint64_t kGetVehiclePedIsUsing = 0xE5D157829F6B52FE;
constexpr std::uint64_t kGetEntityCoords = 0x6C660BB25792A0F9;
constexpr std::uint64_t kSetEntityCoords = 0xF9F5FD94F97BC258;
constexpr std::uint64_t kGetEntityHeading = 0x91D0AAF83DCF226A;
constexpr std::uint64_t kSetEntityHeading = 0xBA3B9AE430D463F9;
constexpr std::uint64_t kSecondaryPlayerPed = 0xDA47D31E9BE29968;
constexpr std::uint64_t kChangePlayerPed = 0x0AB768C90340657C;   // (u8 player, ped, bool, bool, bool) -> bool
constexpr std::uint64_t kOutfitCreate = 0xF3C87E2F9F2FF6B1;      // () -> u32
constexpr std::uint64_t kOutfitRelease = 0x8D7FC24751107432;     // (u32)
constexpr std::uint64_t kOutfitCapturePed = 0xB50C7619AE6B8700;  // (ped, u32) -> bool
constexpr std::uint64_t kOutfitAddItem = 0x702229C7017811F7;     // (u32, u64 hash | variant << 32) -> bool
constexpr std::uint64_t kOutfitRemoveItem = 0x015459341C6A1F83;  // (u32, u32 hash) -> bool
constexpr std::uint64_t kOutfitRequestId = 0xAFA09F8BEEEE7FB7;   // (u32) -> 12 bytes in 2 cells
constexpr std::uint64_t kOutfitRequestLoaded = 0xFCB8DFE9665755DB; // (request id) -> bool
constexpr std::uint64_t kPedApplyOutfit = 0x33E80177B03DA5B6;    // (ped, request id, bool) -> bool
constexpr std::uint64_t kPedStripItem = 0xD91AA37E72B91618;      // (ped, u32 hash)

// Story characters (64-bit model hashes, Z-ROX).
constexpr std::uint64_t kModels[]{0xFBF1DAE41545B75DULL, 0x6B13B6B43F959856ULL, 0x95460BFDB3907738ULL};
constexpr std::uint32_t kItemTypeWeapon = 0xE68A4A98;
constexpr std::uint32_t kItemTypeHair = 0xB9B40A57;
constexpr float kSide = 1.5f;
constexpr ULONGLONG kTimeout = 10000;

// ---------------------------------------------------------------------------------------------
// Engine functions: each is called only if its first bytes match what Z-ROX verified.
// ---------------------------------------------------------------------------------------------
struct Site {
    std::uintptr_t rva;
    std::uint8_t bytes[16];
    std::size_t size;
};
constexpr Site kArchetypeFromHash{0x000BF810, {0x56, 0x57, 0x55, 0x53, 0x48, 0x85, 0xc9, 0x74, 0x4b}, 9};
constexpr Site kHasModelLoaded{0x04F16110, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xec, 0x28}, 16};
constexpr Site kModelRequest{0x007A0F90, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xec, 0x38}, 16};
constexpr Site kModelRequestLoaded{0x051E7FF0, {0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce, 0xe8}, 9};
constexpr Site kModelRequestRelease{0x052D56F0, {0x56, 0x48, 0x83, 0xec, 0x20, 0x0f, 0xb7, 0x01, 0xa9}, 9};
constexpr Site kPedParamsInit{0x009AC2E0, {0x56, 0x57, 0x48, 0x83, 0xec, 0x38, 0xc5, 0xf8, 0x29, 0x74, 0x24, 0x20, 0x31, 0xff}, 14};
constexpr Site kCreatePed{0x03B6A750, {0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x30, 0x80, 0x79, 0x08, 0x22}, 11};
constexpr Site kPedPostCreate{0x0128AC60, {0x56, 0x53, 0x48, 0x83, 0xec, 0x58, 0x44, 0x89, 0xc3}, 9};
constexpr Site kStreamingRefRelease{0x050CB0E0, {0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xec, 0x28}, 16};
constexpr Site kEntityToHandle{0x002A6520, {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x38, 0xc5, 0xf8, 0x57, 0xc0, 0x48, 0x89, 0xd6}, 16};
constexpr Site kHandleToEntity{0x00350170, {0x56, 0x48, 0x83, 0xec, 0x20, 0xe8, 0x56, 0x71, 0x0e, 0x00}, 10};
constexpr Site kPedDelete{0x0124D700, {0x56, 0x48, 0x83, 0xec, 0x20, 0x48, 0x89, 0xce, 0x48, 0x85, 0xc9, 0x74, 0x08}, 13};
constexpr Site kLockEnter{0x00004B40, {0x41, 0x57, 0x41, 0x56, 0x56, 0x57, 0x55, 0x53, 0x48, 0x83, 0xec, 0x28, 0x8b, 0x69, 0x1c}, 15};
constexpr Site kLockLeave{0x04D9DAB0, {0x48, 0x8b, 0x01, 0xff, 0x49, 0x10, 0x75, 0x2a}, 8};
constexpr Site kOutfitLookup{0x02772490, {0x0f, 0xb7, 0xc1, 0x3b, 0x05, 0x3b, 0x10, 0x13, 0x05, 0x73, 0x21}, 11};
constexpr Site kOutfitRequest{0x027993D0, {0x41, 0x56, 0x56, 0x57, 0x53, 0x48, 0x81, 0xec, 0x98, 0x00, 0x00, 0x00, 0x89, 0xce}, 14};
constexpr Site kItemDefFind{0x00B1ED80, {0x56, 0x57, 0x48, 0x83, 0xec, 0x28, 0x89, 0xd6, 0x48, 0x89, 0xcf, 0xe8}, 12};
constexpr Site kItemDefNameLabel{0x03061EF0, {0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x20, 0x44, 0x89, 0xc3, 0x48, 0x89, 0xd7, 0x89, 0xce, 0x89}, 16};
constexpr Site kTextGetString{0x010FBF80, {0x48, 0x83, 0xec, 0x28, 0x41, 0x89, 0xd0, 0x89, 0xca, 0x48, 0x8d, 0x4c, 0x24, 0x20}, 14};

// Data globals.
constexpr std::uintptr_t kLocalPlayerPed = 0x0AB56E38;
constexpr std::uintptr_t kModelRequestDefaults = 0x0AAEB6EC;
constexpr std::uintptr_t kOutfitLock = 0x07895AB8;
constexpr std::uintptr_t kItemDefRegistry = 0x0ABB75A0;

// Ped creation params (the game's block is 0x170 bytes).
constexpr std::size_t kParamsSize = 0x400;
constexpr std::size_t kParamsRelease = 0x110, kParamsReleaseSlot = 0x10, kParamsRef = 0x130;

std::uintptr_t base() noexcept { return native_invoker::game_image_base(); }

bool readable(std::uintptr_t address, std::size_t size) noexcept {
    MEMORY_BASIC_INFORMATION info{};
    if (address < 0x10000 || !VirtualQuery(reinterpret_cast<void*>(address), &info, sizeof(info))) return false;
    if (info.State != MEM_COMMIT || (info.Protect & (PAGE_GUARD | PAGE_NOACCESS))) return false;
    return address + size <= reinterpret_cast<std::uintptr_t>(info.BaseAddress) + info.RegionSize;
}

template<typename T>
bool read(std::uintptr_t address, T& out) noexcept {
    if (!readable(address, sizeof(T))) return false;
    std::memcpy(&out, reinterpret_cast<const void*>(address), sizeof(T));
    return true;
}

bool check_site(const Site& site) noexcept {
    const auto image = base();
    if (!image || !readable(image + site.rva, site.size)) return false;
    return std::memcmp(reinterpret_cast<const void*>(image + site.rva), site.bytes, site.size) == 0;
}

bool sites_ok() noexcept {
    static std::atomic<int> cached{-1};
    const int known = cached.load();
    if (known >= 0) return known == 1;
    if (!base()) return false;
    bool ok = true;
    for (const Site* site : {&kArchetypeFromHash, &kHasModelLoaded, &kModelRequest, &kModelRequestLoaded,
            &kModelRequestRelease, &kPedParamsInit, &kCreatePed, &kPedPostCreate, &kStreamingRefRelease,
            &kEntityToHandle, &kHandleToEntity, &kPedDelete, &kLockEnter, &kLockLeave, &kOutfitLookup,
            &kOutfitRequest, &kItemDefFind, &kItemDefNameLabel, &kTextGetString}) {
        if (!check_site(*site)) {
            char line[96];
            std::snprintf(line, sizeof(line), "Character: engine function at +0x%08llX does not match this build.",
                static_cast<unsigned long long>(site->rva));
            gta6master_log::write(line);
            ok = false;
        }
    }
    cached.store(ok ? 1 : 0);
    return ok;
}

template<typename F>
F fn(const Site& site) noexcept { return reinterpret_cast<F>(base() + site.rva); }

// --- Entities and models ----------------------------------------------------------------------

std::uintptr_t local_ped() noexcept {
    std::uintptr_t ped{};
    return read(base() + kLocalPlayerPed, ped) ? ped : 0;
}

Entity handle_of(std::uintptr_t entity) noexcept {
    alignas(16) std::uint64_t words[2]{};
    __try {
        fn<void (*)(std::uintptr_t, std::uint64_t*, int)>(kEntityToHandle)(entity, words, 2);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return {}; }
    return Entity{words[0], words[1]};
}

std::uintptr_t entity_of(Entity handle) noexcept {
    if (!handle.IsValid()) return 0;
    alignas(16) Entity copy = handle;
    __try {
        return fn<std::uintptr_t (*)(Entity*)>(kHandleToEntity)(&copy);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

std::uint64_t model_of(std::uintptr_t entity) noexcept {
    std::uintptr_t archetype{};
    std::uint64_t hash{};
    return entity && read(entity + 0x20, archetype) && read(archetype + 0x60, hash) ? hash : 0;
}

struct ModelInfo {
    std::uint32_t id{};
    std::uint8_t kind{};
};

std::optional<ModelInfo> lookup_model(std::uint64_t hash) noexcept {
    std::uint32_t id = 0x3FFFFF;
    std::uintptr_t archetype{};
    __try {
        archetype = fn<std::uintptr_t (*)(std::uint64_t, std::uint32_t*, std::uint8_t)>(kArchetypeFromHash)(hash, &id, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return std::nullopt; }
    std::uint8_t kind{};
    if (!archetype || (id & 0x3FFFFF) == 0x3FFFFF || !read(archetype + 153, kind)) return std::nullopt;
    return ModelInfo{id, static_cast<std::uint8_t>(kind & 7)};
}

bool model_loaded(std::uint32_t id) noexcept {
    __try {
        return fn<std::uint8_t (*)(std::uint32_t)>(kHasModelLoaded)(id) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

std::uint16_t request_model(std::uint32_t id) noexcept {
    struct alignas(16) Zero16 { std::uint8_t bytes[16]; };
    std::uint16_t word = 0;
    std::uint32_t model = id, zero = 0;
    Zero16 extra{};
    __try {
        fn<void (*)(std::uint16_t*, const std::uint32_t*, std::uintptr_t, const std::uint32_t*, std::uint8_t,
            std::uint8_t, std::uint8_t, const Zero16*)>(kModelRequest)(&word, &model, base() + kModelRequestDefaults,
            &zero, 6, 1, 0, &extra);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return word;
}

void release_model(std::uint16_t word) noexcept {
    if (!(word & 0x3FFF)) return;
    std::uint16_t copy = word;
    __try {
        fn<void (*)(std::uint16_t*)>(kModelRequestRelease)(&copy);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

std::uintptr_t create_ped_raw(std::uint8_t* params, std::uint32_t id, const float* matrix) noexcept {
    std::uintptr_t ped = 0;
    __try {
        const std::uint32_t model = id;
        fn<void (*)(std::uint8_t*, const std::uint32_t*, const float*)>(kPedParamsInit)(params, &model, matrix);
        *reinterpret_cast<std::uint16_t*>(params + 0x00) = 1;
        *reinterpret_cast<std::uint32_t*>(params + 0x04) = 7;
        *reinterpret_cast<std::uint16_t*>(params + 0x08) = 6;
        params[0x60] = 0;
        params[0x64] = 1;
        params[0x69] = 1;
        ped = fn<std::uintptr_t (*)(std::uint8_t*)>(kCreatePed)(params);
        if (ped) fn<void (*)(std::uintptr_t, int, std::uint8_t)>(kPedPostCreate)(ped, 0, 0);
        // Cleanup as the game's own command does: a streaming ref and an object released through its vtable.
        const auto ref = *reinterpret_cast<std::uintptr_t*>(params + kParamsRef);
        if (ref) fn<void (*)(std::uintptr_t, std::uintptr_t)>(kStreamingRefRelease)(ref,
            reinterpret_cast<std::uintptr_t>(params + kParamsRef));
        *reinterpret_cast<std::uintptr_t*>(params + kParamsRef) = 0;
        const auto object = *reinterpret_cast<std::uintptr_t*>(params + kParamsRelease);
        std::uintptr_t table{}, release{};
        if (object && read(object, table) && read(table + kParamsReleaseSlot, release) && release)
            reinterpret_cast<void (*)(std::uintptr_t)>(release)(object);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
    return ped;
}

std::uintptr_t create_ped(std::uint32_t id, Vector3 at, float heading) noexcept {
    struct alignas(32) Block { std::uint8_t bytes[kParamsSize]; };
    struct alignas(32) Matrix { float m[16]; };
    static Block params;   // Script thread only.
    std::memset(&params, 0, sizeof(params));
    const float h = heading;   // Radians: the game's heading natives use radians (scripthook-vi).
    const float s = std::sin(h), c = std::cos(h);
    const Matrix matrix{{c, s, 0, 0, -s, c, 0, 0, 0, 0, 1, 0, at.x, at.y, at.z, 0}};
    return create_ped_raw(params.bytes, id, matrix.m);
}

void delete_ped(std::uintptr_t ped) noexcept {
    if (!ped || ped == local_ped()) return;
    __try {
        fn<void (*)(std::uintptr_t, std::uint8_t)>(kPedDelete)(ped, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

// --- Items --------------------------------------------------------------------------------------

struct Item {
    std::uint32_t hash{};
    std::uint32_t variant{};
};

std::optional<std::uint32_t> item_type(std::uint32_t hash) noexcept {
    std::uintptr_t registry{};
    if (!read(base() + kItemDefRegistry, registry) || !registry) return std::nullopt;
    std::uintptr_t record{};
    __try {
        record = fn<std::uintptr_t (*)(std::uintptr_t, std::uint32_t)>(kItemDefFind)(registry, hash);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return std::nullopt; }
    std::uint32_t type{};
    if (!record || !read(record + 0x10, type)) return std::nullopt;
    return type;
}

const char* text_of(std::uint32_t label) noexcept {
    __try {
        return fn<const char* (*)(std::uint32_t, std::uint8_t)>(kTextGetString)(label, 1);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}

bool name_label(std::uint32_t hash, std::uint32_t& label) noexcept {
    __try {
        return fn<bool (*)(std::uint32_t, std::uint32_t*, std::uint8_t)>(kItemDefNameLabel)(hash, &label, 0);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

std::string item_name(std::uint32_t hash) {
    std::uint32_t label = hash;
    const char* text = name_label(hash, label) ? text_of(label) : nullptr;
    if (text && readable(reinterpret_cast<std::uintptr_t>(text), 1) && *text) {
        std::size_t length = 0;
        while (length < 256 && readable(reinterpret_cast<std::uintptr_t>(text + length), 1) && text[length]) ++length;
        return std::string(text, length);
    }
    char label_text[24];
    std::snprintf(label_text, sizeof(label_text), "0x%08X", hash);
    return label_text;
}

bool is_clothing(std::uint32_t hash) noexcept {
    const auto type = item_type(hash);
    return type && *type != kItemTypeWeapon && *type != kItemTypeHair;
}

// --- Outfits --------------------------------------------------------------------------------------

struct alignas(16) RequestId {
    std::uint64_t low{};
    std::uint64_t high{};
};

std::optional<std::uint32_t> outfit_new() {
    const auto handle = invoke<std::uint32_t>(kOutfitCreate);
    if ((handle & 0xFFFF) == 0xFFFF) return std::nullopt;
    return handle;
}

void outfit_release(std::uint32_t handle) { invoke<void>(kOutfitRelease, handle); }

struct ItemBuffer {
    Item items[255];
    std::uint32_t count;
};

void read_outfit(std::uint32_t handle, ItemBuffer& buffer_out) noexcept {
    auto& buffer = buffer_out.items;
    const auto lock = base() + kOutfitLock;
    std::uintptr_t entry{};
    std::uint32_t count{};
    std::uintptr_t list{};
    __try {
        fn<void (*)(std::uintptr_t)>(kLockEnter)(lock);
        entry = fn<std::uintptr_t (*)(std::uint32_t)>(kOutfitLookup)(handle);
        if (entry && read(entry + 76, count) && read(entry + 80, list) && list) {
            count = std::min<std::uint32_t>(count, 255);
            for (std::uint32_t i = 0; i < count; ++i)
                if (!read(list + 8ull * i, buffer[i])) { count = i; break; }
        } else {
            count = 0;
        }
        fn<void (*)(std::uintptr_t)>(kLockLeave)(lock);
    } __except (EXCEPTION_EXECUTE_HANDLER) { count = 0; }
    buffer_out.count = count;
}

std::vector<Item> outfit_items(std::uint32_t handle) {
    static ItemBuffer buffer;   // Script thread only.
    buffer.count = 0;
    read_outfit(handle, buffer);
    return std::vector<Item>(buffer.items, buffer.items + buffer.count);
}

std::optional<std::vector<Item>> worn_items(Ped ped) {
    const auto handle = outfit_new();
    if (!handle) return std::nullopt;
    std::optional<std::vector<Item>> result;
    if (invoke<bool>(kOutfitCapturePed, ped, *handle)) result = outfit_items(*handle);
    outfit_release(*handle);
    return result;
}

bool outfit_request(std::uint32_t handle) noexcept {
    alignas(16) std::uint64_t done[4]{}, failed[4]{};
    __try {
        return fn<bool (*)(std::uint32_t, int, const std::uint64_t*, const std::uint64_t*)>(kOutfitRequest)(
            handle, 6, done, failed);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

RequestId request_id(std::uint32_t handle) {
    auto id = invoke<RequestId>(kOutfitRequestId, handle);
    id.high &= 0xFFFFFFFFull;
    return id;
}

// --- Jobs run by tick() --------------------------------------------------------------------------

struct DressJob {
    Ped ped;
    std::uint32_t outfit{};
    ULONGLONG started{};
};

struct SwitchJob {
    std::uint64_t model{};
    std::uint32_t id{};
    std::uint16_t request{};
    ULONGLONG started{};
    std::vector<Item> dress;   // Items to dress the new ped in (empty: the remembered outfit).
    bool force_dress{};
    bool mandy_as_lucia{};
};

struct StripJob {
    std::vector<std::uint32_t> left;
    ULONGLONG next{};
    int pass{};
};

std::mutex g_mutex;   // Guards g_state.
State g_state;
std::optional<SwitchJob> g_switch;
std::optional<DressJob> g_dress;
std::optional<StripJob> g_strip;

struct CloneJob {
    std::uint32_t id{};
    std::uint16_t request{};
    ULONGLONG started{};
    std::vector<Item> dress;
};
std::optional<CloneJob> g_clone;
Entity g_original;    // The player's own ped while playing as another.
Entity g_current;     // The ped made for the current character.
std::optional<std::vector<Item>> g_before_strip;
std::map<std::uint64_t, std::vector<Item>> g_first_outfit;
std::map<std::uint64_t, std::vector<Item>> g_base;   // Head, body and hair alone, as left by "take everything off".   // What each character wore before the trainer changed it.
std::map<std::uint64_t, std::vector<Item>> g_remembered;   // Outfit per model.
std::vector<std::vector<Item>> g_slots(kOutfitSlots);
bool g_loaded_file{};
ULONGLONG g_next_learn{};

std::filesystem::path outfits_file() {
    wchar_t directory[MAX_PATH]{};
    const auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", directory, MAX_PATH);
    if (!length || length >= MAX_PATH) return {};
    return std::filesystem::path(directory) / L"gta6master" / L"outfits.txt";
}

std::string items_text(const std::vector<Item>& items) {
    std::string out;
    char cell[32];
    for (const auto& item : items) {
        std::snprintf(cell, sizeof(cell), "%s%08X:%u", out.empty() ? "" : ",", item.hash, item.variant);
        out += cell;
    }
    return out;
}

std::vector<Item> parse_items(const std::string& text) {
    std::vector<Item> items;
    std::stringstream stream(text);
    std::string cell;
    while (std::getline(stream, cell, ',')) {
        const auto colon = cell.find(':');
        if (colon == std::string::npos) continue;
        try {
            items.push_back({static_cast<std::uint32_t>(std::stoul(cell.substr(0, colon), nullptr, 16)),
                static_cast<std::uint32_t>(std::stoul(cell.substr(colon + 1)))});
        } catch (...) {}
    }
    return items;
}

void save_file() {
    const auto path = outfits_file();
    if (path.empty()) return;
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    std::ofstream out(path, std::ios::trunc);
    char key[40];
    for (const auto& [model, items] : g_remembered) {
        std::snprintf(key, sizeof(key), "model %016llX=", static_cast<unsigned long long>(model));
        out << key << items_text(items) << '\n';
    }
    for (int slot = 0; slot < kOutfitSlots; ++slot)
        if (!g_slots[slot].empty()) out << "slot " << slot << '=' << items_text(g_slots[slot]) << '\n';
    for (const auto& [model, items] : g_base) {
        std::snprintf(key, sizeof(key), "base %016llX=", static_cast<unsigned long long>(model));
        out << key << items_text(items) << '\n';
    }
    for (const auto& [model, items] : g_first_outfit) {
        std::snprintf(key, sizeof(key), "first %016llX=", static_cast<unsigned long long>(model));
        out << key << items_text(items) << '\n';
    }
}

void load_file() {
    if (g_loaded_file) return;
    g_loaded_file = true;
    std::ifstream in(outfits_file());
    std::string line;
    while (std::getline(in, line)) {
        const auto equals = line.find('=');
        if (equals == std::string::npos) continue;
        const auto key = line.substr(0, equals);
        const auto items = parse_items(line.substr(equals + 1));
        try {
            if (key.rfind("model ", 0) == 0) g_remembered[std::stoull(key.substr(6), nullptr, 16)] = items;
            else if (key.rfind("base ", 0) == 0) g_base[std::stoull(key.substr(5), nullptr, 16)] = items;
            else if (key.rfind("first ", 0) == 0) g_first_outfit[std::stoull(key.substr(6), nullptr, 16)] = items;
            else if (key.rfind("slot ", 0) == 0) {
                const int slot = std::stoi(key.substr(5));
                if (slot >= 0 && slot < kOutfitSlots) g_slots[slot] = items;
            }
        } catch (...) {}
    }
}

void publish_slots() {
    std::lock_guard lock(g_mutex);
    g_state.saved_slots.assign(kOutfitSlots, false);
    for (int slot = 0; slot < kOutfitSlots; ++slot) g_state.saved_slots[slot] = !g_slots[slot].empty();
}

Ped player() { return invoke<Ped>(kGetPlayerPed, std::int32_t{0}); }

bool has_clothing(const std::vector<Item>& items) {
    return std::any_of(items.begin(), items.end(), [](const Item& item) { return is_clothing(item.hash); });
}

// Keeps the outfit of each story character the trainer sees (the player and the other protagonist),
// so a freshly made ped of that model can be dressed: on its own it wears nothing.
void learn(Ped ped) {
    if (!ped.IsValid() || !invoke<bool>(kDoesEntityExist, ped)) return;
    const auto model = model_of(entity_of(ped));
    if (std::find(std::begin(kModels), std::end(kModels), model) == std::end(kModels)) return;
    if (g_first_outfit.count(model)) return;   // Dressed by the trainer: keep the outfit learnt before that.
    const auto items = worn_items(ped);
    if (!items || !has_clothing(*items)) return;
    auto& known = g_remembered[model];
    if (known.size() == items->size() && std::equal(known.begin(), known.end(), items->begin(),
            [](const Item& a, const Item& b) { return a.hash == b.hash && a.variant == b.variant; }))
        return;
    known = *items;
    save_file();
    gta6master_log::write("Character: outfit remembered for model " + std::to_string(model) + ".");
}

bool is_preset_piece(std::uint32_t hash);
bool is_own_body(std::uint64_t model, std::uint32_t hash);
void complete_base(std::uint64_t model, std::vector<Item>& base);

bool start_dress(Ped ped, const std::vector<Item>& items, bool log = false) {
    if (items.empty() || g_dress) return false;
    const auto handle = outfit_new();
    if (!handle) return false;
    for (const auto& item : items) {
        bool added = invoke<bool>(kOutfitAddItem, *handle, item.hash | (std::uint64_t{item.variant} << 32));
        bool plain = false;
        if (!added && item.variant) added = plain = invoke<bool>(kOutfitAddItem, *handle, std::uint64_t{item.hash});
        if (log) {
            const auto type = item_type(item.hash);
            char line[160];
            std::snprintf(line, sizeof(line), "Outfit: item 0x%08X variant 0x%08X type %s0x%08X -> %s", item.hash,
                item.variant, type ? "" : "(none) ", type ? *type : 0u,
                added ? (plain ? "added without variant" : "added") : "REFUSED");
            gta6master_log::write(line);
        }
    }
    if (!outfit_request(*handle)) {
        outfit_release(*handle);
        return false;
    }
    g_dress = DressJob{ped, *handle, GetTickCount64()};
    return true;
}

void step_dress() {
    if (!g_dress) return;
    const auto id = request_id(g_dress->outfit);
    const bool loaded = invoke<bool>(kOutfitRequestLoaded, id);
    if (!loaded && GetTickCount64() - g_dress->started < kTimeout) return;
    Text result = Text::OutfitFailed;
    if (loaded && invoke<bool>(kDoesEntityExist, g_dress->ped) && invoke<bool>(kPedApplyOutfit, g_dress->ped, id, false))
        result = Text::OutfitApplied;
    outfit_release(g_dress->outfit);
    g_dress.reset();
    game_features::report_status(result);
}

// Story-character clothes for the Mandy look: Lucia's clothing on Mandy's own head and body.
constexpr std::uint64_t kSetEntityVisibleCf = 0x37B27ED0E86B4B03;
constexpr std::uint64_t kFreezeEntityCf = 0x294E68AB82610485;
constexpr std::uint64_t kSetEntityCollisionCf = 0xF6BAC47309907DF6;

// The character the player leaves is kept, out of sight, until "Back to my character".
void hide_original(Ped ped, bool hide) {
    if (!ped.IsValid() || !invoke<bool>(kDoesEntityExist, ped)) return;
    invoke<void>(kSetEntityVisibleCf, ped, !hide);
    invoke<void>(kFreezeEntityCf, ped, hide);
    invoke<void>(kSetEntityCollisionCf, ped, !hide, false, false);
}

std::vector<Item> mandy_in_lucia_clothes() {
    std::vector<Item> items;
    if (const auto mandy = g_remembered.find(kModels[2]); mandy != g_remembered.end())
        for (const auto& item : mandy->second) if (!is_clothing(item.hash)) items.push_back(item);
    if (const auto lucia = g_remembered.find(kModels[1]); lucia != g_remembered.end())
        for (const auto& item : lucia->second) if (is_clothing(item.hash)) items.push_back(item);
    return items;
}

Text finish_switch(SwitchJob& job) {
    const auto ped = player();
    if (!ped.IsValid()) return Text::LocalPlayerNotReady;
    if (invoke<Entity>(kGetVehiclePedIsUsing, ped, false).IsValid()) return Text::CharacterLeaveVehicle;
    const auto old_ptr = local_ped();
    if (!old_ptr) return Text::LocalPlayerNotReady;
    const auto position = invoke<Vector3>(kGetEntityCoords, ped, false);
    const float heading = invoke<float>(kGetEntityHeading, ped);
    const float rad = heading;   // Radians.
    const Vector3 side{position.x + std::cos(rad) * kSide, position.y + std::sin(rad) * kSide, position.z};
    const auto made = create_ped(job.id, side, heading);
    if (!made) return Text::CharacterFailed;
    const auto made_handle = handle_of(made);
    if (!made_handle.IsValid()) {
        delete_ped(made);
        return Text::CharacterFailed;
    }
    if (!invoke<bool>(kChangePlayerPed, std::uint32_t{0}, made_handle, false, false, false) || local_ped() != made) {
        delete_ped(made);
        return Text::CharacterFailed;
    }
    invoke<void>(kSetEntityCoords, made_handle, position, false, false, false, false, -1.0f);
    invoke<void>(kSetEntityHeading, made_handle, heading);
    const bool old_was_ours = g_current.IsValid() && g_current == ped;
    if (old_was_ours) {
        delete_ped(old_ptr);
    } else {
        g_original = ped;
        invoke<void>(kSetEntityCoords, ped, side, false, false, false, false, -1.0f);
        hide_original(ped, true);
    }
    g_current = made_handle;
    {
        std::lock_guard lock(g_mutex);
        g_state.swapped = true;
        g_state.mandy_as_lucia = job.mandy_as_lucia;
    }
    // Dress the new ped: a story character made on its own wears nothing.
    std::vector<Item> dress = job.dress;
    if (dress.empty())
        if (const auto known = g_remembered.find(job.model); known != g_remembered.end()) dress = known->second;
    if (!dress.empty()) start_dress(made_handle, dress);
    gta6master_log::write("Character: now playing as model " + std::to_string(job.model) + ".");
    return dress.empty() ? Text::CharacterNoOutfit : Text::CharacterSwitched;
}

void step_switch() {
    if (!g_switch) return;
    auto& job = *g_switch;
    if (!model_loaded(job.id)) {
        if (GetTickCount64() - job.started < kTimeout) return;
        release_model(job.request);
        g_switch.reset();
        game_features::report_status(Text::CharacterFailed);
        return;
    }
    const auto result = finish_switch(job);
    release_model(job.request);
    g_switch.reset();
    game_features::report_status(result);
}

void step_strip() {
    if (!g_strip || GetTickCount64() < g_strip->next) return;
    const auto ped = player();
    if (!ped.IsValid()) {
        g_strip.reset();
        return;
    }
    if (g_strip->left.empty()) {
        // Read again: a piece can stay on, or another can show from under it. Up to three passes, then dress
        // the player in their own head, body and hair alone, which takes off whatever is left.
        const auto items = worn_items(ped);
        const auto model = model_of(entity_of(ped));
        std::vector<Item> base;
        std::vector<std::uint32_t> still;
        if (items)
            for (const auto& item : *items) {
                if ((is_clothing(item.hash) || is_preset_piece(item.hash)) && !is_own_body(model, item.hash))
                    still.push_back(item.hash);
                else base.push_back(item);
            }
        if (!still.empty() && g_strip->pass < 2) {
            ++g_strip->pass;
            g_strip->left = std::move(still);
            g_strip->next = GetTickCount64() + 250;
            return;
        }
        g_strip.reset();
        complete_base(model, base);
        if (!base.empty()) {
            g_base[model] = base;
            save_file();
        }
        // Dress in the base when something stayed on, or when the strip took off part of her own body.
        bool lacking = !still.empty();
        if (items) for (const auto& b : base) {
            bool worn = false;
            for (const auto& item : *items) worn = worn || item.hash == b.hash;
            lacking = lacking || !worn;
        }
        if (lacking && !base.empty() && start_dress(ped, base)) return;
        game_features::report_status(Text::ClothesOff);
        return;
    }
    // One piece at a time: several in the same frame can leave one on (Z-ROX).
    invoke<void>(kPedStripItem, ped, g_strip->left.back());
    g_strip->left.pop_back();
    g_strip->next = GetTickCount64() + 250;
}

// A copy of the player: same model, dressed in what the player wears, beside them (scripthook-vi's
// "clone", built on Z-ROX's ped creation).
void step_clone() {
    if (!g_clone) return;
    auto& job = *g_clone;
    if (!model_loaded(job.id)) {
        if (GetTickCount64() - job.started < kTimeout) return;
        release_model(job.request);
        g_clone.reset();
        game_features::report_status(Text::CharacterFailed);
        return;
    }
    const auto ped = player();
    Text result = Text::CharacterFailed;
    if (ped.IsValid()) {
        const auto position = invoke<Vector3>(kGetEntityCoords, ped, false);
        const float heading = invoke<float>(kGetEntityHeading, ped);
        const Vector3 ahead{position.x - std::sin(heading) * 2.0f, position.y + std::cos(heading) * 2.0f, position.z};
        if (const auto made = create_ped(job.id, ahead, heading)) {
            const auto handle = handle_of(made);
            if (handle.IsValid() && !job.dress.empty()) start_dress(handle, job.dress);
            result = Text::CloneMade;
        }
    }
    release_model(job.request);
    g_clone.reset();
    game_features::report_status(result);
}

bool begin_switch(std::uint64_t model, std::vector<Item> dress, bool mandy_as_lucia) {
    if (g_switch) return false;
    const auto info = lookup_model(model);
    if (!info || info->kind != 6) return false;
    SwitchJob job;
    job.model = model;
    job.id = info->id;
    job.started = GetTickCount64();
    job.dress = std::move(dress);
    job.mandy_as_lucia = mandy_as_lucia;
    if (!model_loaded(info->id)) job.request = request_model(info->id);
    g_switch = std::move(job);
    return true;
}

Text do_back() {
    if (!g_original.IsValid() || !invoke<bool>(kDoesEntityExist, g_original)) {
        g_original = {};
        g_current = {};
        std::lock_guard lock(g_mutex);
        g_state.swapped = false;
        g_state.mandy_as_lucia = false;
        return Text::CharacterNothingToRestore;
    }
    const auto ped = player();
    if (ped.IsValid() && invoke<Entity>(kGetVehiclePedIsUsing, ped, false).IsValid()) return Text::CharacterLeaveVehicle;
    const auto position = invoke<Vector3>(kGetEntityCoords, ped, false);
    const float heading = invoke<float>(kGetEntityHeading, ped);
    const auto current_ptr = local_ped();
    const auto original_ptr = entity_of(g_original);
    hide_original(g_original, false);
    if (!invoke<bool>(kChangePlayerPed, std::uint32_t{0}, g_original, false, false, false) ||
        local_ped() != original_ptr)
        return Text::CharacterFailed;
    invoke<void>(kSetEntityCoords, g_original, position, false, false, false, false, -1.0f);
    invoke<void>(kSetEntityHeading, g_original, heading);
    delete_ped(current_ptr);
    g_original = {};
    g_current = {};
    std::lock_guard lock(g_mutex);
    g_state.swapped = false;
    g_state.mandy_as_lucia = false;
    return Text::CharacterRestored;
}

Text read_clothes() {
    const auto ped = player();
    if (!ped.IsValid()) return Text::LocalPlayerNotReady;
    const auto items = worn_items(ped);
    if (!items) return Text::OutfitFailed;
    std::vector<Clothing> worn;
    for (const auto& item : *items) {
        Clothing entry;
        entry.hash = item.hash;
        entry.variant = item.variant;
        entry.clothing = is_clothing(item.hash);
        entry.name = item_name(item.hash);
        worn.push_back(std::move(entry));
    }
    std::lock_guard lock(g_mutex);
    g_state.worn = std::move(worn);
    return Text::ClothesRead;
}

bool queue(std::function<Text()> job) {
    if (!available()) return false;
    return game_features::queue_action(Text::ActionQueued, std::move(job));
}

} // namespace

bool available() noexcept {
    return native_invoker::ready() && find_handler(kGetPlayerPed) && find_handler(kChangePlayerPed) &&
        find_handler(kOutfitCreate) && find_handler(kOutfitCapturePed) && sites_ok();
}

bool play_as(Character character) {
    if (character >= Character::Count) return false;
    const auto model = kModels[static_cast<int>(character)];
    return queue([model] {
        load_file();
        learn(player());
        learn(invoke<Ped>(kSecondaryPlayerPed));
        return begin_switch(model, {}, false) ? Text::CharacterLoading : Text::CharacterFailed;
    });
}

bool mandy_with_lucia_clothes() {
    return queue([] {
        load_file();
        learn(player());
        learn(invoke<Ped>(kSecondaryPlayerPed));
        if (g_remembered.find(kModels[1]) == g_remembered.end()) return Text::CharacterNeedLucia;
        if (g_remembered.find(kModels[2]) == g_remembered.end()) return Text::CharacterNeedMandy;
        return begin_switch(kModels[2], mandy_in_lucia_clothes(), true) ? Text::CharacterLoading : Text::CharacterFailed;
    });
}

void kept_original(std::uint64_t& low, std::uint64_t& high) noexcept {
    low = g_original.Low;
    high = g_original.High;
}

bool back_to_yourself() { return queue([] { return do_back(); }); }

bool refresh_clothes() { return queue([] { return read_clothes(); }); }

namespace {
// Keeps what the character wore before the trainer first changed their clothes (kept across sessions).
void remember_first(Ped ped) {
    load_file();
    const auto model = model_of(entity_of(ped));
    if (!model || g_first_outfit.count(model)) return;
    const auto items = worn_items(ped);
    if (!items || items->empty()) return;
    g_first_outfit[model] = *items;
    save_file();
}
} // namespace

bool restore_first_outfit() {
    return queue([] {
        load_file();
        const auto ped = player();
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        const auto model = model_of(entity_of(ped));
        const auto first = g_first_outfit.find(model);
        if (first == g_first_outfit.end()) return Text::NothingToPutBack;
        const auto items = first->second;
        if (!start_dress(ped, items)) return Text::OutfitFailed;
        g_first_outfit.erase(first);
        g_before_strip.reset();
        save_file();
        return Text::OutfitApplying;
    });
}

bool take_off(std::uint32_t hash) {
    return queue([hash] {
        const auto ped = player();
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        remember_first(ped);
        if (!g_before_strip) g_before_strip = worn_items(ped);
        invoke<void>(kPedStripItem, ped, hash);
        return read_clothes();
    });
}

bool take_off_all_clothes() {
    return queue([] {
        const auto ped = player();
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        const auto items = worn_items(ped);
        if (!items) return Text::OutfitFailed;
        remember_first(ped);
        if (!g_before_strip) g_before_strip = items;
        const auto model = model_of(entity_of(ped));
        StripJob job;
        for (const auto& item : *items)
            if ((is_clothing(item.hash) || is_preset_piece(item.hash)) && !is_own_body(model, item.hash))
                job.left.push_back(item.hash);
        if (job.left.empty()) return Text::NoClothesToTakeOff;
        g_strip = std::move(job);
        return Text::ClothesComingOff;
    });
}

bool put_clothes_back() {
    return queue([] {
        if (!g_before_strip || g_before_strip->empty()) return Text::NothingToPutBack;
        const auto items = *g_before_strip;
        g_before_strip.reset();
        return start_dress(player(), items) ? Text::OutfitApplying : Text::OutfitFailed;
    });
}

bool save_outfit(int slot) {
    if (slot < 0 || slot >= kOutfitSlots) return false;
    return queue([slot] {
        load_file();
        const auto items = worn_items(player());
        if (!items || items->empty()) return Text::OutfitFailed;
        g_slots[slot] = *items;
        save_file();
        publish_slots();
        return Text::OutfitSaved;
    });
}

bool wear_outfit(int slot) {
    if (slot < 0 || slot >= kOutfitSlots) return false;
    return queue([slot] {
        load_file();
        if (g_slots[slot].empty()) return Text::OutfitSlotEmpty;
        remember_first(player());
        return start_dress(player(), g_slots[slot]) ? Text::OutfitApplying : Text::OutfitFailed;
    });
}

bool load_catalog() {
    return queue([] {
        const auto items = worn_items(player());
        if (!items) return Text::OutfitFailed;
        std::set<std::uint32_t> kinds;
        for (const auto& item : *items)
            if (const auto type = item_type(item.hash); type && *type != kItemTypeWeapon && *type != kItemTypeHair)
                kinds.insert(*type);
        if (kinds.empty()) return Text::CatalogNeedsClothes;
        std::uintptr_t registry{}, entries{};
        std::uint16_t count{};
        if (!read(base() + kItemDefRegistry, registry) || !registry || !read(registry + 0x58, entries) ||
            !read(registry + 0x60, count) || !entries)
            return Text::OutfitFailed;
        std::vector<CatalogItem> catalog;
        for (std::uint16_t i = 0; i < count && catalog.size() < 8000; ++i) {
            const auto record = entries + 104ull * i + 8;
            std::uint32_t type{}, hash{};
            if (!read(record + 0x10, type) || !kinds.count(type) || !read(record + 0x08, hash) || !hash) continue;
            catalog.push_back({hash, item_name(hash)});
        }
        std::sort(catalog.begin(), catalog.end(), [](const CatalogItem& a, const CatalogItem& b) { return a.name < b.name; });
        gta6master_log::write("Wardrobe: " + std::to_string(catalog.size()) + " items in " +
            std::to_string(kinds.size()) + " clothing kinds.");
        std::lock_guard lock(g_mutex);
        g_state.catalog = std::move(catalog);
        return Text::CatalogLoaded;
    });
}

bool clone_player() {
    return queue([] {
        if (g_clone) return Text::CharacterFailed;
        const auto info = lookup_model(model_of(local_ped()));
        if (!info || info->kind != 6) return Text::CharacterFailed;
        CloneJob job;
        job.id = info->id;
        job.started = GetTickCount64();
        if (const auto items = worn_items(player())) job.dress = *items;
        if (!model_loaded(info->id)) job.request = request_model(info->id);
        g_clone = std::move(job);
        return Text::CharacterLoading;
    });
}

struct Preset {
    const char* name;
    std::vector<Item> pieces;
};
static const std::vector<Preset>& lucia_presets() {
    static const std::vector<Preset> list{
#include "lucia_outfits.inc"
    };
    return list;
}
static const std::vector<Preset>& jason_presets() {
    static const std::vector<Preset> list{
#include "jason_outfits.inc"
    };
    return list;
}
// Both lists: a garment of either counts as an outfit piece.
static const std::vector<Preset>& presets() {
    static const std::vector<Preset> list = [] {
        auto all = lucia_presets();
        const auto& jason = jason_presets();
        all.insert(all.end(), jason.begin(), jason.end());
        return all;
    }();
    return list;
}

namespace {
// A garment of some preset. Hair is never one: the presets carry Lucia's hair too, and taking it off
// left her bald.
bool is_preset_piece(std::uint32_t hash) {
    if (const auto type = item_type(hash); type && *type == kItemTypeHair) return false;
    for (const auto& preset : presets()) for (const auto& piece : preset.pieces) if (piece.hash == hash) return true;
    return false;
}

// Her own head, body and hair as the game first dressed her: never taken off, always kept under an outfit.
std::vector<Item> own_body(std::uint64_t model) {
    std::vector<Item> body;
    auto add_from = [&](const std::vector<Item>& items) {
        for (const auto& item : items) {
            if (is_clothing(item.hash) || is_preset_piece(item.hash)) continue;
            bool have = false;
            for (const auto& b : body) have = have || b.hash == item.hash;
            if (!have) body.push_back(item);
        }
    };
    if (const auto first = g_first_outfit.find(model); first != g_first_outfit.end()) add_from(first->second);
    if (const auto known = g_remembered.find(model); known != g_remembered.end()) add_from(known->second);
    return body;
}

bool is_own_body(std::uint64_t model, std::uint32_t hash) {
    for (const auto& item : own_body(model)) if (item.hash == hash) return true;
    return false;
}

// Adds to a base what it lacks of her own body (a base saved after hair was taken off has none).
void complete_base(std::uint64_t model, std::vector<Item>& base) {
    for (const auto& item : own_body(model)) {
        bool have = false;
        for (const auto& b : base) have = have || b.hash == item.hash;
        if (!have) base.push_back(item);
    }
}
} // namespace

std::vector<std::string> outfit_names(bool jason) {
    std::vector<std::string> names;
    for (const auto& preset : jason ? jason_presets() : lucia_presets()) names.emplace_back(preset.name);
    return names;
}

bool wear_preset_outfit(bool jason, int index) {
    const auto& list = jason ? jason_presets() : lucia_presets();
    if (index < 0 || index >= static_cast<int>(list.size())) return false;
    return queue([jason, index, &list] {
        const auto ped = player();
        if (!ped.IsValid()) return Text::LocalPlayerNotReady;
        const auto model = model_of(entity_of(ped));
        if (jason ? model != kModels[0] : (model != kModels[1] && model != kModels[2]))   // Lucia, or the Mandy look
            return Text::OutfitLuciaOnly;
        remember_first(ped);
        const auto items = worn_items(ped);
        if (!items) return Text::OutfitFailed;
        if (g_dress) return Text::OutfitBusy;
        // Her own head, body and hair (as "take everything off" left them, when known), then the outfit's garments.
        std::vector<Item> next;
        if (const auto base = g_base.find(model); base != g_base.end()) {
            next = base->second;
            complete_base(model, next);
        } else {
            // Garments of any preset count as clothing even when the item registry doesn't know them,
            // or the last outfit's pieces would stay on under the new one.
            std::set<std::uint32_t> preset_pieces;
            for (const auto& preset : presets()) for (const auto& piece : preset.pieces) preset_pieces.insert(piece.hash);
            for (const auto& item : *items)
                if (!is_clothing(item.hash) && !preset_pieces.count(item.hash)) next.push_back(item);
            complete_base(model, next);
        }
        for (const auto& piece : list[index].pieces) next.push_back(piece);
        gta6master_log::write(std::string("Outfit: ") + list[index].name + ", " + std::to_string(next.size()) +
            " items" + (g_base.count(model) ? " on the saved base." : " on the current non-clothing items."));
        return start_dress(ped, next, true) ? Text::OutfitApplying : Text::OutfitFailed;
    });
}

std::string game_item_name(std::uint32_t hash) {
    if (!sites_ok()) return {};
    std::uint32_t label = hash;
    const char* text = name_label(hash, label) ? text_of(label) : nullptr;
    if (!text || !readable(reinterpret_cast<std::uintptr_t>(text), 1) || !*text) return {};
    return item_name(hash);
}

bool wear_item(std::uint32_t hash) {
    return queue([hash] {
        const auto ped = player();
        remember_first(ped);
        const auto items = worn_items(ped);
        if (!items) return Text::OutfitFailed;
        // Swap out whatever the player wears of the same kind, then add the new piece.
        const auto kind = item_type(hash);
        std::vector<Item> next;
        for (const auto& item : *items)
            if (!kind || item_type(item.hash) != kind) next.push_back(item);
        next.push_back({hash, 0});
        return start_dress(ped, next) ? Text::OutfitApplying : Text::OutfitFailed;
    });
}

State state() {
    std::lock_guard lock(g_mutex);
    State copy = g_state;
    copy.busy = false;
    return copy;
}

void tick() {
    if (!available()) return;
    step_switch();
    step_dress();
    step_strip();
    step_clone();
    const auto now = GetTickCount64();
    if (now >= g_next_learn) {
        g_next_learn = now + 3000;
        load_file();
        static bool published = false;
        if (!published) { publish_slots(); published = true; }
        learn(player());
        learn(invoke<Ped>(kSecondaryPlayerPed));
    }
}

void restore() {
    if (g_clone) release_model(g_clone->request);
    g_clone.reset();
    g_switch.reset();
    g_strip.reset();
    if (g_dress) {
        outfit_release(g_dress->outfit);
        g_dress.reset();
    }
    if (g_original.IsValid() && sites_ok()) do_back();
}

} // namespace character_features

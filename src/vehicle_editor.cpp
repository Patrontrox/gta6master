#include "vehicle_editor.hpp"

#include "character_features.hpp"
#include "game_features.hpp"
#include "i18n.hpp"
#include "logger.hpp"
#include "native_invoker.hpp"
#include "trainer_features.hpp"

#include <Windows.h>

#include <cstdio>
#include <cctype>
#include <mutex>
#include <unordered_map>
#include <string>

namespace vehicle_editor {
namespace {

using native_invoker::Entity;
using native_invoker::Ped;
using native_invoker::find_handler;
using native_invoker::invoke;
using i18n::Text;

constexpr std::uint64_t kGetPlayerPed = 0x2DFE46C8D8A0DAA1;
constexpr std::uint64_t kGetVehiclePedIsUsing = 0xE5D157829F6B52FE;
// ADD/REMOVE as the trainer's nitro uses them (PS5 menu, OnlyMoisties NativeDB: ADD_VEHICLE_RECIPE).
constexpr std::uint64_t kAddItem = 0xF8D9720AB9633C40;
constexpr std::uint64_t kRemoveItem = 0xBAF45734DD937C4E;
// SET_VEHICLE_TINT_RGB (vehicle, r, g, b): handler RVA 0x4A90010 in vice-runtime's table.
constexpr std::uint64_t kSetTintRgb = 0xF572D40E6E37C972;

std::mutex g_mutex;
Snapshot g_snapshot;

struct SlotName {
    const char* suffix;
    const char* english;
    const char* spanish;
};
constexpr SlotName kSlots[]{
#include "vehicle_slots.inc"
};
struct CatalogModel {
    std::uint64_t key;
    const char* internal_name;
    const char* display_name;
    std::size_t category;
};
constexpr CatalogModel kModels[]{
#include "vehicle_catalog.inc"
};
// Models Save Garage names slots for that the spawn catalogue may lack.
constexpr const char* kExtraModels[]{"allander", "baller8", "chavosxs", "comet7", "ganado", "impaler6", "montagne", "vivanite"};

std::uint32_t joaat(const std::string& text) noexcept {
    std::uint32_t hash = 0;
    for (const char c : text) {
        hash += static_cast<std::uint8_t>(std::tolower(static_cast<unsigned char>(c)));
        hash += hash << 10;
        hash ^= hash >> 6;
    }
    hash += hash << 3;
    hash ^= hash >> 11;
    hash += hash << 15;
    return hash;
}

// Slot hash -> kSlots index, for every model and slot suffix (built once, about 40 000 hashes).
const std::unordered_map<std::uint32_t, int>& slot_kinds() {
    static const auto map = [] {
        std::unordered_map<std::uint32_t, int> out;
        auto add_model = [&](const std::string& model) {
            for (int i = 0; i < static_cast<int>(std::size(kSlots)); ++i) {
                const std::string base = "vmod_" + model + "_base_" + kSlots[i].suffix;
                out.emplace(joaat("slotid_" + base), i);
                out.emplace(joaat(base), i);
            }
        };
        for (const auto& model : kModels) add_model(model.internal_name);
        for (const auto* model : kExtraModels) add_model(model);
        for (int i = 0; i < static_cast<int>(std::size(kSlots)); ++i) {
            out.emplace(joaat(kSlots[i].suffix), i);
            out.emplace(joaat(std::string("slotid_") + kSlots[i].suffix), i);
        }
        return out;
    }();
    return map;
}

int slot_kind(std::uint32_t slot) {
    const auto& kinds = slot_kinds();
    const auto found = kinds.find(slot);
    return found == kinds.end() ? -1 : found->second;
}

Entity current_vehicle() {
    const auto ped = invoke<Ped>(kGetPlayerPed, std::int32_t{0});
    return ped.IsValid() ? invoke<Entity>(kGetVehiclePedIsUsing, ped, false) : Entity{};
}

Text read_now() {
    Snapshot next;
    next.read = true;
    const auto vehicle = current_vehicle();
    next.has_vehicle = vehicle.IsValid();
    Text result = Text::VehicleRequired;
    if (next.has_vehicle) {
        std::vector<trainer_features::VehicleItem> items;
        if (trainer_features::list_vehicle_items(vehicle, items, next.installed_known)) {
            for (const auto& item : items)
                next.parts.push_back({item.hash, item.slot, item.installed, character_features::game_item_name(item.hash),
                                      slot_kind(item.slot)});
            result = next.parts.empty() ? Text::EditorNoParts : Text::EditorRead;
        } else {
            result = Text::EditorUnreadable;
        }
        gta6master_log::write("Vehicle editor: " + std::to_string(next.parts.size()) + " parts read.");
    }
    std::lock_guard lock(g_mutex);
    g_snapshot = std::move(next);
    return result;
}

} // namespace

bool available() noexcept {
    return native_invoker::ready() && find_handler(kGetPlayerPed) && find_handler(kGetVehiclePedIsUsing);
}

bool refresh() {
    if (!available()) return false;
    return game_features::queue_action(Text::ActionQueued, [] { return read_now(); });
}

bool set_part(std::uint32_t hash, bool install) {
    if (!available() || !find_handler(install ? kAddItem : kRemoveItem)) return false;
    return game_features::queue_action(Text::ActionQueued, [hash, install] {
        const auto vehicle = current_vehicle();
        if (!vehicle.IsValid()) return Text::VehicleRequired;
        invoke<void>(install ? kAddItem : kRemoveItem, vehicle, hash);
        char line[96];
        std::snprintf(line, sizeof(line), "Vehicle editor: %s part 0x%08X.", install ? "install" : "remove", hash);
        gta6master_log::write(line);
        return Text::EditorPartSent;
    });
}

bool paint(std::uint8_t r, std::uint8_t g, std::uint8_t b) {
    if (!available() || !find_handler(kSetTintRgb)) return false;
    return game_features::queue_action(Text::ActionQueued, [r, g, b] {
        const auto vehicle = current_vehicle();
        if (!vehicle.IsValid()) return Text::VehicleRequired;
        invoke<void>(kSetTintRgb, vehicle, std::int32_t{r}, std::int32_t{g}, std::int32_t{b});
        return Text::EditorPainted;
    });
}

const char* slot_label(int kind, bool spanish) noexcept {
    if (kind < 0 || kind >= static_cast<int>(std::size(kSlots))) return nullptr;
    return spanish ? kSlots[kind].spanish : kSlots[kind].english;
}

Snapshot snapshot() {
    std::lock_guard lock(g_mutex);
    return g_snapshot;
}

} // namespace vehicle_editor

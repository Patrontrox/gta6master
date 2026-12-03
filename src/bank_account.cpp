#include "bank_account.hpp"

#include "game_features.hpp"
#include "i18n.hpp"
#include "logger.hpp"
#include "native_invoker.hpp"
#include "process_memory.hpp"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <string>

namespace bank_account {
namespace {

using i18n::Text;

// The inventory manager pointer (image + 0xA922BD8) maps inventory ids to inventories: group count u32 at
// +0x77C8, groups at +0x77D0; a group is 16 control bytes then 16 slots {u32 id, u64 inventory}. An
// inventory holds its item map at +0x10 (group count +0x60, groups +0x68, slots {16-byte GUID, u64 item}).
// An item: amount +0x18, parent +0x30, definition +0x38 (name hash +0x08, category +0x10), slot in parent +0x40.
// The account is a "bank_checking" container (definition 0x33D93B8C) filed at slot 0xC83AE766 right under the
// root of Jason's item map. Its parts (slot 0x58DD14DA) each hold one currency_cash item; the balance is their
// sum. Only the main part (0x33894998) is written, and never above the limit the player picks: FRO saw the game
// refuse every payment once the account was over its BuckMe limit.
constexpr std::uintptr_t kManagerRva = 0xA922BD8;
constexpr std::uint32_t kJason = 0xC0000003u;
constexpr std::uint32_t kBankDef = 0x33D93B8Cu;
constexpr std::uint32_t kBankMainPart = 0x33894998u;
constexpr std::uint32_t kHolderSlot = 0xC83AE766u;
constexpr std::uint32_t kPartSlot = 0x58DD14DAu;
constexpr std::uint32_t kMaxGroups = 4096;

std::mutex g_mutex;
std::optional<std::uint64_t> g_balance;
std::atomic<bool> g_busy{};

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

template<typename T>
bool read(std::uintptr_t at, T& out) {
    return at > 0xFFFF && !process_memory::read(at, {reinterpret_cast<char*>(&out), sizeof(T)});
}

struct Account {
    std::uint64_t total{};
    std::uintptr_t main{};   // Address of the main part's amount, 0 unless exactly one.
    std::uintptr_t other{};  // Address of the last other part's amount.
    int parts{};
};

std::uintptr_t find_inventory(std::uintptr_t manager, std::uint32_t id) {
    std::uint32_t count{};
    std::uint64_t groups{};
    if (!read(manager + 0x77C8, count) || !read(manager + 0x77D0, groups) || !count || count > kMaxGroups) return 0;
    constexpr std::size_t slot = 16, group_size = 16 + 16 * slot;
    std::uint8_t group[group_size];
    for (std::uint32_t i = 0; i < count; ++i) {
        if (process_memory::read(static_cast<std::uintptr_t>(groups) + i * group_size,
                {reinterpret_cast<char*>(group), group_size})) return 0;
        for (int s = 0; s < 16; ++s) {
            if (group[s] & 0x80) continue;   // empty or deleted
            std::uint32_t key{};
            std::uint64_t value{};
            std::memcpy(&key, group + 16 + s * slot, 4);
            std::memcpy(&value, group + 16 + s * slot + 8, 8);
            if (key == id) return static_cast<std::uintptr_t>(value);
        }
    }
    return 0;
}

std::optional<Account> find_account(std::uintptr_t base) {
    std::uint64_t manager{};
    if (!read(base + kManagerRva, manager) || !manager) return std::nullopt;
    const auto inventory = find_inventory(static_cast<std::uintptr_t>(manager), kJason);
    std::uint64_t items{}, groups{};
    std::uint32_t count{};
    if (!inventory || !read(inventory + 0x10, items) || !read(static_cast<std::uintptr_t>(items) + 0x60, count) ||
        !read(static_cast<std::uintptr_t>(items) + 0x68, groups) || !count || count > kMaxGroups)
        return std::nullopt;

    const auto cash_name = joaat("currency_cash"), cash_category = joaat("currency");
    constexpr std::size_t slot = 24, group_size = 16 + 16 * slot;
    std::uint8_t group[group_size];
    Account account;
    int mains = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (process_memory::read(static_cast<std::uintptr_t>(groups) + i * group_size,
                {reinterpret_cast<char*>(group), group_size})) return std::nullopt;
        for (int s = 0; s < 16; ++s) {
            if (group[s] & 0x80) continue;
            std::uint64_t item{};
            std::memcpy(&item, group + 16 + s * slot + 16, 8);
            std::uint64_t definition{};
            std::uint32_t name{}, category{};
            if (!read(static_cast<std::uintptr_t>(item) + 0x38, definition) ||
                !read(static_cast<std::uintptr_t>(definition) + 0x08, name) ||
                !read(static_cast<std::uintptr_t>(definition) + 0x10, category) ||
                name != cash_name || category != cash_category) continue;
            // item <- part (slot kPartSlot) <- holder (bank_checking, slot kHolderSlot) <- root of the map.
            std::uint64_t part{}, holder{}, root{}, above = 1, part_def{}, holder_def{}, amount{};
            std::uint32_t part_slot{}, holder_slot{}, part_name{}, holder_name{};
            if (!read(static_cast<std::uintptr_t>(item) + 0x30, part) || !part ||
                !read(static_cast<std::uintptr_t>(part) + 0x30, holder) || !holder ||
                !read(static_cast<std::uintptr_t>(holder) + 0x30, root) || !root ||
                !read(static_cast<std::uintptr_t>(root) + 0x30, above) || above != 0) continue;
            if (!read(static_cast<std::uintptr_t>(holder) + 0x38, holder_def) ||
                !read(static_cast<std::uintptr_t>(holder_def) + 0x08, holder_name) || holder_name != kBankDef ||
                !read(static_cast<std::uintptr_t>(holder) + 0x40, holder_slot) || holder_slot != kHolderSlot ||
                !read(static_cast<std::uintptr_t>(part) + 0x40, part_slot) || part_slot != kPartSlot ||
                !read(static_cast<std::uintptr_t>(part) + 0x38, part_def) ||
                !read(static_cast<std::uintptr_t>(part_def) + 0x08, part_name) ||
                !read(static_cast<std::uintptr_t>(item) + 0x18, amount)) continue;
            account.total += amount;
            ++account.parts;
            if (part_name == kBankMainPart) {
                account.main = static_cast<std::uintptr_t>(item) + 0x18;
                ++mains;
            } else {
                account.other = static_cast<std::uintptr_t>(item) + 0x18;
            }
            char line[128];
            std::snprintf(line, sizeof(line), "Bank: part 0x%08X holds %llu.", part_name,
                static_cast<unsigned long long>(amount));
            gta6master_log::write(line);
        }
    }
    if (!account.parts) return std::nullopt;
    if (mains != 1) account.main = 0;
    // Seen in game: an account whose only part is not the main part FRO knew. A single part is the account.
    if (!account.main && account.parts == 1) account.main = account.other;
    return account;
}

void store_balance(std::optional<std::uint64_t> value) {
    std::lock_guard lock(g_mutex);
    g_balance = value;
}

bool queue(std::function<Text(std::uintptr_t)> job) {
    if (!available() || g_busy.exchange(true)) return false;
    if (!native_invoker::queue([job = std::move(job)] {
        const auto base = native_invoker::game_image_base();
        Text result = Text::BankNotFound;
#if defined(_MSC_VER)
        __try {
#endif
            result = job(base);
#if defined(_MSC_VER)
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            result = Text::BankFailed;
        }
#endif
        game_features::report_status(result);
        g_busy.store(false);
    })) {
        g_busy.store(false);
        return false;
    }
    return true;
}

Text do_refresh(std::uintptr_t base) {
    const auto account = find_account(base);
    store_balance(account ? std::optional{account->total} : std::nullopt);
    return account ? Text::BankRead : Text::BankNotFound;
}

Text do_fill(std::uintptr_t base, std::uint64_t limit) {
    const auto account = find_account(base);
    if (!account) {
        store_balance(std::nullopt);
        gta6master_log::write("Bank: the BuckMe account was not found in Jason's inventory.");
        return Text::BankNotFound;
    }
    store_balance(account->total);
    if (account->total >= limit) return Text::BankAlreadyFull;
    std::uint64_t before{};
    if (!account->main || !read(account->main, before)) {
        gta6master_log::write("Bank: found " + std::to_string(account->parts) +
            " parts but no single part to write to.");
        return Text::BankNotFound;
    }
    const auto target = before + (limit - account->total);
    if (target > 0xFFFFFFFFull) return Text::BankFailed;
    // The amount is a 32-bit field (FRO writes 32 bits); the upper half is left alone.
    const auto value = static_cast<std::uint32_t>(target);
    if (process_memory::write(account->main, {reinterpret_cast<const char*>(&value), sizeof(value)}))
        return Text::BankFailed;
    std::uint32_t check{};
    if (!read(account->main, check) || check != value) return Text::BankFailed;
    store_balance(limit);
    gta6master_log::write("Bank: " + std::to_string(account->total) + " -> " + std::to_string(limit) + ".");
    return Text::BankFilled;
}

// Consumables (from Save Garage, github.com/NotHGM/save-garage, GPL-3.0-or-later): each one a character
// carries is an item at slot "slotid_pocket" under that character's row ("slotid_character_0" is Lucia,
// "_1" Jason) in the shared item map. A carried one is raised to the most the game itself has been seen
// to write; one the character doesn't carry has no item and is left alone.
struct Consumable {
    const char* name;
    std::uint32_t most;
};
constexpr Consumable kConsumables[]{
    {"consumable_pocket_bullshark_001", 3}, {"consumable_pocket_pills_001", 5},
    {"consumable_pocket_cigarettes_001", 40}, {"consumable_pocket_cigars_001", 3},
    {"consumable_pocket_vape_001", 2}, {"consumable_pocket_weed_420", 1},
    {"consumable_pocket_manifestick_001", 5}, {"consumable_pocket_manifestick_002", 5}};

Text do_fill_consumables(std::uintptr_t base) {
    std::uint64_t manager{};
    if (!read(base + kManagerRva, manager) || !manager) return Text::ConsumablesNone;
    const auto inventory = find_inventory(static_cast<std::uintptr_t>(manager), kJason);
    std::uint64_t items{}, groups{};
    std::uint32_t count{};
    if (!inventory || !read(inventory + 0x10, items) || !read(static_cast<std::uintptr_t>(items) + 0x60, count) ||
        !read(static_cast<std::uintptr_t>(items) + 0x68, groups) || !count || count > kMaxGroups)
        return Text::ConsumablesNone;
    const auto pocket = joaat("slotid_pocket");
    const auto lucia = joaat("slotid_character_0"), jason = joaat("slotid_character_1");
    constexpr std::size_t slot = 24, group_size = 16 + 16 * slot;
    std::uint8_t group[group_size];
    int raised = 0, carried = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        if (process_memory::read(static_cast<std::uintptr_t>(groups) + i * group_size,
                {reinterpret_cast<char*>(group), group_size})) return Text::ConsumablesNone;
        for (int s = 0; s < 16; ++s) {
            if (group[s] & 0x80) continue;
            std::uint64_t item{}, definition{}, parent{};
            std::memcpy(&item, group + 16 + s * slot + 16, 8);
            std::uint32_t name{}, item_slot{}, parent_slot{}, amount{};
            if (!read(static_cast<std::uintptr_t>(item) + 0x38, definition) ||
                !read(static_cast<std::uintptr_t>(definition) + 0x08, name)) continue;
            const Consumable* wanted = nullptr;
            for (const auto& c : kConsumables) if (joaat(c.name) == name) wanted = &c;
            if (!wanted || !read(static_cast<std::uintptr_t>(item) + 0x40, item_slot) || item_slot != pocket ||
                !read(static_cast<std::uintptr_t>(item) + 0x30, parent) || !parent ||
                !read(static_cast<std::uintptr_t>(parent) + 0x40, parent_slot) ||
                (parent_slot != lucia && parent_slot != jason) ||
                !read(static_cast<std::uintptr_t>(item) + 0x18, amount) || amount == 0)
                continue;
            ++carried;
            if (amount >= wanted->most) continue;
            const auto at = static_cast<std::uintptr_t>(item) + 0x18;
            const std::uint32_t value = wanted->most;
            if (process_memory::write(at, {reinterpret_cast<const char*>(&value), sizeof(value)})) continue;
            std::uint32_t check{};
            if (read(at, check) && check == value) {
                ++raised;
                gta6master_log::write(std::string("Consumables: ") + wanted->name + " " + std::to_string(amount) +
                    " -> " + std::to_string(value) + (parent_slot == lucia ? " (Lucia)." : " (Jason)."));
            }
        }
    }
    if (!carried) return Text::ConsumablesNone;
    return raised ? Text::ConsumablesFilled : Text::ConsumablesAlreadyFull;
}

} // namespace

bool fill_consumables() {
    return queue([](std::uintptr_t base) { return do_fill_consumables(base); });
}


bool available() noexcept {
    return native_invoker::ready() && native_invoker::game_image_base() != 0;
}

bool refresh() {
    return queue([](std::uintptr_t base) { return do_refresh(base); });
}

bool fill(int level) {
    level = std::clamp(level, 0, static_cast<int>(std::size(kLimits)) - 1);
    const auto limit = kLimits[level];
    return queue([limit](std::uintptr_t base) { return do_fill(base, limit); });
}

std::optional<std::uint64_t> balance() noexcept {
    std::lock_guard lock(g_mutex);
    return g_balance;
}

} // namespace bank_account

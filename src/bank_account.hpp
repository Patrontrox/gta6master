#pragma once

// BuckMe current account. The inventory layout comes from FRO Trainer's research
// (github.com/fraustiz/fro-trainer, MIT, Copyright (c) 2026 Fraustiz), matched in game on
// 2026-12-02 against the balance the BuckMe app showed. Scarlett 1.0.2.1 only.

#include <cstdint>
#include <optional>

namespace bank_account {

// The account's limit at each BuckMe level, lowest first. Above it the game refuses to pay from the account.
inline constexpr std::uint64_t kLimits[]{5000, 15000, 100000, 500000, 2000000};

bool available() noexcept;
bool refresh();                 // Reads the balance on the game thread.
bool fill(int level);           // Tops the account up to kLimits[level].
std::optional<std::uint64_t> balance() noexcept;
bool fill_consumables();       // Raises the consumables Jason and Lucia carry to the most the game allows.   // Last balance read, if any.

} // namespace bank_account

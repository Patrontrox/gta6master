#pragma once

// Ammo and damage hooks (Xbox build 1794606036 only): unlimited ammo for the player's own weapons (clip and
// reserve), "jam everyone else's guns", and invincibility that drops the damage events aimed at the player.
//
// Ported from FRO Trainer (github.com/fraustiz/fro-trainer, MIT, Copyright (c) 2026 Fraustiz),
// src/games/gta6/vi_combat_hooks.h, which takes its addresses and layouts from KillianG's gta6-mod-sdk (MIT).
// Every hooked function's bytes are checked before it is hooked; with a switch off a detour passes the call through.

namespace combat_hooks {

bool available() noexcept;              // The hooks could be created for this game build.
void set_ammo_lock(bool on) noexcept;   // Script thread.
void set_jam_others(bool on) noexcept;  // Script thread.
void set_damage_block(bool on) noexcept;// Script thread.
void tick() noexcept;                   // Script thread: reads the player's ped again while an ammo switch is on.
void shutdown() noexcept;               // Before MinHook is uninitialised.

} // namespace combat_hooks

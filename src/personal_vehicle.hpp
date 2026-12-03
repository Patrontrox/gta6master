#pragma once

// Jason's personal vehicle: makes the vehicle Jason is in his personal car, through the story's own
// vehicle service, the way the game does when the shop grants one.
//
// The script VM caller is ported from scripthook-vi (github.com/modpapi/scripthook-vi,
// GPL-3.0-or-later) and FRO Trainer (github.com/fraustiz/fro-trainer, MIT): the game's script_call
// is hooked, and after the main story thread's outermost call returns, story functions are called
// on that thread. Only Jason has this service in the story scripts; Lucia has none we know of.

namespace personal_vehicle {

bool available() noexcept;          // The hook is in place (or can be) for this game build.
bool make_current_vehicle_personal();
void shutdown() noexcept;            // Before MinHook is uninitialised.

} // namespace personal_vehicle

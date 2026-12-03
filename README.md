# GTAVI Master

English | [简体中文](README.zh-CN.md)

gta6master is an open-source GTA VI single-player trainer for Windows x64. The current Native runtime targets Scarlett `1.0.2.1` under VIctory. The loader attaches the accompanying `gta6master.dll` to the VIctory runner that owns the selected game window. The trainer draws its menu in a separate Win32/D3D11 window alongside VIctory's F1 and F3 panels.

## Running the trainer

The archive includes a Chinese quick-start guide covering player controls, language selection, updates, and troubleshooting. [Usage guide](使用说明.txt)

1. Start VIctory and enter Story Mode. Run `gta6master.exe` with `gta6master.dll` in the same folder.
2. Select the game window and click **Inject DLL**. If you have multiple windows, use the title and PID to select the right one.
3. Return to the game and press **Insert** to open the menu. Drag the title bar to move it. Press **Insert** or **Esc** to close it.
4. To unload the trainer while VIctory keeps running, select the loaded instance and click **Unload DLL**.

The loader refreshes every 2.5 seconds. Click **Refresh** to update the list immediately. The loader identifies VIctory by the runner executable name, so window titles such as `Americas | VIctory` work with the expected executable name.

The CLI provides the same operations.

```powershell
.\gta6master-cli.exe list
.\gta6master-cli.exe attach <PID>
.\gta6master-cli.exe detach <PID>
```

## Interface language

In the loader, use **Language** (中文界面为 **语言**) to select **System default**, **English**, or **简体中文**. The loader updates immediately and saves the selection for your Windows account. The in-game menu applies it the next time you open the menu with **Insert**.

**System default** follows the Windows display language and falls back to English for unsupported languages. The in-game menu also falls back to English if neither Microsoft YaHei nor SimSun is available. The language setting covers the built-in interface. Command-line output, diagnostic details, and Lua script text appear in their original language.

The translation catalog stores both languages for each built-in string. Keep format placeholders and the ImGui identifier after `###` consistent across translations. [Translation catalog](src/translations.inc)

## Features

### Menu redesign (2026-12)

- New layout: sidebar navigation, header with runtime indicator, grouped cards, switch-style toggles, health/stamina meters, footer status bar and fading notifications. Window enlarged to 900×640 (DPI-scaled).
- **Dashboard** page with vitals, a quick-action grid and the most-used toggles.
- **Settings** page: five accent themes, 80–140 % interface scale, notifications on/off. Settings (theme, last page, scale, teleport distance) persist in `%LOCALAPPDATA%\gta6master\menu.ini`.
- **Automation** page: auto-heal, never wanted, auto-repair and keep-clean for the current vehicle, and freeze clock. They run on the game script thread about once per second and keep working while the menu is hidden. They reuse Natives already used by the existing buttons.
- **Teleport forward** (1–200 m along the current heading) and **Return to previous position** (the position before the last trainer teleport) on Map and Dashboard.
- Vehicle spawner uses a searchable list (double-click to spawn); cash has $100k/$1M/$10M presets; Logs has a filter and highlights failures.

- **Give all weapons** (Weapons page and Dashboard) requests every weapon in the catalogue that the current build reports as valid, one at a time. Each is confirmed with `HAS_PED_GOT_WEAPON`, equipped with `SET_CURRENT_PED_WEAPON` (`0xAB6883F352096D4D`) and then filled with the existing current-weapon ammo refill, so the whole set is available in the weapon wheel. Sports items and equipment are optional. Progress is shown and the run can be stopped.
- **Vehicle ownership**: spawned vehicles can be marked as yours automatically (option on by default), and **Make current vehicle mine** does the same for the vehicle you are in. It clears the stolen flag (`0x200DA36593CD037E`, false) and sets the player-owned flag (`0x12C6863A44A5C057`, true), the same Natives as `examples/vehicle_flags.lua`. It does not register the vehicle in a garage.
- **Tracker removal** was reworked: it now runs as its own job after spawn detection (so it no longer keeps the spawn request open) and is also available for the current vehicle. The tracker part is read with the engine part accessor already used by the nitro feature; the unnamed Native `0x5F92584040AFFA8B` is only a fallback and any mismatch between both reads is logged. Every removal attempt is followed by a delayed readback, including the last one.

- **Persistence**: owned/spawned vehicles and **Keep current vehicle** call the unnamed handler `0xF7D1A79123E63D77` with `(vehicle, true, true)`. In the alphabetically ordered ENTITY handlers it sits between `SET_ENTITY_ANGULAR_VELOCITY` and `SET_ENTITY_CAN_BE_DAMAGED` and has the same 98-byte `(Entity, BOOL, BOOL)` stub as `SET_ENTITY_VISIBLE`, which matches `SET_ENTITY_AS_MISSION_ENTITY`. The result is read back with `IS_ENTITY_A_MISSION_ENTITY` and shown as confirmed or not confirmed.
- **My garage** (Vehicle page) stores vehicles in `%LOCALAPPDATA%\gta6master\garage.txt` (model and name). **Deliver to me** moves the original in front of you if it still exists in this session; otherwise it spawns the same model, owned, persistent and without tracker. Paint and modifications are not stored.

- **Performance pack** (Vehicle → Performance and Dashboard) fits turbo (`induction` 0xDA2AA669 → 0x03B0DBD7), transmission (`transmission` 0x03BC4FB4 → 0x20D4DD0A) and nitrous (`boost` 0xCF237743 → 0x587B20F4) with the existing part-add Native, then reads each category back. Categories are `joaat(slot)`; the part words come from Save Garage's documented upgrades, and the nitrous pair matches the part this trainer already installed. **Engine power** (x1–x50) uses `SET_VEHICLE_CHEAT_POWER_INCREASE`.
- **Ported from ViceMenu** ([vicehook](https://github.com/0x000NULL/vicehook), MIT, © 2026 Ethan Aldrich), using VicHook's NativeDB for this build: police/everyone ignore you, unlimited stamina, fast run, freeze, super jump, launch up, heal all vitals, bring/go to the other character; explosive bullets and one-shot kills on the aimed target, the game's cheat weapon sets; full repair, fix tyres, boost, stop, jump, doors, locks, lights, explode, seatbelt, invisible vehicle; into nearest vehicle, up/down 5 m; hour ±1 and presets, follow the PC clock; traffic and pedestrian density, no random police/trains/boats, pedestrians flee, gravity, rain, wind, back to normal weather, clear area, explosion ahead; clear screen effects, next radio track, stop camera shake; position and speed readout. Never wanted now also uses `CLEAR_PLAYER_WANTED_LEVEL` and `_SET_DISABLE_PLAYER_WANTED_LEVEL`.
- **Ported from FRO Trainer** ([fro-trainer](https://github.com/fraustiz/fro-trainer), MIT, © 2026 Fraustiz): BuckMe bank account filled up to the limit of your BuckMe level; charge or keep charged the special ability, unlimited breath underwater, walk through objects, clean blood/water/sweat, put out fire; burst tyres, flip upright, break doors, handbrake, burnout, hazard lights, alarm, full beam, top speed limit; around you (about 30 m): kill or stop pedestrians, explode, repair or launch vehicles, put out fires.
- **From Kaxus Menu / vice-runtime** ([vice-runtime](https://github.com/zzeerrzz/vice-runtime), GPL-3.0): vehicle parts editor (lists the parts the vehicle allows, install or remove each) and RGB paint. Experimental, not yet confirmed in game.
- **From Z-ROX** ([Z-ROX](https://github.com/Shaun-Fong/Z-ROX), GPL-3.0): play as Jason, Lucia or Mandy; Mandy's face with Lucia's clothes (switchable any time); clothes list, take off one or all, put back; 5 outfit slots; full wardrobe built from the game's item registry; "No NPCs". Experimental, not yet confirmed in game.
- **From scripthook-vi / FRO Trainer** ([scripthook-vi](https://github.com/modpapi/scripthook-vi), GPL-3.0; FRO, MIT): script VM caller and "Make this Jason's personal vehicle" through the story vehicle service (Jason only). Experimental, not yet confirmed in game.
- **From scripthook-vi** (GPL-3.0): real entity-pool walk for the "around you" actions, only damaged by the player, no gravity, auto-walk, accuracy, opacity, drop weapon, remove all ammo, hide weapons, keep weapons when dead, suicide, interior light, vehicle without gravity, wash, steering bias, random weather, the game's own area-loading teleport, a clone of the player; and the fix that VI headings are radians.
- **From Save Garage** (GPL-3.0): 20 of Lucia's saved outfits (9 PS5-tested) to wear in one click, and filling the consumables Jason and Lucia carry to the most the game allows.

These additions compile but have not yet been verified in-game.


User feedback (2026-11-30): health and vehicle spawning work, and the user reports no issues with the current features. References below to pending in-game verification describe the earlier static-analysis stage. No additional tests were run.

- **Session** displays the game process ID and log file path.
- **Logs** shows recent runtime messages.
- **Player** provides invincibility, stamina restoration, clearing the wanted level, setting the maximum wanted level, and teleporting to an active map waypoint. Teleport moves the player's current vehicle when occupied and the player when on foot. Native calls run on the game's script thread.
- **Set cash** on the **Player** tab sets the current player's cash balance to the entered nonnegative integer. The operation resolves the cash item from the current inventory on the game script thread and reads the amount back after writing it. A failure appears in the status and log.
- **Set wanted level** applies the selected level from 0 to 6 using `SET_PLAYER_WANTED_LEVEL` on the game script thread.
- **Health** on the **Player** tab shows the current and maximum health while the tab is open. **Restore health** uses the current maximum and reads health back after applying it.
- **Player protection and movement** adds six-part armour refill, prevent ragdoll, invisibility, extended underwater breathing and noclip. Close the menu for noclip movement: WASD, Space/Ctrl up/down, Shift for triple speed. It follows the camera and moves the occupied vehicle when applicable; movement pauses when the menu is open or the game loses focus.
- **Attributes** applies four attribute ranks (0–100) for Lucia or Jason, criminal record levels (0–3), and relationship points (0–100). Ranks update the paired statistics; criminal records use staged transitions and confirm the resulting game level. Relationship changes also synchronize the grade. These controls affect character progress.
- **Add cash through inventory transaction** adds the entered amount (1–10,000,000) through game-owned reward requests in batches of at most 100,000. Each batch waits for the expected balance before continuing. A timeout stops processing without resubmitting; a request already sent can still complete. The existing **Set cash** button continues to set a target balance directly.
- **Vehicle** provides repair, engine start/stop, cleaning, and uprighting while preserving the current heading. Enter the vehicle before using these actions.
- **Vehicle resources** adds normalized fuel/charge refill, bulletproof tyres, and a nitro kit with continuous refill. Nitro uses the game's existing controls; installation is confirmed by reading the fitted part. Leaving/changing vehicles, disabling the switch or unloading requests restoration of the original part. No replacement is repeatedly queued after a failure.
- **Vehicle spawning** embeds 329 candidate models with 24 established categories plus Other, case-insensitive display/internal-name search, and copying the occupied vehicle's model. Filtering preserves the selection; check **Selected** before spawning. Missing display names use internal names, and no external catalog file is required. Select an open space 5–30 metres ahead and click **Spawn vehicle ahead**. The game checks model validity and vehicle type, then loads the model before submitting one creation request and observing new matching vehicles nearby. **Stop waiting** releases the model request and stops observation; an accepted creation request may still complete. Copying a model does not copy modifications or damage, and spawning does not automatically seat the player. The 329 entries have not each been verified in-game; boats and aircraft need suitable locations, and trailers/trains may need a separate creation flow.
- **Weapons** lets you search by name or filter by category and request a single weapon for the current character. The menu reports when the weapon appears in inventory. Ammo refill acts on the equipped weapon, and infinite ammo clip has its own switch.
- **Stamina multipliers** on **Player** controls depletion and recharge from 0x to 5x. Current stamina is displayed alongside health. Use **Restore original multipliers** to undo the override.
- **Map** provides waypoint teleportation and named saved locations. Saving the same name updates its position and heading. Select a location to return to it or delete it. Locations are stored at `%LOCALAPPDATA%\gta6master\locations.txt` and shared between trainer sessions.
- **Map tools** adds direct XYZ/heading teleportation through the existing collision-loading flow, saved-location search (including comma-separated filters and `-` exclusions), coordinate preview, copying XYZ/heading to the clipboard, and loading a saved position into the coordinate editor. Deleting a saved location requires confirmation. Coordinate teleportation preserves the entered height; choose an unobstructed destination. These additions still require in-game verification.
- **Teleport loading** requests destination collision over several script updates, checks readiness and then applies coordinates and heading. Waypoints query ground height; saved locations keep their recorded height. Teleport can be cancelled, times out after 12 seconds, and stops on a character/vehicle change. Completion clears the streaming focus and checks the resulting coordinates.
- **World** provides hour/minute controls, slow motion from 0.1x to 1x, and weather selection from the game's loaded weather list. Unknown weather types are identified by their hash. Restore buttons return speed and weather to their previous settings.
- **Scripts** loads local Lua files that can add custom tabs and call game Natives. The archive includes [quick actions](examples/quick_actions.lua), [Native invocation](examples/native_invoke.lua), a [player-position probe](examples/position_probe.lua), and separate [vehicle stolen](examples/vehicle_flags.lua) and [player-owned](examples/vehicle_flags.lua) flag buttons.
- The DLL supports unloading and reloading through a dedicated stop event and `FreeLibraryAndExitThread`.

Temporary player and vehicle switches follow the current entity while the menu is hidden. Disabling, changing entity or unloading requests restoration of captured settings on the game script thread. A stalled script thread can prevent cleanup, which is recorded in the log. Cash and character progress changes persist as game changes rather than temporary switches. The PS5-derived additions were checked against the Scarlett image and compiled, without running tests or verifying their effects in-game. The full paint/mod catalogue is not included. Vehicle spawning currently provides a small model selection and nearby-vehicle detection rather than a complete model catalogue or a game completion receipt. [Reverse-engineering evidence and implementation limits](analysis/ps5-feature-port.md) · [Vehicle spawn IDB analysis](analysis/vehicle-spawn-scarlett.md)

## Lua scripting

Place Lua 5.4 source files in `%LOCALAPPDATA%\gta6master\scripts`, then select **Reload scripts** on the **Scripts** tab. Each `.lua` file can register one or more tabs. Script errors appear in the log and disable the affected script.

```lua
gta6master.register_tab("My menu", function(ui)
    ui.text("Single-player script example")
    if ui.button("Write to log") then
        gta6master.log("Menu button clicked")
    end
end)
```

Available controls are `ui.text`, `ui.button`, `ui.checkbox`, `ui.slider_int`, and `ui.separator`. Use `gta6master.on_tick(interval_ms, callback)` for tasks that run every 16 to 60,000 milliseconds, including while the menu is hidden. Use `gta6master.on_event(name, callback)` for `menu.open` and `menu.close`. The event callback receives the event name.

### Native calls

`gta6master.native.invoke(hash, signature, args, callback)` accepts a 64-bit hash as a Lua integer, a decimal string, or a hexadecimal string with a `0x` prefix. The script provides the signature. For example, `{ args = { "ped", "bool" }, returns = "void" }` describes arguments of the form `{ ped, true }`.

Supported types are `bool`, `int8/uint8`, `int16/uint16`, `int32/uint32`, `int64/uint64`, `float`, `double`, `pointer`, `string`, `guid`, `ped`, `entity`, and `vector3`. Pass pointer addresses as Lua integers or hexadecimal strings. The host passes string arguments as pointers to NUL-terminated buffers and returns `string` results as integer addresses. GUID, Ped, and Entity values use the array `{ low, high }` in both arguments and results. Indices `1` and `2` contain the low and high 64-bit Lua integers. Vector3 values use a three-number array. Each call can use up to 32 Native argument slots.

Queueing returns `true, request_id` on success or `nil, error` on failure. After execution the callback receives `true, result`, `true` for a `void` return, or `false, error`. [Native call example](examples/native_invoke.lua)

### Memory API

`gta6master.memory` provides asynchronous operations. Submission returns `true, request_id` or `nil, error`. An execution error reaches the callback as `false, error`.

| Function | Success callback |
| --- | --- |
| `find_pattern(module, section, pattern, callback)` | `callback(true, address)` |
| `read(address, type, callback)` | `callback(true, value)` |
| `write(address, type, value, callback)` | `callback(true)` |
| `read(address, "bytes", length, callback)` | `callback(true, data)` |
| `write(address, "bytes", data, callback)` | `callback(true)` |

`find_pattern` looks for a unique match in the readable regions of one PE section. Select `"game"` for the detected game image, `"self"` for the process's main executable, or provide the file name of a loaded module. For example, use `".text"` as the section and `"48 8B ?? 89"` as the pattern. Each `??` matches one byte. Patterns support up to 256 bytes. Zero matches and multiple matches produce separate errors.

Pass addresses as nonzero Lua integers, decimal strings, or hexadecimal strings with a `0x` prefix. Read and write support `bool`, `int8/uint8`, `int16/uint16`, `int32/uint32`, `int64/uint64`, `float`, `double`, and `pointer`. A `bool` occupies one byte and a pointer occupies eight bytes. Lua represents a `uint64` with its highest bit set as a signed integer with the same bit pattern. Raw transfers support 1 to 65,536 bytes in a Lua string, including embedded NUL bytes. Writes require writable, non-executable pages.

Pattern scans run on a dedicated worker. A separate memory worker processes reads and writes in submission order, and the Lua scheduler delivers the callbacks. Scans, memory transfers, and Native calls use separate queues. Chain dependent operations in their completion callbacks. The game can update the same data concurrently, so reads of several fields can reflect different game updates. Reloading scripts cancels their queued memory requests and drops their old callbacks. A write already in progress can still finish.

## Runtime and diagnostics

Logs are stored at `%LOCALAPPDATA%\gta6master\logs\gta6master-<PID>.log`. They include Native handler discovery, signature validation, hook installation, player Native checks, queueing, and unload status. A DLL logging thread writes to disk.

The Native runtime identifies Scarlett `1.0.2.1` using the PE timestamp and image size. It validates the Native stubs and script-update signatures before installing the MinHook hook. It resolves Native handlers from the PE exception directory and drains the Native queue from the hooked script-update function.

The local `game_scarlett_master.exe` has SHA-256 `E95020B2FA4A721DB3DF59FDECF75621730AC559D8835252F6C3B658D5A08993`. The health, vehicle repair, and ammo refill Native argument and return layouts were checked against this executable. Their gameplay effects still need in-game confirmation. Health uses the integer Native getters from the newer supplied Native list. [ScriptHookVI Native notes](https://github.com/larpingvibecoder/gta-vi-scripthook/blob/main/docs/natives-database.md) · [GTA VI Native database](https://github.com/OnlyMoisties/gta6-native-db)

The invincibility, stamina, and wanted-level hashes each matched once in `.text` of the tested Xbox image. Invincibility was verified in-game on this build. Stamina and wanted-level effects still need individual Xbox verification. The player controls call `SET_PED_STAMINA_FULL_FRACTION(ped, 1.0)`, `SET_PLAYER_WANTED_LEVEL(ped, 0)`, and `SET_MAX_WANTED_LEVEL(level)` for these actions.

## Building

GitHub Actions builds Windows x64 Release on pushes to `main`, pull requests targeting `main`, and manual runs. Open **Actions → Windows build**, select a successful run, and download **GTAVI-Master-windows-x64** from **Artifacts**. Extract the artifact to get the program ZIP, which includes the programs, usage guide, Lua examples, and licenses. The workflow uses `BUILD_TESTING=OFF`.

Install Visual Studio 2022 with the C++ desktop workload and CMake 3.24 or later. CMake builds Lua 5.4.8 statically. It verifies the dependency archives and uses local copies when present in the repository root.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
cmake -S . -B build/gta6master-package-build -G "Visual Studio 17 2022" -A x64 -DBUILD_TESTING=OFF
cmake --build build/gta6master-package-build --config Release --parallel
cmake --install build/gta6master-package-build --config Release --prefix build/gta6master-release
New-Item -ItemType Directory -Force build/gta6master-distribution
Copy-Item build/gta6master-release/gta6master.exe,build/gta6master-release/gta6master-cli.exe,build/gta6master-release/gta6master.dll,build/gta6master-release/README.md,build/gta6master-release/README.zh-CN.md,build/gta6master-release/LICENSE,build/gta6master-release/LICENSE-MIT-original.txt,build/gta6master-release/THIRD_PARTY_NOTICES.txt,build/gta6master-release/LICENSE-Dear-ImGui.txt,build/gta6master-release/LICENSE-MinHook.txt,build/gta6master-release/LICENSE-Lua-5.4.txt build/gta6master-distribution
New-Item -ItemType Directory -Force build/gta6master-distribution/examples
Copy-Item build/gta6master-release/examples/quick_actions.lua build/gta6master-distribution/examples
Copy-Item build/gta6master-release/examples/native_invoke.lua,build/gta6master-release/examples/position_probe.lua,build/gta6master-release/examples/vehicle_flags.lua build/gta6master-distribution/examples
Compress-Archive -Path build/gta6master-distribution/* -DestinationPath build/gta6master-x64.zip -Force
```

The ZIP contains the project license (GPL-3.0-or-later), the original project's MIT license, the third-party notices, and the licenses for Dear ImGui v1.92.6, MinHook v1.3.4, and Lua 5.4.8. [Project license](LICENSE) · [Third-party notices](THIRD_PARTY_NOTICES.txt)

CTest uses a standalone Win32 host to exercise loading, startup logging, menu visibility, title-bar dragging, control hit testing, unloading, reloading, and the Lua memory API. Test **Insert** and **Esc** with the actual game window focused. In-game testing confirmed that the loader found the correct runner, the DLL loaded, the log recorded 6,818 Native handlers and hook initialization, and VIctory remained responsive.

## License

Since December 2026 gta6master is distributed under the GNU General Public License v3.0 or later ([LICENSE](LICENSE)), so GPL-3.0-compatible code can be merged in. The original project's MIT license is kept in [LICENSE-MIT-original.txt](LICENSE-MIT-original.txt) and the MIT notices of ported code in [THIRD_PARTY_NOTICES.txt](THIRD_PARTY_NOTICES.txt).

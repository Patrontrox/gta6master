#include "ipc.hpp"
#include "game_features.hpp"
#include "i18n.hpp"
#include "logger.hpp"
#include "lua_scripts.hpp"
#include "native_invoker.hpp"
#include "world_features.hpp"
#include "trainer_features.hpp"
#include "player_progress.hpp"
#include "vehicle_spawn.hpp"
#include "bank_account.hpp"
#include "vehicle_editor.hpp"
#include "combat_hooks.hpp"
#include "focus_lock.hpp"
#include "extra_features.hpp"
#include "character_features.hpp"
#include "personal_vehicle.hpp"

#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>
#include <thread>
#if defined(GTA6MASTER_TESTING)
#include <atomic>
#endif

#include <imgui.h>
#include <backends/imgui_impl_dx11.h>
#include <backends/imgui_impl_win32.h>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace {

using Microsoft::WRL::ComPtr;
using i18n::Text;

struct SavedModels {
    static constexpr wchar_t key[] = L"Software\\GTAVIMasterES\\Modelos";
    std::vector<std::size_t> models;
    bool error{};
    static std::wstring name(std::size_t i) {
        std::string id(vehicle_spawn::preset_internal_name(i));
        return {id.begin(), id.end()};
    }
    SavedModels() {
        for (std::size_t i = 1; i < vehicle_spawn::preset_count(); ++i) {
            DWORD value{}, size = sizeof(value);
            auto status = RegGetValueW(HKEY_CURRENT_USER, key, name(i).c_str(), RRF_RT_REG_DWORD, nullptr, &value, &size);
            if (status == ERROR_SUCCESS && value == 1) models.push_back(i);
            else if (status != ERROR_FILE_NOT_FOUND && status != ERROR_PATH_NOT_FOUND && status != ERROR_SUCCESS) error = true;
        }
    }
    void save(std::size_t i) {
        DWORD value = 1;
        error = RegSetKeyValueW(HKEY_CURRENT_USER, key, name(i).c_str(), REG_DWORD, &value, sizeof(value)) != ERROR_SUCCESS;
        if (!error) models.push_back(i);
    }
};
// Keys the menu can be opened with (ported from oakboat/gta6master).
constexpr UINT menu_hotkey_options[]{VK_INSERT, VK_F5, VK_HOME, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10, VK_END, VK_DELETE};
constexpr const char* menu_hotkey_names[]{"Insert", "F5", "Home", "F6", "F7", "F8", "F9", "F10", "End", "Delete"};

struct WeaponPreset {
    std::uint32_t key;
    const char* name;
    int category;
};

constexpr WeaponPreset weapon_presets[]{
#include "weapon_catalog.inc"
};

constexpr const char* weapon_categories[][3]{
    {"Pistols", "手枪", "Pistolas"}, {"Revolvers", "左轮手枪", "Revólveres"}, {"Submachine Guns", "冲锋枪", "Subfusiles"},
    {"Shotguns", "霰弹枪", "Escopetas"}, {"Assault Rifles", "突击步枪", "Fusiles de asalto"}, {"Tactical Rifles", "战术步枪", "Fusiles tácticos"},
    {"Sniper Rifles", "狙击步枪", "Fusiles de francotirador"}, {"Machine Guns", "机枪", "Ametralladoras"}, {"Launchers", "发射器", "Lanzadores"},
    {"Explosives", "爆炸物", "Explosivos"}, {"Special", "特殊武器", "Especiales"}, {"Melee", "近战武器", "Cuerpo a cuerpo"},
    {"Sports", "运动装备", "Deportes"}, {"Equipment", "装备", "Equipamiento"},
};

std::string utf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (size <= 1) return {};
    std::string result(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, result.data(), size, nullptr, nullptr);
    result.resize(static_cast<std::size_t>(size - 1));
    return result;
}

#if defined(GTA6MASTER_TESTING)
std::atomic<bool> test_visibility_override{};
#endif

LRESULT CALLBACK menu_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
#if defined(GTA6MASTER_TESTING)
    // Let the desktop smoke test toggle visibility without stealing the user's focus.
    if (message == WM_APP + 1) {
        const bool visible = !test_visibility_override.load();
        test_visibility_override.store(visible);
        ShowWindow(window, visible ? SW_SHOW : SW_HIDE);
        lua_scripts::emit_event(visible ? "menu.open" : "menu.close");
        return 0;
    }
#endif
    if (message == WM_NCHITTEST && GetPropW(window, L"gta6master.speedometer.overlay"))
        return HTTRANSPARENT;
    if (message == WM_NCHITTEST) {
        const LRESULT hit = DefWindowProcW(window, message, wparam, lparam);
        if (hit != HTCLIENT) return hit;
        POINT point{
            static_cast<short>(LOWORD(lparam)),
            static_cast<short>(HIWORD(lparam)),
        };
        if (!ScreenToClient(window, &point)) return hit;
        const int drag_height = MulDiv(44, static_cast<int>(GetDpiForWindow(window)),
            USER_DEFAULT_SCREEN_DPI);
        if (point.y >= 0 && point.y < drag_height) return HTCAPTION;
        return hit;
    }
    if (message == WM_SYSCOMMAND && (wparam & 0xfff0) == SC_KEYMENU) return 0;
    if (message == WM_CLOSE) {
        ShowWindow(window, SW_HIDE);
        return 0;
    }
    if (ImGui::GetCurrentContext() && ImGui_ImplWin32_WndProcHandler(window, message, wparam, lparam)) {
        return 1;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

class Menu {
public:
    explicit Menu(HINSTANCE instance) : instance_(instance) {}
    ~Menu() {
        trainer_features::set_menu_window(nullptr);
        if (dx11_ready_) ImGui_ImplDX11_Shutdown();
        if (win32_ready_) ImGui_ImplWin32_Shutdown();
        if (context_) ImGui::DestroyContext(context_);
        if (device_context_) device_context_->ClearState();
        if (window_) DestroyWindow(window_);
        if (class_registered_) UnregisterClassW(gta6master_window_class, instance_);
    }

    bool initialize(HWND game) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = menu_proc;
        cls.hInstance = instance_;
        cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        cls.lpszClassName = gta6master_window_class;
        class_registered_ = RegisterClassW(&cls) != 0;
        if (!class_registered_) return false;

        dpi_scale_ = static_cast<float>(GetDpiForWindow(game)) / USER_DEFAULT_SCREEN_DPI;
        if (dpi_scale_ <= 0) dpi_scale_ = 1.0f;
        width_ = static_cast<int>(900 * dpi_scale_);
        height_ = static_cast<int>(640 * dpi_scale_);
        window_ = CreateWindowExW(WS_EX_TOOLWINDOW, gta6master_window_class,
            i18n::wide(language_, Text::AppTitle),
            WS_POPUP, 0, 0, width_, height_, game, nullptr, instance_, nullptr);
        if (!window_) return false;

        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.OutputWindow = window_;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        HRESULT result = create_device(D3D_DRIVER_TYPE_HARDWARE, desc);
        if (FAILED(result)) result = create_device(D3D_DRIVER_TYPE_WARP, desc);
        if (FAILED(result)) return false;

        ComPtr<ID3D11Texture2D> buffer;
        if (FAILED(swap_chain_->GetBuffer(0, IID_PPV_ARGS(&buffer))) ||
            FAILED(device_->CreateRenderTargetView(buffer.Get(), nullptr, &target_))) return false;
        buffer_width_ = width_;
        buffer_height_ = height_;
        ComPtr<IDXGIFactory> factory;
        if (SUCCEEDED(swap_chain_->GetParent(IID_PPV_ARGS(&factory)))) {
            factory->MakeWindowAssociation(window_, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
        }

        IMGUI_CHECKVERSION();
        context_ = ImGui::CreateContext();
        auto& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.LogFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        std::wstring windows_directory(MAX_PATH, L'\0');
        const UINT windows_directory_length = GetWindowsDirectoryW(
            windows_directory.data(), static_cast<UINT>(windows_directory.size()));
        if (windows_directory_length > 0 && windows_directory_length < windows_directory.size()) {
            windows_directory.resize(windows_directory_length);
            ImFontConfig font_config{};
            font_config.Flags |= ImFontFlags_NoLoadError;
            for (const auto* file : {L"msyh.ttc", L"simsun.ttc"}) {
                const auto font_path = utf8(windows_directory + L"\\Fonts\\" + file);
                if (io.Fonts->AddFontFromFileTTF(font_path.c_str(), 16.0f, &font_config)) {
                    chinese_font_available_ = true;
                    gta6master_log::write("Loaded menu font: " + utf8(file));
                    break;
                }
            }
        }
        if (!chinese_font_available_) {
            gta6master_log::write("No Chinese menu font was found. ImGui will use its default font (Chinese falls back to English).");
        }
        refresh_language();
        ImGui::StyleColorsDark();
        auto& style = ImGui::GetStyle();
        style.FontScaleDpi = dpi_scale_;
        style.FontSizeBase = 16.0f;
        style.WindowPadding = ImVec2(20, 16);
        style.ItemSpacing = ImVec2(10, 10);
        style.ItemInnerSpacing = ImVec2(8, 6);
        style.FramePadding = ImVec2(10, 7);
        style.FrameRounding = 7;
        style.GrabRounding = 7;
        style.GrabMinSize = 12;
        style.PopupRounding = 8;
        style.ChildRounding = 10;
        style.TabRounding = 7;
        style.ScrollbarRounding = 8;
        style.ScrollbarSize = 10;
        style.WindowRounding = 0;
        style.WindowBorderSize = 0;
        style.ChildBorderSize = 1;
        style.FrameBorderSize = 0;
        style.SeparatorTextBorderSize = 1;
        style.DisabledAlpha = 0.40f;
        load_settings();
        apply_theme();
        style.ScaleAllSizes(dpi_scale_);
        win32_ready_ = ImGui_ImplWin32_Init(window_);
        dx11_ready_ = win32_ready_ && ImGui_ImplDX11_Init(device_.Get(), device_context_.Get());
        return dx11_ready_;
    }

    void run(HWND game, HANDLE stop) {
        const auto down = [](UINT key) { return (GetAsyncKeyState(static_cast<int>(key)) & 0x8000) != 0; };
        bool previous_primary = down(menu_hotkey_primary_);
        bool previous_secondary = down(menu_hotkey_secondary_);
        bool previous_waypoint = down(waypoint_hotkey_);
        bool previous_escape = false;
        while (true) {
            const bool visible = IsWindowVisible(window_) != FALSE;
            const auto timeout = visible ? 12u : 30u;
            const DWORD wait = MsgWaitForMultipleObjects(1, &stop, FALSE, timeout, QS_ALLINPUT);
            if (wait == WAIT_OBJECT_0 || wait == WAIT_FAILED || !IsWindow(game)) break;
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                if (message.message == WM_QUIT) return;
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            const auto foreground = GetForegroundWindow();
            const bool primary = down(menu_hotkey_primary_);
            const bool secondary = down(menu_hotkey_secondary_);
            const bool waypoint = down(waypoint_hotkey_);
            const bool escape = down(VK_ESCAPE);
            const bool menu_pressed = (primary && !previous_primary) || (secondary && !previous_secondary);
            const bool waypoint_pressed = waypoint && !previous_waypoint;
            const bool escape_pressed = escape && !previous_escape;
            previous_primary = primary;
            previous_secondary = secondary;
            previous_waypoint = waypoint;
            previous_escape = escape;

            if (IsWindowVisible(window_) && overlay_active_) {
                if (menu_pressed && foreground == game) {
                    open(game);
                } else if (IsIconic(game) || foreground != game) {
                    ShowWindow(window_, SW_HIDE);
                } else if (FAILED(draw())) {
                    break;
                }
            } else if (IsWindowVisible(window_)) {
#if defined(GTA6MASTER_TESTING)
                const bool test_override = test_visibility_override.load();
#else
                constexpr bool test_override = false;
#endif
                if ((menu_pressed && (foreground == window_ || foreground == game)) ||
                    (escape_pressed && foreground == window_)) {
                    close(game);
                } else if (!test_override &&
                           (IsIconic(game) || (foreground != window_ && foreground != game))) {
                    ShowWindow(window_, SW_HIDE);
                } else if (FAILED(draw())) {
                    break;
                }
            } else if (foreground == game && !IsIconic(game)) {
                if (menu_pressed) {
                    open(game);
                } else if (overlay_enabled_ && overlay_active_) {
                    show_speedometer_overlay(game);
                    if (FAILED(draw())) break;
                } else if (waypoint_pressed) {
                    game_features::teleport_to_waypoint();
                }
            }
        }
        close(game, false);
    }

private:
    void refresh_language() {
        language_ = i18n::resolve(i18n::load_preference());
        if (!chinese_font_available_ && language_ == i18n::Language::SimplifiedChinese) language_ = i18n::Language::English;
    }

    HRESULT create_device(D3D_DRIVER_TYPE driver, const DXGI_SWAP_CHAIN_DESC& desc) {
        return D3D11CreateDeviceAndSwapChain(nullptr, driver, nullptr, 0, nullptr, 0,
            D3D11_SDK_VERSION, &desc, swap_chain_.ReleaseAndGetAddressOf(),
            device_.ReleaseAndGetAddressOf(), nullptr, device_context_.ReleaseAndGetAddressOf());
    }

    void open(HWND game) {
        trainer_features::set_menu_window(window_);
        const bool was_open = IsWindowVisible(window_) && !overlay_active_;
        overlay_active_ = false;
        RemovePropW(window_, L"gta6master.speedometer.overlay");
        set_window_interactive(true);
        if (!resize_window(width_, height_)) return;
        RECT bounds{};
        if (!GetWindowRect(game, &bounds)) return;
        MONITORINFO monitor{sizeof(MONITORINFO)};
        if (!GetMonitorInfoW(MonitorFromWindow(game, MONITOR_DEFAULTTONEAREST), &monitor)) return;
        const auto& work = monitor.rcWork;
        const auto x = std::clamp((bounds.left + bounds.right - width_) / 2,
            work.left, std::max(work.left, work.right - width_));
        const auto y = std::clamp((bounds.top + bounds.bottom - height_) / 2,
            work.top, std::max(work.top, work.bottom - height_));
        SetWindowPos(window_, HWND_NOTOPMOST, x, y, width_, height_, SWP_SHOWWINDOW);
        SetForegroundWindow(window_);
        refresh_language();
        if (!was_open) lua_scripts::emit_event("menu.open");
        draw();
    }

    // With the speedometer switched on, closing the menu leaves a small click-through strip over the game.
    void close(HWND game, bool allow_overlay = true) {
        const bool was_open = IsWindowVisible(window_) && !overlay_active_;
        if (was_open) lua_scripts::emit_event("menu.close");
        if (allow_overlay && overlay_enabled_ && IsWindow(game) && !IsIconic(game)) {
            if (GetForegroundWindow() == window_) SetForegroundWindow(game);
            show_speedometer_overlay(game);
            return;
        }
        overlay_active_ = false;
        RemovePropW(window_, L"gta6master.speedometer.overlay");
        if (GetForegroundWindow() == window_ && IsWindow(game)) SetForegroundWindow(game);
        ShowWindow(window_, SW_HIDE);
    }

    void set_window_interactive(bool interactive) {
        auto extended_style = static_cast<LONG_PTR>(GetWindowLongPtrW(window_, GWL_EXSTYLE));
        if (interactive) extended_style &= ~static_cast<LONG_PTR>(WS_EX_NOACTIVATE);
        else extended_style |= WS_EX_NOACTIVATE;
        SetWindowLongPtrW(window_, GWL_EXSTYLE, extended_style);
    }

    bool resize_window(int width, int height) {
        if (width == buffer_width_ && height == buffer_height_) return true;
        target_.Reset();
        device_context_->OMSetRenderTargets(0, nullptr, nullptr);
        if (FAILED(swap_chain_->ResizeBuffers(0, static_cast<UINT>(width), static_cast<UINT>(height),
                DXGI_FORMAT_UNKNOWN, 0))) return false;
        ComPtr<ID3D11Texture2D> buffer;
        if (FAILED(swap_chain_->GetBuffer(0, IID_PPV_ARGS(&buffer))) ||
            FAILED(device_->CreateRenderTargetView(buffer.Get(), nullptr, &target_))) return false;
        buffer_width_ = width;
        buffer_height_ = height;
        return true;
    }

    void show_speedometer_overlay(HWND game) {
        RECT bounds{};
        if (!GetWindowRect(game, &bounds)) return;
        const int overlay_width = static_cast<int>(320 * dpi_scale_);
        const int overlay_height = static_cast<int>(82 * dpi_scale_);
        if (!resize_window(overlay_width, overlay_height)) return;
        overlay_active_ = true;
        SetPropW(window_, L"gta6master.speedometer.overlay", reinterpret_cast<HANDLE>(1));
        set_window_interactive(false);
        const int x = bounds.left + (bounds.right - bounds.left - overlay_width) / 2;
        const int y = bounds.bottom - overlay_height - static_cast<int>(36 * dpi_scale_);
        SetWindowPos(window_, HWND_TOPMOST, x, y, overlay_width, overlay_height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }

    HRESULT draw_overlay() {
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
        constexpr auto overlay_flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoInputs;
        ImGui::Begin("gta6master-speedometer", nullptr, overlay_flags);
        if (const auto speed_kmh = trainer_features::current_vehicle_speed_kmh()) {
            const auto speed = speed_unit_ == 1 ? *speed_kmh * (1.0f / 1.609344f) : *speed_kmh;
            ImGui::Text(text(speed_unit_ == 1 ? Text::VehicleSpeedMph : Text::VehicleSpeedKmh), speed);
        } else {
            ImGui::TextDisabled("%s", text(Text::SpeedometerNoVehicle));
        }
        if (const auto condition = trainer_features::current_vehicle_engine_condition(); condition && condition->maximum > 0) {
            const auto percent = std::clamp(static_cast<int>(condition->current * 100.0f / condition->maximum + 0.5f), 0, 100);
            ImGui::SameLine();
            ImGui::Text(text(Text::VehicleEnginePercent), percent);
        }
        ImGui::End();
        ImGui::Render();
        constexpr float overlay_background[] = {0.071f, 0.078f, 0.094f, 1.0f};
        device_context_->OMSetRenderTargets(1, target_.GetAddressOf(), nullptr);
        device_context_->ClearRenderTargetView(target_.Get(), overlay_background);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        return swap_chain_->Present(0, 0);
    }

    void draw_weapon_acquisition() {
        const auto text = [this](Text key) { return i18n::utf8(language_, key); };
        const auto language_column = language_ == i18n::Language::Spanish ? 2 : language_ == i18n::Language::SimplifiedChinese ? 1 : 0;
        const char* all_categories = text(Text::SpawnAllCategories);
        if (ImGui::BeginCombo(text(Text::WeaponCategory),
                weapon_category_ < 0 ? all_categories : weapon_categories[weapon_category_][language_column])) {
            if (ImGui::Selectable(all_categories, weapon_category_ < 0)) weapon_category_ = -1;
            for (int i = 0; i < static_cast<int>(std::size(weapon_categories)); ++i) {
                if (ImGui::Selectable(weapon_categories[i][language_column], weapon_category_ == i))
                    weapon_category_ = i;
            }
            ImGui::EndCombo();
        }
        weapon_filter_.Draw(text(Text::WeaponSearch));
        const auto matches = [this](const WeaponPreset& weapon) {
            return (weapon_category_ < 0 || weapon.category == weapon_category_) &&
                weapon_filter_.PassFilter(weapon.name);
        };
        if (selected_weapon_ && !matches(*selected_weapon_)) selected_weapon_ = nullptr;
        if (ImGui::BeginCombo(text(Text::WeaponSelection),
                selected_weapon_ ? selected_weapon_->name : text(Text::WeaponSelectPrompt),
                ImGuiComboFlags_HeightLarge)) {
            bool found = false;
            for (const auto& weapon : weapon_presets) {
                if (!matches(weapon)) continue;
                found = true;
                ImGui::PushID(&weapon);
                if (ImGui::Selectable(weapon.name, selected_weapon_ == &weapon)) selected_weapon_ = &weapon;
                if (selected_weapon_ == &weapon) ImGui::SetItemDefaultFocus();
                ImGui::PopID();
            }
            if (!found) ImGui::TextDisabled("%s", text(Text::WeaponNoMatches));
            ImGui::EndCombo();
        }
        ImGui::BeginDisabled(!selected_weapon_ || !game_features::weapon_acquisition_available() ||
            game_features::weapon_acquisition_pending());
        if (ImGui::Button(text(Text::AcquireWeapon)) && selected_weapon_)
            game_features::acquire_weapon(selected_weapon_->key, static_cast<std::uint32_t>(weapon_ammo_));
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!selected_weapon_ || !game_features::weapon_equip_available());
        if (ImGui::Button(text(Text::EquipWeapon)) && selected_weapon_) game_features::equip_weapon(selected_weapon_->key);
        ImGui::EndDisabled();
        ImGui::SetNextItemWidth(200 * dpi_scale_);
        ImGui::SliderInt(text(Text::WeaponAmmoAmount), &weapon_ammo_, 0, 999);
    }

    void draw_map() {
        const auto text = [this](Text key) { return i18n::utf8(language_, key); };
        const auto now = GetTickCount64();
        if (now >= next_location_load_) {
            location_file_error_ = !saved_locations::load(locations_);
            next_location_load_ = now + 1000;
        }
        ImGui::BeginDisabled(!game_features::waypoint_teleport_available());
        if (ImGui::Button(text(Text::TeleportToWaypoint))) game_features::teleport_to_waypoint();
        ImGui::EndDisabled();
        ImGui::SeparatorText(text(Text::CoordinateTeleport));
        ImGui::InputFloat3(text(Text::DestinationCoordinates), destination_coordinates_, "%.3f");
        ImGui::InputFloat(text(Text::DestinationHeading), &destination_heading_, 1.0f, 10.0f, "%.2f");
        ImGui::TextWrapped("%s", text(Text::CoordinateTeleportHelp));
        const bool valid_destination = std::isfinite(destination_coordinates_[0]) &&
            std::isfinite(destination_coordinates_[1]) && std::isfinite(destination_coordinates_[2]) &&
            std::isfinite(destination_heading_);
        ImGui::BeginDisabled(!valid_destination || !game_features::location_controls_available() ||
            trainer_features::teleport_busy());
        if (ImGui::Button(text(Text::TeleportCoordinates))) {
            game_features::teleport_to_location({"", destination_coordinates_[0], destination_coordinates_[1],
                destination_coordinates_[2], destination_heading_});
        }
        ImGui::SameLine();
        if (ImGui::Button(text(Text::TeleportLoadArea)))
            extra_features::teleport_loading_area(destination_coordinates_[0], destination_coordinates_[1],
                destination_coordinates_[2]);
        ImGui::EndDisabled();
        ImGui::SeparatorText(text(Text::SavedLocations));
        ImGui::InputText(text(Text::LocationName), location_name_, sizeof(location_name_));
        ImGui::BeginDisabled(!game_features::location_controls_available());
        if (ImGui::Button(text(Text::SaveCurrentLocation))) game_features::save_current_location(location_name_);
        ImGui::EndDisabled();
        if (location_file_error_) ImGui::TextWrapped("%s", text(Text::LocationFileFailed));
        location_filter_.Draw(text(Text::LocationSearch));
        if (ImGui::BeginListBox("##locations", ImVec2(-1, 160 * dpi_scale_))) {
            for (const auto& location : locations_) {
                if (!location_filter_.PassFilter(location.name.c_str())) continue;
                if (ImGui::Selectable(location.name.c_str(), selected_location_ == location.name)) {
                    selected_location_ = location.name;
                }
            }
            ImGui::EndListBox();
        }
        const auto selected = std::find_if(locations_.begin(), locations_.end(), [this](const auto& location) {
            return location.name == selected_location_;
        });
        if (selected != locations_.end()) {
            ImGui::Text("X %.3f  Y %.3f  Z %.3f", selected->x, selected->y, selected->z);
            ImGui::Text(text(Text::SavedHeadingValue), selected->heading);
            if (ImGui::Button(text(Text::EditDestination))) {
                destination_coordinates_[0] = selected->x;
                destination_coordinates_[1] = selected->y;
                destination_coordinates_[2] = selected->z;
                destination_heading_ = selected->heading;
            }
            ImGui::SameLine();
            if (ImGui::Button(text(Text::CopyCoordinates))) {
                char coordinates[192];
                std::snprintf(coordinates, sizeof(coordinates), "%.9g %.9g %.9g %.9g",
                    selected->x, selected->y, selected->z, selected->heading);
                ImGui::SetClipboardText(coordinates);
            }
        }
        ImGui::BeginDisabled(selected == locations_.end() || !game_features::location_controls_available() ||
            trainer_features::teleport_busy());
        if (ImGui::Button(text(Text::TeleportSavedLocation)) && selected != locations_.end()) {
            game_features::teleport_to_location(*selected);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(selected == locations_.end());
        if (ImGui::Button(text(Text::DeleteSavedLocation))) {
            pending_location_delete_ = selected_location_;
            ImGui::OpenPopup(text(Text::ConfirmLocationDelete));
        }
        ImGui::EndDisabled();
        if (ImGui::BeginPopupModal(text(Text::ConfirmLocationDelete), nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted(pending_location_delete_.c_str());
            if (ImGui::Button(text(Text::DeleteSavedLocation))) {
                game_features::remove_saved_location(pending_location_delete_);
                next_location_load_ = 0;
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button(text(Text::KeepLocation))) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }

    void draw_world() {
        const auto text = [this](Text key) { return i18n::utf8(language_, key); };
        const auto now = GetTickCount64();
        if (now >= next_world_refresh_) {
            world_features::refresh();
            next_world_refresh_ = now + 500;
        }
        const auto state = world_features::state();
        if (state && state->hour >= 0 && state->hour < 24 && state->minute >= 0 && state->minute < 60) {
            ImGui::Text(text(Text::GameClock), state->hour, state->minute);
        }
        ImGui::SliderInt(text(Text::ClockHour), &clock_hour_, 0, 23);
        ImGui::SliderInt(text(Text::ClockMinute), &clock_minute_, 0, 59);
        ImGui::BeginDisabled(!world_features::clock_available());
        if (ImGui::Button(text(Text::ApplyClock))) world_features::set_clock(clock_hour_, clock_minute_);
        ImGui::EndDisabled();
        ImGui::Separator();
        ImGui::SliderFloat(text(Text::TimeScale), &time_scale_, 0.1f, 1.0f, "%.2fx");
        ImGui::BeginDisabled(!world_features::time_scale_available());
        if (ImGui::Button(text(Text::ApplyTimeScale))) world_features::set_time_scale(time_scale_);
        ImGui::SameLine();
        if (ImGui::Button(text(Text::RestoreTimeScale))) world_features::restore_time_scale();
        ImGui::EndDisabled();
        ImGui::Separator();
        if (state && !state->weather_types.empty()) {
            if (std::find(state->weather_types.begin(), state->weather_types.end(), selected_weather_) == state->weather_types.end()) {
                selected_weather_ = state->weather_types.front();
            }
            const auto label = [&](std::uint32_t hash) {
                char buffer[96]{};
                sprintf_s(buffer, "%s (0x%08X)", text(world_features::weather_name(hash)), hash);
                return std::string(buffer);
            };
            if (ImGui::BeginCombo(text(Text::WeatherType), label(selected_weather_).c_str())) {
                for (const auto hash : state->weather_types) {
                    if (ImGui::Selectable(label(hash).c_str(), selected_weather_ == hash)) selected_weather_ = hash;
                }
                ImGui::EndCombo();
            }
            ImGui::BeginDisabled(!world_features::weather_available());
            if (ImGui::Button(text(Text::ApplyWeather))) world_features::set_weather(selected_weather_);
            ImGui::EndDisabled();
        } else {
            ImGui::TextWrapped("%s", text(Text::WeatherUnavailable));
        }
        ImGui::BeginDisabled(!world_features::weather_available());
        if (ImGui::Button(text(Text::RestoreWeather))) world_features::restore_weather();
        ImGui::EndDisabled();
    }

    // ---- Visual helpers --------------------------------------------------------------------

    static ImVec4 accent_color(int theme) {
        static constexpr ImVec4 accents[]{
            {0.62f, 0.47f, 1.00f, 1.0f}, {0.20f, 0.78f, 0.95f, 1.0f}, {0.24f, 0.85f, 0.55f, 1.0f},
            {1.00f, 0.71f, 0.25f, 1.0f}, {1.00f, 0.40f, 0.55f, 1.0f},
        };
        return accents[std::clamp(theme, 0, static_cast<int>(std::size(accents)) - 1)];
    }

    static ImVec4 mix(ImVec4 a, ImVec4 b, float t) {
        return ImVec4(a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t);
    }

    void apply_theme() {
        auto& style = ImGui::GetStyle();
        auto* colors = style.Colors;
        const ImVec4 accent = accent_color(theme_);
        const ImVec4 base(0.055f, 0.062f, 0.082f, 1.0f);
        const ImVec4 panel(0.082f, 0.092f, 0.120f, 1.0f);
        const ImVec4 frame(0.115f, 0.128f, 0.165f, 1.0f);
        colors[ImGuiCol_Text] = ImVec4(0.92f, 0.93f, 0.96f, 1.0f);
        colors[ImGuiCol_TextDisabled] = ImVec4(0.52f, 0.55f, 0.62f, 1.0f);
        colors[ImGuiCol_WindowBg] = base;
        colors[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
        colors[ImGuiCol_PopupBg] = ImVec4(0.09f, 0.10f, 0.13f, 0.98f);
        colors[ImGuiCol_Border] = ImVec4(1, 1, 1, 0.07f);
        colors[ImGuiCol_FrameBg] = frame;
        colors[ImGuiCol_FrameBgHovered] = mix(frame, accent, 0.18f);
        colors[ImGuiCol_FrameBgActive] = mix(frame, accent, 0.30f);
        colors[ImGuiCol_Button] = mix(frame, accent, 0.10f);
        colors[ImGuiCol_ButtonHovered] = mix(frame, accent, 0.45f);
        colors[ImGuiCol_ButtonActive] = accent;
        colors[ImGuiCol_Header] = mix(panel, accent, 0.28f);
        colors[ImGuiCol_HeaderHovered] = mix(panel, accent, 0.40f);
        colors[ImGuiCol_HeaderActive] = mix(panel, accent, 0.55f);
        colors[ImGuiCol_CheckMark] = accent;
        colors[ImGuiCol_SliderGrab] = accent;
        colors[ImGuiCol_SliderGrabActive] = mix(accent, ImVec4(1, 1, 1, 1), 0.25f);
        colors[ImGuiCol_Separator] = ImVec4(1, 1, 1, 0.08f);
        colors[ImGuiCol_SeparatorHovered] = accent;
        colors[ImGuiCol_SeparatorActive] = accent;
        colors[ImGuiCol_Tab] = panel;
        colors[ImGuiCol_TabHovered] = mix(panel, accent, 0.45f);
        colors[ImGuiCol_TabSelected] = mix(panel, accent, 0.32f);
        colors[ImGuiCol_TabSelectedOverline] = accent;
        colors[ImGuiCol_PlotHistogram] = accent;
        colors[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
        colors[ImGuiCol_ScrollbarGrab] = ImVec4(1, 1, 1, 0.10f);
        colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(1, 1, 1, 0.18f);
        colors[ImGuiCol_ScrollbarGrabActive] = accent;
        colors[ImGuiCol_NavCursor] = accent;
        colors[ImGuiCol_TextSelectedBg] = ImVec4(accent.x, accent.y, accent.z, 0.35f);
    }

    static const char* visible_end(const char* label) {
        const char* id = std::strstr(label, "##");
        return id ? id : label + std::strlen(label);
    }

    std::string plain(Text key) const {
        const char* label = text(key);
        return std::string(label, visible_end(label));
    }

    void hint(const char* value) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
        ImGui::TextWrapped("%s", value);
        ImGui::PopStyleColor();
    }

    // iOS-style switch. Returns true when the value changed.
    bool toggle(const char* label, bool* value) {
        ImGui::PushID(label);
        const float height = ImGui::GetFrameHeight() * 0.82f;
        const float width = height * 1.85f;
        const ImVec2 position = ImGui::GetCursorScreenPos();
        bool changed = false;
        if (ImGui::InvisibleButton("##switch", ImVec2(width, height))) {
            *value = !*value;
            changed = true;
        }
        const bool hovered = ImGui::IsItemHovered();
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec4 accent = accent_color(theme_);
        ImVec4 track = *value ? accent : ImVec4(0.22f, 0.24f, 0.30f, 1.0f);
        if (hovered) track = mix(track, ImVec4(1, 1, 1, 1), 0.10f);
        draw->AddRectFilled(position, ImVec2(position.x + width, position.y + height),
            ImGui::GetColorU32(track), height * 0.5f);
        const float radius = height * 0.5f - 2.5f;
        const float knob_x = *value ? position.x + width - radius - 2.5f : position.x + radius + 2.5f;
        draw->AddCircleFilled(ImVec2(knob_x, position.y + height * 0.5f), radius,
            ImGui::GetColorU32(ImVec4(1, 1, 1, 1)));
        ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x * 1.5f);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(label, visible_end(label));
        if (ImGui::IsItemClicked()) {
            *value = !*value;
            changed = true;
        }
        ImGui::PopID();
        return changed;
    }

    bool begin_card(const char* title) {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.082f, 0.092f, 0.120f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f * dpi_scale_);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(16 * dpi_scale_, 14 * dpi_scale_));
        const bool open = ImGui::BeginChild(title, ImVec2(0, 0),
            ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders);
        ImGui::PushStyleColor(ImGuiCol_Text, accent_color(theme_));
        ImGui::TextUnformatted(title, visible_end(title));
        ImGui::PopStyleColor();
        ImGui::Spacing();
        return open;
    }

    void end_card() {
        ImGui::EndChild();
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
        ImGui::Spacing();
    }

    // Button that fills a fraction of the content width; used for action grids.
    bool grid_button(const char* label, int columns, int index, bool enabled = true) {
        if (index % columns == 0) {
            const float spacing = ImGui::GetStyle().ItemSpacing.x;
            grid_width_ = (ImGui::GetContentRegionAvail().x - spacing * (columns - 1)) / columns;
        } else {
            ImGui::SameLine();
        }
        ImGui::BeginDisabled(!enabled);
        const bool clicked = ImGui::Button(label, ImVec2(grid_width_, 38 * dpi_scale_));
        ImGui::EndDisabled();
        return clicked;
    }

    void meter(const char* label, float current, float maximum, ImVec4 color) {
        const float fraction = maximum > 0 ? std::clamp(current / maximum, 0.0f, 1.0f) : 0.0f;
        ImGui::Text("%s", label);
        ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.5f);
        ImGui::TextDisabled("%.0f / %.0f", current, maximum);
        ImGui::PushStyleColor(ImGuiCol_PlotHistogram, color);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 6.0f * dpi_scale_);
        ImGui::ProgressBar(fraction, ImVec2(-1, 8 * dpi_scale_), "");
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
    }

    void extra_toggle(extra_features::Toggle feature, Text label) {
        bool value = extra_features::enabled(feature);
        ImGui::BeginDisabled(!extra_features::available());
        if (toggle(text(label), &value)) extra_features::set_enabled(feature, value);
        ImGui::EndDisabled();
    }

    void extra_button(extra_features::Action action, Text label, int columns, int index) {
        if (grid_button(text(label), columns, index, extra_features::available())) extra_features::run(action);
    }

    void player_toggle(trainer_features::Toggle feature, Text label) {
        bool value = trainer_features::enabled(feature);
        ImGui::BeginDisabled(!trainer_features::available(feature));
        if (toggle(text(label), &value)) trainer_features::set_enabled(feature, value);
        ImGui::EndDisabled();
    }

    void automation_toggle(game_features::Automation feature, Text label) {
        bool value = game_features::automation_enabled(feature);
        ImGui::BeginDisabled(!game_features::automation_available(feature));
        if (toggle(text(label), &value)) {
            game_features::set_automation(feature, value);
            save_settings();
        }
        ImGui::EndDisabled();
    }

    const char* text(Text key) const { return i18n::utf8(language_, key); }

    // ---- Settings ----------------------------------------------------------------------------

    static std::wstring settings_path() {
        wchar_t directory[MAX_PATH]{};
        const auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", directory, MAX_PATH);
        if (!length || length >= MAX_PATH) return {};
        return std::wstring(directory) + L"\\gta6master\\menu.ini";
    }

    void load_settings() {
        const auto path = settings_path();
        if (path.empty()) return;
        theme_ = static_cast<int>(GetPrivateProfileIntW(L"menu", L"theme", 0, path.c_str()));
        page_ = static_cast<int>(GetPrivateProfileIntW(L"menu", L"page", 0, path.c_str()));
        notifications_ = GetPrivateProfileIntW(L"menu", L"notifications", 1, path.c_str()) != 0;
        ui_scale_ = static_cast<float>(GetPrivateProfileIntW(L"menu", L"scale", 100, path.c_str())) / 100.0f;
        tp_forward_distance_ = static_cast<float>(GetPrivateProfileIntW(L"menu", L"tp_forward", 10, path.c_str()));
        theme_ = std::clamp(theme_, 0, 4);
        page_ = std::clamp(page_, 0, static_cast<int>(Page::Count) - 1);
        ui_scale_ = std::clamp(ui_scale_, 0.8f, 1.4f);
        tp_forward_distance_ = std::clamp(tp_forward_distance_, 1.0f, 500.0f);
        const auto key = [&](const wchar_t* name, UINT fallback) {
            const auto stored = static_cast<UINT>(GetPrivateProfileIntW(L"menu", name, static_cast<int>(fallback), path.c_str()));
            return std::find(std::begin(menu_hotkey_options), std::end(menu_hotkey_options), stored) ==
                std::end(menu_hotkey_options) ? fallback : stored;
        };
        menu_hotkey_primary_ = key(L"menu_key", VK_INSERT);
        menu_hotkey_secondary_ = key(L"menu_key2", VK_F5);
        waypoint_hotkey_ = key(L"waypoint_key", VK_F6);
        if (menu_hotkey_secondary_ == menu_hotkey_primary_) menu_hotkey_secondary_ = menu_hotkey_primary_ == VK_F5 ? VK_INSERT : VK_F5;
        if (waypoint_hotkey_ == menu_hotkey_primary_ || waypoint_hotkey_ == menu_hotkey_secondary_)
            for (const auto option : menu_hotkey_options)
                if (option != menu_hotkey_primary_ && option != menu_hotkey_secondary_) { waypoint_hotkey_ = option; break; }
        overlay_enabled_ = GetPrivateProfileIntW(L"menu", L"speedometer", 0, path.c_str()) != 0;
        speed_unit_ = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"menu", L"speed_unit", 0, path.c_str())), 0, 1);
    }

    void save_settings() const {
        const auto path = settings_path();
        if (path.empty()) return;
        CreateDirectoryW(path.substr(0, path.find_last_of(L'\\')).c_str(), nullptr);
        const auto write = [&](const wchar_t* key, int value) {
            WritePrivateProfileStringW(L"menu", key, std::to_wstring(value).c_str(), path.c_str());
        };
        write(L"theme", theme_);
        write(L"page", page_);
        write(L"notifications", notifications_ ? 1 : 0);
        write(L"scale", static_cast<int>(ui_scale_ * 100.0f + 0.5f));
        write(L"tp_forward", static_cast<int>(tp_forward_distance_));
        write(L"menu_key", static_cast<int>(menu_hotkey_primary_));
        write(L"menu_key2", static_cast<int>(menu_hotkey_secondary_));
        write(L"waypoint_key", static_cast<int>(waypoint_hotkey_));
        write(L"speedometer", overlay_enabled_ ? 1 : 0);
        write(L"speed_unit", speed_unit_);
    }

    // ---- Pages -------------------------------------------------------------------------------

    enum class Page { Dashboard, Player, Attributes, Vehicle, Weapons, Map, World, Automation, Scripts, Logs, Settings, Count };

    Text page_title(Page page) const {
        switch (page) {
        case Page::Dashboard: return Text::DashboardPage;
        case Page::Player: return Text::PlayerTab;
        case Page::Attributes: return Text::AttributesTab;
        case Page::Vehicle: return Text::VehicleTab;
        case Page::Weapons: return Text::WeaponsTab;
        case Page::Map: return Text::MapTab;
        case Page::World: return Text::WorldTab;
        case Page::Automation: return Text::AutomationPage;
        case Page::Scripts: return Text::ScriptsTab;
        case Page::Logs: return Text::LogsTab;
        default: return Text::SettingsPage;
        }
    }

    void refresh_health() {
        const auto now = GetTickCount64();
        if (now >= next_health_refresh_) {
            game_features::refresh_player_health();
            next_health_refresh_ = now + 500;
        }
    }

    void draw_vitals() {
        refresh_health();
        if (const auto health = game_features::player_health()) {
            meter(text(Text::HealthLabel), static_cast<float>(health->current), static_cast<float>(health->maximum),
                ImVec4(0.30f, 0.86f, 0.52f, 1.0f));
            if (health->stamina && health->maximum_stamina)
                meter(text(Text::StaminaLabel), *health->stamina, *health->maximum_stamina, ImVec4(0.30f, 0.66f, 1.0f, 1.0f));
        } else {
            ImGui::TextDisabled("%s", text(Text::HealthUnknown));
        }
    }

    void draw_dashboard() {
        if (begin_card(text(Text::StatusOverview))) {
            draw_vitals();
            if (const auto readout = extra_features::readout()) {
                ImGui::TextDisabled(text(Text::PositionReadout), readout->x, readout->y, readout->z);
                ImGui::TextDisabled(text(Text::SpeedReadout), readout->speed_kmh);
            }
        }
        end_card();
        if (begin_card(text(Text::QuickActions))) {
            int i = 0;
            if (grid_button(text(Text::RestoreHealth), 3, i++, game_features::health_available())) game_features::restore_health();
            if (grid_button(text(Text::RefillArmour), 3, i++, trainer_features::armour_available())) trainer_features::refill_armour();
            if (grid_button(text(Text::ClearWantedLevel), 3, i++, game_features::wanted_level_available())) game_features::clear_wanted_level();
            if (grid_button(text(Text::TeleportToWaypoint), 3, i++, game_features::waypoint_teleport_available())) game_features::teleport_to_waypoint();
            if (grid_button(text(Text::TeleportForward), 3, i++, game_features::location_controls_available()))
                game_features::teleport_forward(tp_forward_distance_);
            if (grid_button(text(Text::TeleportBack), 3, i++, game_features::previous_position_available()))
                game_features::teleport_to_previous_position();
            if (grid_button(text(Text::RepairVehicle), 3, i++, game_features::vehicle_repair_available())) game_features::repair_current_vehicle();
            if (grid_button(text(Text::RefillFuel), 3, i++, game_features::vehicle_fuel_value_available())) game_features::set_current_vehicle_fuel_value(1.0f);
            if (grid_button(text(Text::RefillCurrentWeapon), 3, i++, game_features::ammo_refill_available())) game_features::refill_current_weapon();
            if (grid_button(text(Text::GiveAllWeapons), 3, i++, game_features::give_all_weapons_available() &&
                    !game_features::give_all_weapons_busy() && !game_features::weapon_acquisition_pending()))
                game_features::give_all_weapons(loadout_weapons());
            if (grid_button(text(Text::MakeVehicleOwned), 3, i++, vehicle_spawn::ownership_available()))
                vehicle_spawn::make_current_vehicle_owned();
            if (grid_button(text(Text::RemoveCurrentTracker), 3, i++, vehicle_spawn::tracker_tools_available()))
                vehicle_spawn::remove_current_tracker();
            extra_button(extra_features::Action::PerformancePack, Text::PerformanceSection, 3, i++);
            extra_button(extra_features::Action::FullRepair, Text::FullRepair, 3, i++);
            extra_button(extra_features::Action::EnterNearestVehicle, Text::EnterNearestVehicle, 3, i++);
        }
        end_card();
        if (begin_card(text(Text::QuickToggles))) {
            bool invincible = game_features::invincibility_enabled();
            ImGui::BeginDisabled(!game_features::invincibility_available());
            if (toggle(text(Text::Invincibility), &invincible)) game_features::toggle_invincibility();
            ImGui::EndDisabled();
            automation_toggle(game_features::Automation::NeverWanted, Text::NeverWanted);
            automation_toggle(game_features::Automation::AutoHeal, Text::AutoHeal);
            bool infinite_ammo = game_features::infinite_ammo_enabled();
            ImGui::BeginDisabled(!game_features::infinite_ammo_available());
            if (toggle(text(Text::InfiniteAmmoClip), &infinite_ammo)) game_features::set_infinite_ammo(infinite_ammo);
            ImGui::EndDisabled();
            player_toggle(trainer_features::Toggle::NoRagdoll, Text::NoRagdoll);
            player_toggle(trainer_features::Toggle::Noclip, Text::Noclip);
        }
        end_card();
    }

    void draw_player() {
        if (begin_card(text(Text::PlayerSection))) {
            draw_vitals();
            ImGui::Spacing();
            int i = 0;
            if (grid_button(text(Text::RestoreHealth), 3, i++, game_features::health_available())) game_features::restore_health();
            if (grid_button(text(Text::RefillArmour), 3, i++, trainer_features::armour_available())) trainer_features::refill_armour();
            if (grid_button(text(Text::RestoreStamina), 3, i++, game_features::stamina_available())) game_features::restore_stamina();
            bool invincible = game_features::invincibility_enabled();
            ImGui::BeginDisabled(!game_features::invincibility_available());
            if (toggle(text(Text::Invincibility), &invincible)) game_features::toggle_invincibility();
            ImGui::EndDisabled();
            hint(text(Text::InvincibilityHelp));
            ImGui::BeginDisabled(!combat_hooks::available());
            extra_toggle(extra_features::Toggle::DamageBlock, Text::DamageBlock);
            ImGui::EndDisabled();
            if (ImGui::TreeNode(text(Text::StaminaModifiers))) {
                ImGui::SliderFloat(text(Text::StaminaDepletion), &stamina_depletion_, 0.0f, 5.0f, "%.2fx");
                ImGui::SliderFloat(text(Text::StaminaRecharge), &stamina_recharge_, 0.0f, 5.0f, "%.2fx");
                ImGui::BeginDisabled(!game_features::stamina_modifiers_available());
                if (ImGui::Button(text(Text::ApplyStaminaModifiers)))
                    game_features::set_stamina_modifiers(stamina_depletion_, stamina_recharge_);
                ImGui::SameLine();
                if (ImGui::Button(text(Text::RestoreStaminaModifiers))) game_features::reset_stamina_modifiers();
                ImGui::EndDisabled();
                ImGui::TreePop();
            }
        }
        end_card();
        if (begin_card(text(Text::ProtectionSection))) {
            player_toggle(trainer_features::Toggle::NoRagdoll, Text::NoRagdoll);
            player_toggle(trainer_features::Toggle::Invisible, Text::Invisible);
            player_toggle(trainer_features::Toggle::InfiniteBreath, Text::LongBreath);
            player_toggle(trainer_features::Toggle::Noclip, Text::Noclip);
            if (trainer_features::enabled(trainer_features::Toggle::Noclip)) {
                if (ImGui::SliderFloat(text(Text::NoclipSpeed), &noclip_speed_, 1.0f, 100.0f, "%.1f"))
                    trainer_features::set_noclip_speed(noclip_speed_);
                hint(text(Text::NoclipHelp));
            }
        }
        end_card();
        if (begin_card(text(Text::ExtrasSection))) {
            using extra_features::Action;
            using extra_features::Toggle;
            int i = 0;
            extra_button(Action::HealVitals, Text::HealVitals, 2, i++);
            extra_button(Action::LaunchUp, Text::LaunchUp, 2, i++);
            extra_button(Action::BringOtherCharacter, Text::BringOtherCharacter, 2, i++);
            extra_button(Action::GoToOtherCharacter, Text::GoToOtherCharacter, 2, i++);
            extra_button(Action::ChargeAbility, Text::ChargeAbility, 2, i++);
            extra_button(Action::CleanPlayer, Text::CleanPlayer, 2, i++);
            extra_button(Action::ExtinguishPlayer, Text::ExtinguishPlayer, 2, i++);
            extra_button(Action::DropWeapon, Text::DropWeapon, 2, i++);
            extra_button(Action::RemoveAllAmmo, Text::RemoveAllAmmo, 2, i++);
            extra_button(Action::HideWeapons, Text::HideWeapons, 2, i++);
            extra_button(Action::Suicide, Text::Suicide, 2, i++);
            extra_toggle(Toggle::OnlyDamagedByPlayer, Text::OnlyDamagedByPlayer);
            extra_toggle(Toggle::NoGravity, Text::PlayerNoGravity);
            extra_toggle(Toggle::AutoWalk, Text::AutoWalk);
            extra_toggle(Toggle::KeepWeaponsWhenDead, Text::KeepWeaponsWhenDead);
            extra_toggle(Toggle::HideWeaponsWhenUnarmed, Text::HideWeaponsWhenUnarmed);
            extra_toggle(Toggle::FirstPerson, Text::FirstPersonView);
            ImGui::SetNextItemWidth(240 * dpi_scale_);
            ImGui::SliderInt(text(Text::Accuracy), &accuracy_, 0, 100);
            if (ImGui::IsItemDeactivatedAfterEdit()) extra_features::set_accuracy(accuracy_);
            ImGui::SetNextItemWidth(240 * dpi_scale_);
            ImGui::SliderInt(text(Text::Opacity), &opacity_, 0, 255);
            if (ImGui::IsItemDeactivatedAfterEdit()) extra_features::set_opacity(opacity_);
            extra_toggle(Toggle::KeepAbilityCharged, Text::KeepAbilityCharged);
            extra_toggle(Toggle::UnlimitedBreath, Text::UnlimitedBreath);
            extra_toggle(Toggle::NoCollision, Text::NoCollision);
            extra_toggle(Toggle::PoliceIgnore, Text::PoliceIgnore);
            extra_toggle(Toggle::EveryoneIgnore, Text::EveryoneIgnore);
            extra_toggle(Toggle::UnlimitedStamina, Text::UnlimitedStamina);
            extra_toggle(Toggle::SuperJump, Text::SuperJump);
            extra_toggle(Toggle::Freeze, Text::FreezePlayer);
            extra_toggle(Toggle::FastRun, Text::FastRun);
            if (extra_features::enabled(Toggle::FastRun) &&
                ImGui::SliderFloat(text(Text::RunSpeed), &run_rate_, 1.25f, 3.0f, "x%.2f"))
                extra_features::set_fast_run_rate(run_rate_);
            draw_player_upstream();
        }
        end_card();
        if (begin_card(text(Text::WantedSection))) {
            automation_toggle(game_features::Automation::NeverWanted, Text::NeverWanted);
            ImGui::BeginDisabled(!game_features::wanted_level_available());
            if (ImGui::Button(text(Text::ClearWantedLevel))) game_features::clear_wanted_level();
            ImGui::SliderInt(text(Text::WantedLevel), &wanted_level_, 0, 6);
            ImGui::SameLine();
            if (ImGui::Button(text(Text::SetWantedLevel))) game_features::set_wanted_level(wanted_level_);
            ImGui::SliderInt(text(Text::MaxWantedLevel), &max_wanted_level_, 0, 6);
            ImGui::SameLine();
            if (ImGui::Button(text(Text::ApplyWantedLevel))) game_features::set_max_wanted_level(max_wanted_level_);
            ImGui::EndDisabled();
        }
        end_card();
        if (begin_card(text(Text::CashSection))) {
            hint(text(Text::CashHelp));
            ImGui::SetNextItemWidth(220.0f * dpi_scale_);
            ImGui::InputScalar(text(Text::CashAmount), ImGuiDataType_S64, &cash_amount_);
            cash_amount_ = std::clamp<std::int64_t>(cash_amount_, 0, 20000);
            for (const std::int64_t preset : {1000ll, 5000ll, 20000ll}) {
                char label[32]{};
                sprintf_s(label, "$%lld", static_cast<long long>(preset));
                if (ImGui::SmallButton(label)) cash_amount_ = preset;
                ImGui::SameLine();
            }
            ImGui::NewLine();
            ImGui::BeginDisabled(!game_features::cash_available());
            if (ImGui::Button(text(Text::SetCash))) game_features::set_cash(cash_amount_);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!player_progress::cash_transactions_available() ||
                player_progress::cash_busy() || cash_amount_ <= 0 || cash_amount_ > 20000);
            if (ImGui::Button(text(Text::AddCash))) player_progress::add_cash(cash_amount_);
            ImGui::EndDisabled();
        }
        end_card();
        if (begin_card(text(Text::BankSection))) {
            hint(text(Text::BankHelp));
            const char* levels[]{"$5,000", "$15,000", "$100,000", "$500,000", "$2,000,000"};
            ImGui::SetNextItemWidth(220.0f * dpi_scale_);
            ImGui::Combo(text(Text::BankLevel), &bank_level_, levels, IM_ARRAYSIZE(levels));
            ImGui::BeginDisabled(!bank_account::available());
            if (ImGui::Button(text(Text::BankFill))) bank_account::fill(bank_level_);
            ImGui::SameLine();
            if (ImGui::Button(text(Text::BankReadBalance))) bank_account::refresh();
            if (ImGui::Button(text(Text::ConsumablesFill))) bank_account::fill_consumables();
            hint(text(Text::ConsumablesHelp));
            ImGui::EndDisabled();
            if (const auto balance = bank_account::balance()) {
                char line[96]{};
                sprintf_s(line, text(Text::BankBalance), static_cast<unsigned long long>(*balance));
                ImGui::TextUnformatted(line);
            }
        }
        end_card();
        draw_character();
    }

    void draw_character() {
        namespace cf = character_features;
        const bool ok = cf::available();
        const auto st = cf::state();
        if (begin_card(text(Text::CharacterTitle))) {
            if (!ok) hint(text(Text::CharacterUnavailable));
            int i = 0;
            if (grid_button(text(Text::PlayJason), 3, i++, ok)) cf::play_as(cf::Character::Jason);
            if (grid_button(text(Text::PlayLucia), 3, i++, ok)) cf::play_as(cf::Character::Lucia);
            if (grid_button(text(Text::PlayMandy), 3, i++, ok)) cf::play_as(cf::Character::Mandy);
            if (grid_button(text(Text::MandyLuciaClothes), 2, 0, ok)) cf::mandy_with_lucia_clothes();
            if (grid_button(text(Text::BackToYourself), 2, 1, ok && st.swapped)) cf::back_to_yourself();
            if (grid_button(text(Text::ClonePlayer), 1, 0, ok)) cf::clone_player();
        }
        end_card();
        if (begin_card(text(Text::ClothesTitle))) {
            int i = 0;
            if (grid_button(text(Text::ReadClothes), 3, i++, ok)) cf::refresh_clothes();
            if (grid_button(text(Text::TakeOffAll), 3, i++, ok)) cf::take_off_all_clothes();
            if (grid_button(text(Text::PutBack), 3, i++, ok)) cf::put_clothes_back();
            ImGui::PushID("clothes_restore");
            if (ImGui::Button(text(Text::RestoreFirstOutfit), ImVec2(-1, 0)) && ok) cf::restore_first_outfit();
            ImGui::PopID();
            ImGui::BeginDisabled(!ok);
            for (const auto& item : st.worn) {
                if (!item.clothing) continue;
                ImGui::PushID(static_cast<int>(item.hash));
                if (ImGui::SmallButton("X")) cf::take_off(item.hash);
                ImGui::SameLine();
                ImGui::TextUnformatted(item.name.c_str());
                ImGui::PopID();
            }
            for (int slot = 0; slot < cf::kOutfitSlots; ++slot) {
                ImGui::PushID(1000 + slot);
                ImGui::Text("%d", slot + 1);
                ImGui::SameLine();
                if (ImGui::SmallButton(text(Text::SaveSlot))) cf::save_outfit(slot);
                ImGui::SameLine();
                const bool filled = slot < static_cast<int>(st.saved_slots.size()) && st.saved_slots[slot];
                ImGui::BeginDisabled(!filled);
                if (ImGui::SmallButton(text(Text::WearSlot))) cf::wear_outfit(slot);
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            ImGui::EndDisabled();
        }
        end_card();
        if (begin_card(text(Text::LuciaOutfits))) {
            if (ImGui::Button(text(Text::RestoreFirstOutfit), ImVec2(-1, 0)) && ok) cf::restore_first_outfit();
            hint(text(Text::RestoreFirstOutfitHelp));
            static const auto lucia = cf::outfit_names(false);
            static const auto jason = cf::outfit_names(true);
            ImGui::TextDisabled("Lucia");
            for (int index = 0; index < static_cast<int>(lucia.size()); ++index)
                if (grid_button(lucia[index].c_str(), 3, index, ok)) cf::wear_preset_outfit(false, index);
            ImGui::TextDisabled("Jason");
            ImGui::PushID("jason");
            for (int index = 0; index < static_cast<int>(jason.size()); ++index)
                if (grid_button(jason[index].c_str(), 3, index, ok)) cf::wear_preset_outfit(true, index);
            ImGui::PopID();
        }
        end_card();
        if (begin_card(text(Text::WardrobeTitle))) {
            ImGui::BeginDisabled(!ok);
            if (ImGui::Button(text(Text::LoadWardrobe))) cf::load_catalog();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(220.0f * dpi_scale_);
            ImGui::InputText(text(Text::WardrobeFilter), wardrobe_filter_, sizeof(wardrobe_filter_));
            if (!st.catalog.empty() && ImGui::BeginChild("wardrobe", ImVec2(0, 260.0f * dpi_scale_), true)) {
                std::string filter = wardrobe_filter_;
                std::transform(filter.begin(), filter.end(), filter.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                for (const auto& item : st.catalog) {
                    if (!filter.empty()) {
                        std::string name = item.name;
                        std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
                        if (name.find(filter) == std::string::npos) continue;
                    }
                    ImGui::PushID(static_cast<int>(item.hash));
                    if (ImGui::Selectable(item.name.c_str())) cf::wear_item(item.hash);
                    ImGui::PopID();
                }
            }
            if (!st.catalog.empty()) ImGui::EndChild();
            ImGui::EndDisabled();
        }
        end_card();
    }

    void draw_attributes() {
        if (begin_card(plain(Text::AttributesTab).c_str())) {
            hint(text(Text::ProgressHelp));
            ImGui::RadioButton(text(Text::CharacterLucia), &progress_character_, 0);
            ImGui::SameLine();
            ImGui::RadioButton(text(Text::CharacterJason), &progress_character_, 1);
            const Text labels[]{Text::AttributeHealth, Text::AttributeStamina, Text::AttributeMelee, Text::AttributeFocus};
            for (int i = 0; i < 4; ++i)
                ImGui::SliderInt(text(labels[i]), &attribute_ranks_[progress_character_][i], 0, 100);
            ImGui::BeginDisabled(!player_progress::attributes_available());
            if (ImGui::Button(text(Text::ApplyAttributes)))
                player_progress::set_attributes(progress_character_, attribute_ranks_[progress_character_]);
            ImGui::EndDisabled();
            {
                // The game's profile for each level, as seen in the Jason & Lucia menu.
                const Text profiles[]{Text::ProfilePsycho, Text::ProfileViolent, Text::ProfileRepeat, Text::ProfileProfessional};
                int& level = criminal_record_[progress_character_];
                ImGui::SetNextItemWidth(220 * dpi_scale_);
                if (ImGui::BeginCombo(text(Text::CriminalRecord), text(profiles[std::clamp(level, 0, 3)]))) {
                    for (int i = 0; i < 4; ++i)
                        if (ImGui::Selectable(text(profiles[i]), level == i)) level = i;
                    ImGui::EndCombo();
                }
            }
            ImGui::BeginDisabled(!player_progress::criminal_record_available());
            if (ImGui::Button(text(Text::ApplyCriminalRecord)))
                player_progress::set_criminal_record(progress_character_, criminal_record_[progress_character_]);
            ImGui::EndDisabled();
        }
        end_card();
        if (begin_card(text(Text::RelationshipPoints))) {
            ImGui::SliderInt(text(Text::RelationshipPoints), &relationship_points_, 0, 100);
            ImGui::BeginDisabled(!player_progress::relationship_available());
            if (ImGui::Button(text(Text::ApplyRelationship))) player_progress::set_relationship(relationship_points_);
            ImGui::EndDisabled();
        }
        end_card();
    }

    void draw_vehicle() {
        if (begin_card(text(Text::SpawnVehicleSection))) {
            if (ImGui::BeginCombo(text(Text::SpawnCategory), spawn_category_ < 0 ? text(Text::SpawnAllCategories) :
                    text(vehicle_spawn::category_name(static_cast<std::size_t>(spawn_category_))))) {
                if (ImGui::Selectable(text(Text::SpawnAllCategories), spawn_category_ < 0)) spawn_category_ = -1;
                for (std::size_t i = 0; i < vehicle_spawn::category_count(); ++i)
                    if (ImGui::Selectable(text(vehicle_spawn::category_name(i)), spawn_category_ == static_cast<int>(i)))
                        spawn_category_ = static_cast<int>(i);
                ImGui::EndCombo();
            }
            ImGui::InputTextWithHint(text(Text::SpawnSearch), "Zentorno, Infernus…", spawn_search_, sizeof(spawn_search_));
            const auto matches = [this](std::size_t index) {
                return (spawn_category_ < 0 || vehicle_spawn::preset_category(index) == static_cast<std::size_t>(spawn_category_)) &&
                    vehicle_spawn::preset_matches(index, spawn_search_);
            };
            unsigned matching_models{};
            for (std::size_t i = 1; i < vehicle_spawn::preset_count(); ++i)
                if (matches(i)) ++matching_models;
            ImGui::TextDisabled(text(Text::SpawnModelCount), matching_models,
                static_cast<unsigned>(vehicle_spawn::preset_count() - 1));
            if (ImGui::BeginListBox("##spawn_models", ImVec2(-1, 150 * dpi_scale_))) {
                if (ImGui::Selectable(text(Text::SpawnCurrentModel), spawn_preset_ == 0)) spawn_preset_ = 0;
                for (std::size_t i = 1; i < vehicle_spawn::preset_count(); ++i) {
                    if (!matches(i)) continue;
                    ImGui::PushID(static_cast<int>(i));
                    if (ImGui::Selectable(vehicle_spawn::preset_name(i, language_), spawn_preset_ == i,
                            ImGuiSelectableFlags_AllowDoubleClick)) {
                        spawn_preset_ = i;
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && vehicle_spawn::available() && !vehicle_spawn::busy())
                            vehicle_spawn::spawn(spawn_preset_, spawn_distance_, false, spawn_without_tracker_, spawn_make_owned_,
                                spawn_enter_ && vehicle_spawn::seat_available(), spawn_unlocked_ && vehicle_spawn::unlocked_spawn_available());
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", vehicle_spawn::preset_internal_name(i));
                    ImGui::PopID();
                }
                if (!matching_models) ImGui::TextDisabled("%s", text(Text::SpawnNoMatches));
                ImGui::EndListBox();
            }
            ImGui::TextWrapped(text(Text::SpawnSelected), vehicle_spawn::preset_name(spawn_preset_, language_));
            static SavedModels saved;
            ImGui::BeginDisabled(!spawn_preset_ ||
                std::find(saved.models.begin(), saved.models.end(), spawn_preset_) != saved.models.end());
            if (ImGui::Button(text(Text::SaveSelectedModel))) saved.save(spawn_preset_);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##saved_models", text(Text::SavedModelsPrompt))) {
                for (auto index : saved.models) {
                    ImGui::PushID(static_cast<int>(index));
                    if (ImGui::Selectable(vehicle_spawn::preset_name(index, language_), spawn_preset_ == index)) spawn_preset_ = index;
                    ImGui::PopID();
                }
                if (saved.models.empty()) ImGui::TextDisabled("%s", text(Text::SpawnNoMatches));
                ImGui::EndCombo();
            }
            if (saved.error) hint(text(Text::SavedModelsError));
            const bool vitello = std::string_view(vehicle_spawn::preset_internal_name(spawn_preset_)) == "vitello";
            if (vitello) toggle(text(Text::VitelloTuner), &spawn_tuner_);
            toggle(text(Text::SpawnWithoutTracker), &spawn_without_tracker_);
            toggle(text(Text::SpawnAsOwned), &spawn_make_owned_);
            ImGui::BeginDisabled(!vehicle_spawn::unlocked_spawn_available());
            toggle(text(Text::SpawnUnlocked), &spawn_unlocked_);
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!vehicle_spawn::seat_available());
            toggle(text(Text::EnterSpawnedVehicle), &spawn_enter_);
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!vehicle_spawn::available() || vehicle_spawn::busy());
            ImGui::SliderFloat(text(Text::SpawnDistance), &spawn_distance_, 5.0f, 30.0f, "%.0f m");
            if (ImGui::Button(text(Text::SpawnVehicle), ImVec2(-1, 36 * dpi_scale_)))
                vehicle_spawn::spawn(spawn_preset_, spawn_distance_, vitello && spawn_tuner_, spawn_without_tracker_, spawn_make_owned_,
                    spawn_enter_ && vehicle_spawn::seat_available(), spawn_unlocked_ && vehicle_spawn::unlocked_spawn_available());
            ImGui::EndDisabled();
            if (auto status = vehicle_spawn::tracker_status(language_))
                ImGui::TextWrapped(text(Text::TrackerLastSpawn), status);
            if (vehicle_spawn::busy() && ImGui::Button(text(Text::StopVehicleSpawn))) vehicle_spawn::cancel();
            hint(text(Text::SpawnHelp));
            hint(text(Text::SpawnSpecialHelp));
            ImGui::BeginDisabled(!vehicle_spawn::runtime_catalog_available() || vehicle_spawn::runtime_catalog_refresh_pending());
            if (ImGui::Button(text(Text::RefreshRuntimeVehicleCatalog))) vehicle_spawn::refresh_runtime_catalog();
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!vehicle_spawn::collect_nearby_vehicle_models_available());
            if (ImGui::Button(text(Text::CollectNearbyVehicleModels))) vehicle_spawn::collect_nearby_vehicle_models();
            ImGui::EndDisabled();
            ImGui::TextDisabled(text(Text::RuntimeVehicleCatalogCount), static_cast<unsigned>(vehicle_spawn::runtime_catalog_count()));
        }
        end_card();
        draw_garage();
        if (begin_card(text(Text::VehicleMaintenance))) {
            int i = 0;
            if (grid_button(text(Text::RepairVehicle), 3, i++, game_features::vehicle_repair_available())) game_features::repair_current_vehicle();
            if (grid_button(text(Text::CleanVehicle), 3, i++, game_features::vehicle_controls_available())) game_features::clean_current_vehicle();
            if (grid_button(text(Text::UprightVehicle), 3, i++, game_features::vehicle_controls_available())) game_features::upright_current_vehicle();
            if (grid_button(text(Text::EngineOn), 3, i++, game_features::vehicle_controls_available())) game_features::set_vehicle_engine(true);
            if (grid_button(text(Text::EngineOff), 3, i++, game_features::vehicle_controls_available())) game_features::set_vehicle_engine(false);
            if (grid_button(text(Text::RefillFuel), 3, i++, game_features::vehicle_fuel_value_available())) game_features::set_current_vehicle_fuel_value(1.0f);
            if (grid_button(text(Text::MakeVehicleOwned), 3, 0, vehicle_spawn::ownership_available()))
                vehicle_spawn::make_current_vehicle_owned();
            if (grid_button(text(Text::MakeVehiclePersistent), 3, 1, vehicle_spawn::persistence_available()))
                vehicle_spawn::make_current_vehicle_persistent();
            if (grid_button(text(Text::RemoveCurrentTracker), 3, 2, vehicle_spawn::tracker_tools_available()))
                vehicle_spawn::remove_current_tracker();
            i = 0;
            if (grid_button(text(Text::UnlockCurrentVehicle), 2, i++,
                    vehicle_spawn::unlocked_spawn_available() && !vehicle_spawn::unlock_pending()))
                vehicle_spawn::unlock_current_vehicle();
            if (grid_button(text(Text::KillVehicleEngine), 2, i++, game_features::kill_vehicle_engine_available()))
                game_features::kill_current_vehicle_engine();
            if (grid_button(text(Text::DirtyVehicle), 2, i++, game_features::vehicle_controls_available()))
                game_features::dirty_current_vehicle();
            if (grid_button(text(Text::EmptyVehicleFuel), 2, i++, game_features::vehicle_fuel_value_available()))
                game_features::set_current_vehicle_fuel_value(0.0f);
            draw_persistence_status();
            hint(text(Text::OwnershipHelp));
            automation_toggle(game_features::Automation::AutoRepair, Text::AutoRepair);
            automation_toggle(game_features::Automation::AutoClean, Text::AutoClean);
            extra_toggle(extra_features::Toggle::KeepFuelFull, Text::KeepFuelFull);
        }
        end_card();
        if (begin_card(text(Text::PerformanceSection))) {
            ImGui::BeginDisabled(!extra_features::available());
            if (ImGui::Button(text(Text::PerformancePack), ImVec2(-1, 40 * dpi_scale_)))
                extra_features::run(extra_features::Action::PerformancePack);
            ImGui::EndDisabled();
            hint(text(Text::PerformanceHelp));
            ImGui::SetNextItemWidth(260 * dpi_scale_);
            if (ImGui::SliderFloat(text(Text::EnginePower), &engine_power_, 1.0f, 50.0f, "x%.0f", ImGuiSliderFlags_Logarithmic))
                extra_features::set_engine_power(engine_power_);
        }
        end_card();
        if (begin_card(text(Text::EditorSection))) {
            hint(text(Text::EditorHelp));
            ImGui::BeginDisabled(!vehicle_editor::available());
            if (ImGui::Button(text(Text::EditorReadParts))) vehicle_editor::refresh();
            // Named colours (FRO Trainer's twelve), then a free colour without the number/hex fields.
            struct NamedPaint {
                const char* english;
                const char* spanish;
                std::uint32_t rgb;
            };
            static constexpr NamedPaint kPaints[]{
                {"Black", "Negro", 0x0A0A0A}, {"Graphite", "Grafito", 0x2B2B2E}, {"Silver", "Plata", 0xA8ABB0},
                {"White", "Blanco", 0xF2F2F2}, {"Red", "Rojo", 0xB01010}, {"Orange", "Naranja", 0xE0600A},
                {"Yellow", "Amarillo", 0xF0C010}, {"Green", "Verde", 0x1E7A2E}, {"Blue", "Azul", 0x1640B0},
                {"Navy", "Azul marino", 0x101E46}, {"Purple", "Morado", 0x5A1E8C}, {"Pink", "Rosa", 0xE0559A},
            };
            const bool spanish = language_ == i18n::Language::Spanish;
            ImGui::TextUnformatted(text(Text::EditorPaint));
            for (int i = 0; i < static_cast<int>(std::size(kPaints)); ++i) {
                const auto& paint = kPaints[i];
                const auto rgb = paint.rgb;
                const ImVec4 colour((rgb >> 16 & 0xFF) / 255.0f, (rgb >> 8 & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, 1.0f);
                ImGui::PushID(i);
                ImGui::ColorButton("##paint", colour, ImGuiColorEditFlags_NoTooltip, ImVec2(18 * dpi_scale_, 18 * dpi_scale_));
                ImGui::SameLine(0, 4 * dpi_scale_);
                if (ImGui::SmallButton(spanish ? paint.spanish : paint.english))
                    vehicle_editor::paint(static_cast<std::uint8_t>(rgb >> 16), static_cast<std::uint8_t>(rgb >> 8),
                        static_cast<std::uint8_t>(rgb));
                ImGui::PopID();
                if (i % 4 != 3) ImGui::SameLine(0, 14 * dpi_scale_);
            }
            ImGui::ColorEdit3(text(Text::EditorCustomPaint), paint_colour_,
                ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoTooltip);
            ImGui::SameLine();
            if (ImGui::Button(text(Text::EditorApplyPaint))) {
                const auto channel = [](float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
                vehicle_editor::paint(channel(paint_colour_[0]), channel(paint_colour_[1]), channel(paint_colour_[2]));
            }
            const auto parts = vehicle_editor::snapshot();
            std::uint32_t open_slot = 0xFFFFFFFF;
            unsigned slot_number = 0;
            bool open = false;
            int number = 0;
            for (const auto& part : parts.parts) {
                if (part.slot != open_slot) {
                    if (open) ImGui::TreePop();
                    open_slot = part.slot;
                    number = 0;
                    char title[192]{};
                    if (const char* label = vehicle_editor::slot_label(part.slot_kind, spanish)) {
                        sprintf_s(title, "%s", label);
                    } else {
                        // Unknown slot: show the first named part in it, else a plain number.
                        const char* hint_name = nullptr;
                        for (const auto& other : parts.parts)
                            if (other.slot == part.slot && !other.name.empty()) {
                                hint_name = other.name.c_str();
                                break;
                            }
                        if (hint_name) sprintf_s(title, "%s...", hint_name);
                        else sprintf_s(title, text(Text::EditorSlot), ++slot_number);
                    }
                    ImGui::PushID(static_cast<int>(part.slot));
                    open = ImGui::TreeNode(title);
                    ImGui::PopID();
                }
                ++number;
                if (!open) continue;
                ImGui::PushID(static_cast<int>(part.hash));
                char label[256]{};
                if (!part.name.empty())
                    sprintf_s(label, "#%d  %s%s%s", number, part.name.c_str(), part.installed ? "  - " : "",
                        part.installed ? text(Text::EditorInstalled) : "");
                else
                    sprintf_s(label, "%s %d%s%s", text(Text::EditorOption), number, part.installed ? "  - " : "",
                        part.installed ? text(Text::EditorInstalled) : "");
                ImGui::TextUnformatted(label);
                ImGui::SameLine();
                if (ImGui::SmallButton("+")) vehicle_editor::set_part(part.hash, true);
                ImGui::SameLine();
                if (ImGui::SmallButton("-")) vehicle_editor::set_part(part.hash, false);
                ImGui::PopID();
            }
            if (open) ImGui::TreePop();
            ImGui::EndDisabled();
        }
        end_card();
        if (begin_card(text(Text::VehicleControls))) {
            using extra_features::Action;
            int i = 0;
            extra_button(Action::FullRepair, Text::FullRepair, 3, i++);
            extra_button(Action::FixTyres, Text::FixTyres, 3, i++);
            extra_button(Action::SpeedBoost, Text::SpeedBoost, 3, i++);
            extra_button(Action::Stop, Text::StopVehicle, 3, i++);
            extra_button(Action::VehicleJump, Text::VehicleJump, 3, i++);
            extra_button(Action::Explode, Text::ExplodeVehicle, 3, i++);
            extra_button(Action::OpenDoors, Text::OpenDoors, 3, i++);
            extra_button(Action::CloseDoors, Text::CloseDoors, 3, i++);
            extra_button(Action::LockDoors, Text::LockDoors, 3, i++);
            extra_button(Action::UnlockDoors, Text::UnlockDoors, 3, i++);
            extra_button(Action::LightsOn, Text::LightsOn, 3, i++);
            extra_button(Action::LightsNormal, Text::LightsNormal, 3, i++);
            extra_button(Action::BurstTyres, Text::BurstTyres, 3, i++);
            extra_button(Action::FlipUpright, Text::FlipUpright, 3, i++);
            extra_button(Action::BreakDoors, Text::BreakDoors, 3, i++);
            if (grid_button(text(Text::MakePersonal), 1, 0, personal_vehicle::available()))
                personal_vehicle::make_current_vehicle_personal();
            hint(text(Text::MakePersonalHelp));
            extra_toggle(extra_features::Toggle::Seatbelt, Text::Seatbelt);
            extra_toggle(extra_features::Toggle::InvisibleVehicle, Text::InvisibleVehicle);
            extra_toggle(extra_features::Toggle::Handbrake, Text::Handbrake);
            extra_toggle(extra_features::Toggle::Burnout, Text::Burnout);
            extra_toggle(extra_features::Toggle::HazardLights, Text::HazardLights);
            extra_toggle(extra_features::Toggle::Alarm, Text::VehicleAlarm);
            extra_toggle(extra_features::Toggle::FullBeam, Text::FullBeam);
            extra_toggle(extra_features::Toggle::InteriorLight, Text::InteriorLight);
            extra_toggle(extra_features::Toggle::VehicleNoGravity, Text::VehicleNoGravity);
            if (grid_button(text(Text::WashVehicle), 1, 0, extra_features::available()))
                extra_features::run(extra_features::Action::WashVehicle);
            ImGui::SetNextItemWidth(240 * dpi_scale_);
            ImGui::SliderFloat(text(Text::SteerBias), &steer_bias_, -1.0f, 1.0f, "%.2f");
            if (ImGui::IsItemDeactivatedAfterEdit()) extra_features::set_steer_bias(steer_bias_);
            ImGui::SetNextItemWidth(240 * dpi_scale_);
            ImGui::SliderFloat(text(Text::MaxSpeed), &max_speed_, 0.0f, 500.0f, "%.0f");
            ImGui::BeginDisabled(!extra_features::available());
            if (ImGui::Button(text(Text::ApplyMaxSpeed))) extra_features::set_max_speed(max_speed_);
            ImGui::EndDisabled();
        }
        end_card();
        if (begin_card(text(Text::VehicleUpgrades))) {
            player_toggle(trainer_features::Toggle::BulletproofTyres, Text::BulletproofTyres);
            player_toggle(trainer_features::Toggle::VehicleInvincible, Text::VehicleInvincibility);
            player_toggle(trainer_features::Toggle::Nitro, Text::Nitro);
            hint(text(Text::NitroHelp));
            ImGui::Spacing();
            ImGui::BeginDisabled(!native_invoker::ready());
            if (ImGui::Button(text(Text::PartsDump))) vehicle_spawn::dump_parts();
            ImGui::EndDisabled();
            hint(text(Text::PartsDumpHelp));
        }
        end_card();
    }

    static std::vector<std::uint32_t> loadout_weapons() {
        std::vector<std::uint32_t> keys;
        for (const auto& weapon : weapon_presets)
            if (weapon.category <= 11 || include_equipment_) keys.push_back(weapon.key); // 12/13: sports, equipment
        return keys;
    }

    void draw_give_all_weapons() {
        ImGui::BeginDisabled(!game_features::give_all_weapons_available() || game_features::give_all_weapons_busy() ||
            game_features::weapon_acquisition_pending());
        if (ImGui::Button(text(Text::GiveAllWeapons), ImVec2(-1, 40 * dpi_scale_))) {
            game_features::give_all_weapons(loadout_weapons());
            missing_search_armed_ = true;
        }
        ImGui::EndDisabled();
        // When the game refused some weapons, look for them in the story loadouts once (the search gives the
        // whole list again at the end, which must not start another search).
        const bool busy_now = game_features::give_all_weapons_busy();
        if (giving_weapons_ && !busy_now && missing_search_armed_) {
            missing_search_armed_ = false;
            if (game_features::give_all_weapons_progress().skipped > 0)
                extra_features::start_missing_weapons_search(loadout_weapons());
        }
        giving_weapons_ = busy_now;
        if (extra_features::collection_search_running() || !extra_features::collection_search_result().empty()) {
            const auto result = extra_features::collection_search_result();
            if (!result.empty()) ImGui::TextWrapped("%s", result.c_str());
        }
        if (game_features::give_all_weapons_busy()) {
            const auto progress = game_features::give_all_weapons_progress();
            char overlay[64]{};
            sprintf_s(overlay, "%zu / %zu", progress.processed, progress.total);
            ImGui::ProgressBar(progress.total ? static_cast<float>(progress.processed) / progress.total : 0.0f,
                ImVec2(-1, 0), overlay);
            if (ImGui::Button(text(Text::CancelGiveAllWeapons))) game_features::cancel_give_all_weapons();
        } else if (const auto progress = game_features::give_all_weapons_progress(); progress.total) {
            ImGui::TextDisabled(text(Text::GiveAllWeaponsSummary), progress.granted, progress.skipped);
        }
        ImGui::PushID("weapons_page");
        extra_toggle(extra_features::Toggle::HideWeaponsWhenUnarmed, Text::HideWeaponsWhenUnarmed);
        ImGui::PopID();
    }

    void draw_persistence_status() {
        switch (vehicle_spawn::last_persistence()) {
        case vehicle_spawn::PersistResult::Confirmed:
            ImGui::TextColored(ImVec4(0.38f, 0.88f, 0.56f, 1.0f), "%s", text(Text::VehiclePersistent)); break;
        case vehicle_spawn::PersistResult::NotConfirmed:
            ImGui::TextColored(ImVec4(1.0f, 0.70f, 0.30f, 1.0f), "%s", text(Text::VehiclePersistenceFailed)); break;
        case vehicle_spawn::PersistResult::Unavailable:
            hint(text(Text::VehiclePersistenceUnavailable)); break;
        default: break;
        }
    }

    void draw_garage() {
        if (!begin_card(text(Text::GarageSection))) { end_card(); return; }
        hint(text(Text::GarageHelp));
        const auto now = GetTickCount64();
        if (now >= next_garage_load_) {
            garage_ = vehicle_spawn::garage_entries();
            next_garage_load_ = now + 1000;
        }
        ImGui::SetNextItemWidth(260 * dpi_scale_);
        ImGui::InputTextWithHint("##garage_name", text(Text::GarageNameHint), garage_name_, sizeof(garage_name_));
        ImGui::SameLine();
        ImGui::BeginDisabled(!vehicle_spawn::available());
        if (ImGui::Button(text(Text::GarageSaveCurrent))) {
            vehicle_spawn::garage_save_current(garage_name_);
            garage_name_[0] = '\0';
            next_garage_load_ = 0;
        }
        ImGui::EndDisabled();
        if (garage_selected_ >= static_cast<int>(garage_.size())) garage_selected_ = -1;
        if (ImGui::BeginListBox("##garage", ImVec2(-1, 120 * dpi_scale_))) {
            for (int i = 0; i < static_cast<int>(garage_.size()); ++i) {
                ImGui::PushID(i);
                if (ImGui::Selectable(garage_[i].name.c_str(), garage_selected_ == i, ImGuiSelectableFlags_AllowDoubleClick)) {
                    garage_selected_ = i;
                    if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                        vehicle_spawn::garage_deliver(static_cast<std::size_t>(i), spawn_distance_);
                }
                ImGui::PopID();
            }
            if (garage_.empty()) ImGui::TextDisabled("%s", text(Text::GarageEmpty));
            ImGui::EndListBox();
        }
        int i = 0;
        if (grid_button(text(Text::GarageDeliver), 2, i++, garage_selected_ >= 0 && vehicle_spawn::available() && !vehicle_spawn::busy()))
            vehicle_spawn::garage_deliver(static_cast<std::size_t>(garage_selected_), spawn_distance_);
        if (grid_button(text(Text::GarageRemove), 2, i++, garage_selected_ >= 0)) {
            vehicle_spawn::garage_remove(static_cast<std::size_t>(garage_selected_));
            garage_selected_ = -1;
            next_garage_load_ = 0;
        }
        end_card();
    }

    void draw_weapons() {
        if (begin_card(text(Text::GiveAllWeaponsSection))) {
            hint(text(Text::GiveAllWeaponsHelp));
            ImGui::BeginDisabled(game_features::give_all_weapons_busy());
            toggle(text(Text::IncludeEquipment), &include_equipment_);
            ImGui::EndDisabled();
            draw_give_all_weapons();
        }
        end_card();
        if (begin_card(plain(Text::WeaponsTab).c_str())) draw_weapon_acquisition();
        end_card();
        if (begin_card(text(Text::CombatSection))) {
            extra_toggle(extra_features::Toggle::ExplosiveAmmo, Text::ExplosiveAmmo);
            extra_toggle(extra_features::Toggle::OneShot, Text::OneShotKill);
            const Text sets[]{Text::WeaponSetBasic, Text::WeaponSetGunslinger, Text::WeaponSetHeavy, Text::WeaponSetStealth};
            ImGui::SetNextItemWidth(200 * dpi_scale_);
            if (ImGui::BeginCombo(text(Text::WeaponSet), text(sets[weapon_set_]))) {
                for (int i = 0; i < 4; ++i)
                    if (ImGui::Selectable(text(sets[i]), weapon_set_ == i)) weapon_set_ = i;
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(!extra_features::available());
            if (ImGui::Button(text(Text::GiveWeaponSet))) extra_features::give_weapon_set(weapon_set_);
            ImGui::EndDisabled();
        }
        end_card();
        if (begin_card(text(Text::AmmoSection))) {
            ImGui::BeginDisabled(!game_features::ammo_refill_available());
            if (ImGui::Button(text(Text::RefillCurrentWeapon))) game_features::refill_current_weapon();
            ImGui::EndDisabled();
            bool infinite_ammo = game_features::infinite_ammo_enabled();
            ImGui::BeginDisabled(!game_features::infinite_ammo_available());
            if (toggle(text(Text::InfiniteAmmoClip), &infinite_ammo)) game_features::set_infinite_ammo(infinite_ammo);
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!combat_hooks::available());
            extra_toggle(extra_features::Toggle::AmmoLock, Text::AmmoLock);
            extra_toggle(extra_features::Toggle::JamOtherGuns, Text::JamOtherGuns);
            ImGui::EndDisabled();
            hint(text(Text::CombatHooksHelp));
            extra_toggle(extra_features::Toggle::AllowWeaponControls, Text::AllowWeaponControls);
            hint(text(Text::AllowWeaponControlsHelp));
            ImGui::BeginDisabled(!game_features::fill_best_weapon_clip_available());
            if (ImGui::Button(text(Text::FillBestWeaponClip))) game_features::fill_best_weapon_clip();
            ImGui::EndDisabled();
            bool refill = game_features::auto_refill_enabled();
            ImGui::BeginDisabled(!game_features::auto_refill_available());
            if (toggle(text(Text::AutoRefillAmmo), &refill)) game_features::set_auto_refill_enabled(refill);
            ImGui::EndDisabled();
            ImGui::SetNextItemWidth(200 * dpi_scale_);
            if (ImGui::BeginCombo(text(Text::AmmoType), std::string(game_features::ammo_type_name(ammo_type_)).c_str())) {
                for (std::size_t t = 0; t < game_features::ammo_type_count(); ++t)
                    if (ImGui::Selectable(std::string(game_features::ammo_type_name(t)).c_str(), ammo_type_ == t)) ammo_type_ = t;
                ImGui::EndCombo();
            }
            ImGui::SetNextItemWidth(200 * dpi_scale_);
            ImGui::SliderInt(text(Text::AmmoTypeAmount), &ammo_type_amount_, 0, 9999);
            ImGui::BeginDisabled(!game_features::set_ammo_by_type_available());
            if (ImGui::Button(text(Text::SetAmmoByType))) game_features::set_ammo_by_type(ammo_type_, ammo_type_amount_);
            ImGui::EndDisabled();
        }
        end_card();
        if (begin_card(text(Text::LoadoutSearchSection))) {
            hint(text(Text::LoadoutSearchHelp));
            ImGui::SetNextItemWidth(260 * dpi_scale_);
            const char* wanted_name = search_weapon_ < 0 ? text(Text::LoadoutSearchLargest) : weapon_presets[search_weapon_].name;
            if (ImGui::BeginCombo(text(Text::LoadoutSearchWeapon), wanted_name)) {
                if (ImGui::Selectable(text(Text::LoadoutSearchLargest), search_weapon_ < 0)) search_weapon_ = -1;
                for (int i = 0; i < static_cast<int>(std::size(weapon_presets)); ++i)
                    if (ImGui::Selectable(weapon_presets[i].name, search_weapon_ == i)) search_weapon_ = i;
                ImGui::EndCombo();
            }
            const bool running = extra_features::collection_search_running();
            ImGui::BeginDisabled(!extra_features::available() || running);
            if (ImGui::Button(text(Text::LoadoutSearchStart)))
                extra_features::start_collection_search(search_weapon_ < 0 ? 0 : weapon_presets[search_weapon_].key);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!running);
            if (ImGui::Button(text(Text::LoadoutSearchStop))) extra_features::stop_collection_search();
            ImGui::EndDisabled();
            const auto result = extra_features::collection_search_result();
            if (!result.empty()) ImGui::TextWrapped("%s", result.c_str());
        }
        end_card();
    }

    void draw_teleport_card() {
        if (begin_card(text(Text::TeleportSection))) {
            ImGui::SetNextItemWidth(200 * dpi_scale_);
            if (ImGui::SliderFloat(text(Text::TeleportForwardDistance), &tp_forward_distance_, 1.0f, 200.0f, "%.0f m"))
                settings_dirty_ = true;
            int i = 0;
            if (grid_button(text(Text::TeleportToWaypoint), 3, i++, game_features::waypoint_teleport_available())) game_features::teleport_to_waypoint();
            if (grid_button(text(Text::TeleportForward), 3, i++, game_features::location_controls_available()))
                game_features::teleport_forward(tp_forward_distance_);
            if (grid_button(text(Text::TeleportBack), 3, i++, game_features::previous_position_available()))
                game_features::teleport_to_previous_position();
            extra_button(extra_features::Action::EnterNearestVehicle, Text::EnterNearestVehicle, 3, i++);
            extra_button(extra_features::Action::StepUp, Text::StepUp, 3, i++);
            extra_button(extra_features::Action::StepDown, Text::StepDown, 3, i++);
            if (trainer_features::teleport_busy() && ImGui::Button(text(Text::CancelTeleport))) trainer_features::cancel_teleport();
            ImGui::Separator();
            bool auto_waypoint = game_features::auto_waypoint_enabled();
            ImGui::BeginDisabled(!game_features::waypoint_teleport_available());
            if (toggle(text(Text::AutoWaypoint), &auto_waypoint)) game_features::set_auto_waypoint_enabled(auto_waypoint);
            ImGui::EndDisabled();
            ImGui::BeginDisabled(!game_features::clear_waypoint_available());
            if (ImGui::Button(text(Text::ClearWaypoint))) game_features::clear_waypoint();
            ImGui::EndDisabled();
            ImGui::SetNextItemWidth(360 * dpi_scale_);
            ImGui::InputFloat3("X / Y / Z", coordinates_, "%.1f");
            ImGui::BeginDisabled(!game_features::coordinate_teleport_available());
            if (ImGui::Button(text(Text::ApplyCoordinates)))
                game_features::teleport_current_target(coordinates_[0], coordinates_[1], coordinates_[2]);
            ImGui::EndDisabled();
            ImGui::SameLine();
            if (ImGui::Button(text(Text::CopyTargetCoordinates))) {
                game_features::refresh_current_target_position();
                if (const auto position = game_features::current_target_position()) {
                    coordinates_[0] = position->x;
                    coordinates_[1] = position->y;
                    coordinates_[2] = position->z;
                }
            }
            ImGui::SetNextItemWidth(200 * dpi_scale_);
            ImGui::SliderFloat(text(Text::TargetHeading), &heading_, 0.0f, 359.0f, "%.0f");
            ImGui::SameLine();
            ImGui::BeginDisabled(!game_features::set_target_heading_available());
            if (ImGui::Button(text(Text::ApplyTargetHeading))) game_features::set_current_target_heading(heading_);
            ImGui::EndDisabled();
        }
        end_card();
    }

    // Features ported from oakboat/gta6master (the project this one started from).
    void draw_player_upstream() {
        ImGui::Separator();
        const bool focus_ok = native_invoker::ready() && focus_lock::available();
        bool focus = focus_lock::enabled();
        ImGui::BeginDisabled(!focus_ok);
        if (toggle(text(Text::InfiniteFocus), &focus) && !focus_lock::set_enabled(focus))
            gta6master_log::write("The Focus hook could not be switched.");
        ImGui::EndDisabled();
        hint(text(focus_ok ? Text::InfiniteFocusHelp : Text::InfiniteFocusUnavailable));
        bool teleport_gun = game_features::teleport_gun_enabled();
        ImGui::BeginDisabled(!game_features::shooting_modifiers_available());
        if (toggle(text(Text::TeleportGun), &teleport_gun)) game_features::set_teleport_gun_enabled(teleport_gun);
        ImGui::EndDisabled();
        bool vitals = game_features::keep_vitals_enabled();
        ImGui::BeginDisabled(!game_features::keep_vitals_available());
        if (toggle(text(Text::KeepVitalsFull), &vitals)) game_features::set_keep_vitals_enabled(vitals);
        ImGui::EndDisabled();
        bool drunk = game_features::drunk_effect_enabled();
        ImGui::BeginDisabled(!game_features::drunk_effect_available());
        if (toggle(text(Text::DrunkEffect), &drunk)) game_features::set_drunk_effect_enabled(drunk);
        ImGui::EndDisabled();
        bool no_ability = game_features::special_ability_disabled();
        ImGui::BeginDisabled(!game_features::special_ability_disable_available());
        if (toggle(text(Text::DisableSpecialAbility), &no_ability)) game_features::set_special_ability_disabled(no_ability);
        ImGui::EndDisabled();
        int i = 0;
        if (grid_button(text(Text::GetUnstuck), 2, i++, game_features::get_unstuck_available())) game_features::get_unstuck();
        if (grid_button(text(Text::PlayerJump), 2, i++, game_features::jump_player_available())) game_features::jump_player();
        hint(text(Text::GetUnstuckHelp));
        ImGui::SetNextItemWidth(200 * dpi_scale_);
        ImGui::SliderInt(text(Text::PlayerMaxHealth), &max_health_, 100, 10000);
        ImGui::SameLine();
        ImGui::BeginDisabled(!game_features::set_player_max_health_available());
        if (ImGui::Button(text(Text::ApplyPlayerMaxHealth))) game_features::set_player_max_health(max_health_);
        ImGui::EndDisabled();
        ImGui::SetNextItemWidth(200 * dpi_scale_);
        ImGui::SliderFloat(text(Text::HealthRechargeMultiplier), &health_recharge_, 0.0f, 20.0f, "x%.1f");
        ImGui::SameLine();
        ImGui::BeginDisabled(!game_features::set_health_recharge_multiplier_available());
        if (ImGui::Button(text(Text::ApplyHealthRechargeMultiplier))) game_features::set_health_recharge_multiplier(health_recharge_);
        ImGui::EndDisabled();
        ImGui::SetNextItemWidth(120 * dpi_scale_);
        ImGui::SliderInt(text(Text::VitalIndex), &vital_index_, 0, 5);
        ImGui::SetNextItemWidth(200 * dpi_scale_);
        ImGui::SliderFloat(text(Text::VitalFraction), &vital_fraction_, 0.0f, 1.0f, "%.2f");
        ImGui::BeginDisabled(!game_features::set_player_vital_available());
        if (ImGui::Button(text(Text::ApplyVital))) game_features::set_player_vital(vital_index_, vital_fraction_);
        ImGui::EndDisabled();
    }

    void draw_world_upstream() {
        if (begin_card(text(Text::ClockControlSection))) {
            bool paused = world_features::clock_pause_enabled();
            ImGui::BeginDisabled(!world_features::clock_pause_available());
            if (toggle(text(Text::ClockPause), &paused)) world_features::set_clock_paused(paused);
            ImGui::EndDisabled();
            ImGui::SetNextItemWidth(200 * dpi_scale_);
            ImGui::SliderFloat(text(Text::ClockSpeed), &clock_speed_, 0.1f, 30.0f, "x%.1f");
            ImGui::BeginDisabled(!world_features::clock_speed_available());
            if (ImGui::Button(text(Text::ApplyClockSpeed))) world_features::set_clock_speed(clock_speed_);
            ImGui::SameLine();
            if (ImGui::Button(text(Text::RestoreClockSpeed))) world_features::restore_clock_speed();
            ImGui::EndDisabled();
            bool game_paused = world_features::game_paused();
            ImGui::BeginDisabled(!world_features::game_pause_available());
            if (toggle(text(Text::PauseGame), &game_paused)) world_features::set_game_paused(game_paused);
            ImGui::EndDisabled();
            bool blackout = world_features::far_lights_disabled();
            ImGui::BeginDisabled(!world_features::far_lights_available());
            if (toggle(text(Text::Blackout), &blackout)) world_features::set_far_lights_disabled(blackout);
            ImGui::EndDisabled();
            ImGui::SetNextItemWidth(200 * dpi_scale_);
            ImGui::SliderFloat(text(Text::WindDirection), &wind_direction_, 0.0f, 6.28f, "%.2f rad");
            ImGui::SameLine();
            ImGui::BeginDisabled(!world_features::wind_direction_available());
            if (ImGui::Button(text(Text::ApplyWindDirection))) world_features::set_wind_direction(wind_direction_);
            ImGui::EndDisabled();
            ImGui::SetNextItemWidth(200 * dpi_scale_);
            ImGui::SliderFloat(text(Text::TimecycleStrength), &timecycle_strength_, 0.0f, 2.0f, "%.2f");
            ImGui::SameLine();
            ImGui::BeginDisabled(!game_features::set_timecycle_strength_available());
            if (ImGui::Button(text(Text::ApplyTimecycleStrength))) game_features::set_timecycle_strength(timecycle_strength_);
            ImGui::EndDisabled();
            ImGui::SetNextItemWidth(200 * dpi_scale_);
            ImGui::SliderFloat(text(Text::CameraShakeAmplitude), &camera_shake_, 0.0f, 5.0f, "%.2f");
            ImGui::SameLine();
            ImGui::BeginDisabled(!game_features::set_camera_shake_available());
            if (ImGui::Button(text(Text::ApplyCameraShake))) game_features::set_camera_shake(camera_shake_);
            ImGui::EndDisabled();
        }
        end_card();
        if (begin_card(text(Text::PedSpawnSection))) {
            hint(text(Text::PedSpawnHelp));
            ImGui::SetNextItemWidth(260 * dpi_scale_);
            ImGui::InputTextWithHint(text(Text::PedModelName), "0x...", ped_model_, sizeof(ped_model_));
            const bool can_spawn = trainer_features::ped_spawn_available() && !trainer_features::ped_spawn_pending();
            int i = 0;
            if (grid_button(text(Text::PedSpawnButton), 3, i++, can_spawn)) trainer_features::spawn_ped(ped_model_);
            if (grid_button(text(Text::PedCloneCurrent), 3, i++, can_spawn && trainer_features::spawn_player_clone_available()))
                trainer_features::spawn_player_clone();
            if (grid_button(text(Text::PedSpawnCleanup), 3, i++, trainer_features::ped_spawn_available()))
                trainer_features::delete_spawned_peds();
            ImGui::TextDisabled(text(Text::PedSpawnCount), static_cast<unsigned>(trainer_features::spawned_ped_count()));
        }
        end_card();
    }

    void draw_world_extras() {
        using extra_features::Action;
        using extra_features::Toggle;
        if (begin_card(text(Text::TimeShortcuts))) {
            int i = 0;
            extra_button(Action::HourBack, Text::HourBack, 3, i++);
            extra_button(Action::HourForward, Text::HourForward, 3, i++);
            extra_button(Action::Morning, Text::Morning, 3, i++);
            extra_button(Action::Noon, Text::Noon, 3, i++);
            extra_button(Action::Evening, Text::Evening, 3, i++);
            extra_button(Action::Midnight, Text::Midnight, 3, i++);
            extra_toggle(Toggle::FollowPcClock, Text::FollowPcClock);
        }
        end_card();
        draw_world_upstream();
        if (begin_card(text(Text::WorldSection))) {
            ImGui::SetNextItemWidth(240 * dpi_scale_);
            if (ImGui::SliderFloat(text(Text::TrafficDensity), &traffic_density_, 0.0f, 2.0f, "x%.2f"))
                extra_features::set_traffic_density(traffic_density_);
            ImGui::SetNextItemWidth(240 * dpi_scale_);
            if (ImGui::SliderFloat(text(Text::PedDensity), &ped_density_, 0.0f, 2.0f, "x%.2f"))
                extra_features::set_ped_density(ped_density_);
            extra_toggle(Toggle::NoCops, Text::NoCops);
            extra_toggle(Toggle::NoTrains, Text::NoTrains);
            extra_toggle(Toggle::NoBoats, Text::NoBoats);
            extra_toggle(Toggle::PedsFlee, Text::PedsFlee);
            extra_toggle(Toggle::NoNpcs, Text::NoNpcs);
            const Text gravity[]{Text::GravityNormal, Text::GravityLow, Text::GravityVeryLow, Text::GravityNone};
            ImGui::SetNextItemWidth(240 * dpi_scale_);
            if (ImGui::BeginCombo(text(Text::Gravity), text(gravity[gravity_]))) {
                for (int g = 0; g < 4; ++g)
                    if (ImGui::Selectable(text(gravity[g]), gravity_ == g)) {
                        gravity_ = g;
                        extra_features::set_gravity(g);
                    }
                ImGui::EndCombo();
            }
            ImGui::SetNextItemWidth(240 * dpi_scale_);
            ImGui::SliderFloat(text(Text::Rain), &rain_, 0.0f, 1.0f, "%.2f");
            ImGui::SetNextItemWidth(240 * dpi_scale_);
            ImGui::SliderFloat(text(Text::WindSpeed), &wind_, 0.0f, 12.0f, "%.0f");
            ImGui::BeginDisabled(!extra_features::available());
            if (ImGui::Button(text(Text::ApplyRainWind))) {
                extra_features::set_rain(rain_);
                extra_features::set_wind(wind_);
            }
            ImGui::EndDisabled();
            int i = 0;
            extra_button(Action::ClearWeatherPersist, Text::ClearWeatherPersist, 3, i++);
            extra_button(Action::RandomWeather, Text::RandomWeather, 3, i++);
            extra_button(Action::ClearArea, Text::ClearArea, 3, i++);
            extra_button(Action::ExplosionAhead, Text::ExplosionAhead, 3, i++);
        }
        end_card();
        if (begin_card(text(Text::NearbySection))) {
            hint(text(Text::NearbyHelp));
            int i = 0;
            extra_button(Action::KillNearbyPeds, Text::KillNearbyPeds, 3, i++);
            extra_button(Action::StopNearbyPeds, Text::StopNearbyPeds, 3, i++);
            extra_button(Action::StopFires, Text::StopFires, 3, i++);
            extra_button(Action::ExplodeNearbyVehicles, Text::ExplodeNearbyVehicles, 3, i++);
            extra_button(Action::RepairNearbyVehicles, Text::RepairNearbyVehicles, 3, i++);
            extra_button(Action::LaunchNearbyVehicles, Text::LaunchNearbyVehicles, 3, i++);
        }
        end_card();
        if (begin_card(text(Text::MiscSection))) {
            int i = 0;
            extra_button(Action::ClearScreenEffects, Text::ClearScreenEffects, 3, i++);
            extra_button(Action::NextRadioTrack, Text::NextRadioTrack, 3, i++);
            extra_button(Action::StopCameraShake, Text::StopCameraShake, 3, i++);
        }
        end_card();
    }

    void draw_automation() {
        if (begin_card(text(Text::AutomationPage))) {
            hint(text(Text::AutomationHelp));
            automation_toggle(game_features::Automation::AutoHeal, Text::AutoHeal);
            automation_toggle(game_features::Automation::NeverWanted, Text::NeverWanted);
            automation_toggle(game_features::Automation::AutoRepair, Text::AutoRepair);
            automation_toggle(game_features::Automation::AutoClean, Text::AutoClean);
            bool frozen = world_features::clock_frozen();
            ImGui::BeginDisabled(!world_features::clock_available());
            if (toggle(text(Text::FreezeClock), &frozen)) world_features::set_clock_freeze(frozen, clock_hour_, clock_minute_);
            ImGui::EndDisabled();
        }
        end_card();
    }

    void draw_settings() {
        if (begin_card(text(Text::Appearance))) {
            const Text themes[]{Text::ThemeViolet, Text::ThemeCyan, Text::ThemeEmerald, Text::ThemeAmber, Text::ThemeRose};
            for (int i = 0; i < static_cast<int>(std::size(themes)); ++i) {
                if (i) ImGui::SameLine();
                ImGui::PushID(i);
                const ImVec4 color = accent_color(i);
                ImGui::PushStyleColor(ImGuiCol_Button, color);
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered, mix(color, ImVec4(1, 1, 1, 1), 0.2f));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive, color);
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.05f, 0.05f, 0.08f, 1));
                ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, theme_ == i ? 2.0f : 0.0f);
                ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1, 1, 1, 1));
                if (ImGui::Button(text(themes[i]), ImVec2(0, 32 * dpi_scale_))) {
                    theme_ = i;
                    apply_theme();
                    save_settings();
                }
                ImGui::PopStyleColor();
                ImGui::PopStyleVar();
                ImGui::PopStyleColor(4);
                ImGui::PopID();
            }
            ImGui::SetNextItemWidth(220 * dpi_scale_);
            int percent = static_cast<int>(ui_scale_ * 100.0f + 0.5f);
            if (ImGui::SliderInt(text(Text::InterfaceScale), &percent, 80, 140, "%d%%", ImGuiSliderFlags_AlwaysClamp)) {
                ui_scale_ = static_cast<float>(percent) / 100.0f;
                settings_dirty_ = true;
            }
            if (toggle(text(Text::ShowNotifications), &notifications_)) save_settings();
            hint(text(Text::SettingsSaved));
        }
        end_card();
        if (begin_card(text(Text::HotkeysSection))) {
            const auto index_of = [](UINT key) {
                const auto found = std::find(std::begin(menu_hotkey_options), std::end(menu_hotkey_options), key);
                return found == std::end(menu_hotkey_options) ? 0 : static_cast<int>(found - std::begin(menu_hotkey_options));
            };
            const auto key_combo = [&](Text label, UINT& key, UINT other1, UINT other2) {
                int index = index_of(key);
                ImGui::SetNextItemWidth(160 * dpi_scale_);
                if (ImGui::Combo(text(label), &index, menu_hotkey_names, static_cast<int>(std::size(menu_hotkey_names)))) {
                    const auto selected = menu_hotkey_options[index];
                    if (selected != other1 && selected != other2) {
                        key = selected;
                        save_settings();
                    } else {
                        hotkey_conflict_ = true;
                    }
                }
            };
            key_combo(Text::MenuHotkeyPrimary, menu_hotkey_primary_, menu_hotkey_secondary_, waypoint_hotkey_);
            key_combo(Text::MenuHotkeySecondary, menu_hotkey_secondary_, menu_hotkey_primary_, waypoint_hotkey_);
            key_combo(Text::WaypointHotkey, waypoint_hotkey_, menu_hotkey_primary_, menu_hotkey_secondary_);
            hint(text(hotkey_conflict_ ? Text::HotkeyConflict : Text::HotkeyHelp));
            if (toggle(text(Text::VehicleSpeedometerOverlay), &overlay_enabled_)) save_settings();
            const char* units[]{text(Text::Kmh), text(Text::Mph)};
            ImGui::SetNextItemWidth(160 * dpi_scale_);
            if (ImGui::Combo(text(Text::VehicleSpeedUnit), &speed_unit_, units, 2)) save_settings();
        }
        end_card();
        if (begin_card(text(Text::AboutSection))) {
            ImGui::TextUnformatted(text(Text::QqGroup));
            ImGui::Text("VIctory PID  %lu", GetCurrentProcessId());
            const auto runtime_status = utf8(native_invoker::status());
            ImGui::TextWrapped(text(Text::NativeRuntime), runtime_status.c_str());
            const auto path = gta6master_log::file_path();
            if (!path.empty()) {
                ImGui::TextDisabled("%s", text(Text::LogFile));
                const auto log_path = utf8(path);
                ImGui::TextWrapped("%s", log_path.c_str());
            }
        }
        end_card();
    }

    void draw_logs() {
        const auto lines = gta6master_log::recent();
        log_filter_.Draw("##log_filter", -1);
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.04f, 0.045f, 0.06f, 1.0f));
        ImGui::BeginChild("Log output", ImVec2(0, 0), ImGuiChildFlags_Borders);
        for (const auto& line : lines) {
            if (!log_filter_.PassFilter(line.c_str())) continue;
            const bool failure = line.find("fail") != std::string::npos || line.find("Fail") != std::string::npos;
            if (failure) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.48f, 0.48f, 1.0f));
            ImGui::TextWrapped("%s", line.c_str());
            if (failure) ImGui::PopStyleColor();
        }
        if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 8.0f) ImGui::SetScrollHereY(1.0f);
        ImGui::EndChild();
        ImGui::PopStyleColor();
    }

    void draw_scripts() {
        if (ImGui::BeginTabBar("Scripts")) {
            if (ImGui::BeginTabItem(text(Text::ScriptsTab))) {
                lua_scripts::draw_manager_tab(language_);
                ImGui::EndTabItem();
            }
            lua_scripts::draw_registered_tabs();
            ImGui::EndTabBar();
        }
    }

    void draw_notifications() {
        const auto status = game_features::status();
        const auto now = GetTickCount64();
        if (status != last_status_) {
            last_status_ = status;
            status_changed_at_ = now;
        }
        if (!notifications_ || now - status_changed_at_ > 3500 || status_changed_at_ == 0) return;
        const float alpha = std::clamp(1.0f - (static_cast<float>(now - status_changed_at_) - 2800.0f) / 700.0f, 0.0f, 1.0f);
        const auto& io = ImGui::GetIO();
        ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 18 * dpi_scale_, io.DisplaySize.y - 48 * dpi_scale_),
            ImGuiCond_Always, ImVec2(1, 1));
        ImGui::SetNextWindowBgAlpha(0.96f * alpha);
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 10 * dpi_scale_);
        ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.12f, 0.13f, 0.17f, 1));
        ImGui::PushStyleColor(ImGuiCol_Border, accent_color(theme_));
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(io.DisplaySize.x * 0.6f, FLT_MAX));
        constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
            ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoSavedSettings;
        if (ImGui::Begin("##toast", nullptr, flags)) {
            ImGui::PushTextWrapPos(io.DisplaySize.x * 0.55f);
            ImGui::TextUnformatted(text(status));
            ImGui::PopTextWrapPos();
        }
        ImGui::End();
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(2);
    }

    HRESULT draw() {
        if (overlay_active_) return draw_overlay();
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::GetStyle().FontScaleMain = ui_scale_;
        ImGui::NewFrame();
        const auto& io = ImGui::GetIO();
        ImGui::SetNextWindowPos(ImVec2(0, 0));
        ImGui::SetNextWindowSize(io.DisplaySize);
        constexpr auto flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus;
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::Begin("gta6master", nullptr, flags);
        ImGui::PopStyleVar();
        const ImVec4 accent = accent_color(theme_);
        auto* draw_list = ImGui::GetWindowDrawList();
        const float header_height = 48.0f * dpi_scale_;
        const float footer_height = 30.0f * dpi_scale_;
        const float sidebar_width = 190.0f * dpi_scale_;

        // Header: gradient accent strip, title and runtime indicator. Doubles as the drag handle.
        draw_list->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(io.DisplaySize.x, header_height),
            ImGui::GetColorU32(mix(ImVec4(0.055f, 0.062f, 0.082f, 1), accent, 0.30f)),
            ImGui::GetColorU32(ImVec4(0.055f, 0.062f, 0.082f, 1)),
            ImGui::GetColorU32(ImVec4(0.055f, 0.062f, 0.082f, 1)),
            ImGui::GetColorU32(mix(ImVec4(0.055f, 0.062f, 0.082f, 1), accent, 0.18f)));
        draw_list->AddLine(ImVec2(0, header_height - 1), ImVec2(io.DisplaySize.x, header_height - 1),
            ImGui::GetColorU32(ImVec4(accent.x, accent.y, accent.z, 0.55f)));
        ImGui::SetCursorPos(ImVec2(20 * dpi_scale_, (header_height - ImGui::GetFontSize() * 1.25f) * 0.5f));
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.25f);
        ImGui::TextUnformatted(text(Text::AppTitle));
        ImGui::PopFont();
        ImGui::SameLine();
        ImGui::TextDisabled("·  %s", plain(page_title(static_cast<Page>(page_))).c_str());
        {
            const bool ready = native_invoker::ready();
            const char* label = text(ready ? Text::RuntimeReady : Text::RuntimeNotReady);
            const auto key_name = [](UINT key) {
                const auto found = std::find(std::begin(menu_hotkey_options), std::end(menu_hotkey_options), key);
                return found == std::end(menu_hotkey_options) ? "?" : menu_hotkey_names[found - std::begin(menu_hotkey_options)];
            };
            const std::string keys = std::string("  ") + key_name(menu_hotkey_primary_) + " / " + key_name(menu_hotkey_secondary_) + " / Esc";
            const float label_width = ImGui::CalcTextSize(label).x + ImGui::CalcTextSize(keys.c_str()).x + 60 * dpi_scale_;
            ImGui::SameLine(io.DisplaySize.x - label_width);
            const ImVec2 dot = ImGui::GetCursorScreenPos();
            draw_list->AddCircleFilled(ImVec2(dot.x + 5 * dpi_scale_, dot.y + ImGui::GetTextLineHeight() * 0.5f),
                4.5f * dpi_scale_, ready ? IM_COL32(72, 220, 130, 255) : IM_COL32(240, 180, 60, 255));
            ImGui::Dummy(ImVec2(14 * dpi_scale_, 0));
            ImGui::SameLine();
            ImGui::TextUnformatted(label);
            ImGui::SameLine();
            ImGui::TextDisabled("%s", keys.c_str());
        }

        // Sidebar navigation.
        ImGui::SetCursorPos(ImVec2(0, header_height));
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.045f, 0.050f, 0.068f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10 * dpi_scale_, 12 * dpi_scale_));
        ImGui::BeginChild("##sidebar", ImVec2(sidebar_width, io.DisplaySize.y - header_height - footer_height),
            ImGuiChildFlags_AlwaysUseWindowPadding);
        for (int i = 0; i < static_cast<int>(Page::Count); ++i) {
            const auto page = static_cast<Page>(i);
            if (page == Page::Automation || page == Page::Scripts) {
                ImGui::Spacing();
                ImGui::Separator();
                ImGui::Spacing();
            }
            const bool selected = page_ == i;
            const ImVec2 start = ImGui::GetCursorScreenPos();
            ImGui::PushStyleVar(ImGuiStyleVar_SelectableTextAlign, ImVec2(0, 0.5f));
            ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8 * dpi_scale_);
            const auto label = "   " + plain(page_title(page)) + "###nav" + std::to_string(i);
            if (ImGui::Selectable(label.c_str(), selected, 0, ImVec2(0, 34 * dpi_scale_)) && !selected) {
                page_ = i;
                save_settings();
            }
            ImGui::PopStyleVar(2);
            if (selected) {
                draw_list = ImGui::GetWindowDrawList();
                draw_list->AddRectFilled(ImVec2(start.x, start.y + 8 * dpi_scale_),
                    ImVec2(start.x + 3.5f * dpi_scale_, start.y + 26 * dpi_scale_), ImGui::GetColorU32(accent), 2.0f);
            }
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();

        // Content area.
        ImGui::SetCursorPos(ImVec2(sidebar_width, header_height));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(20 * dpi_scale_, 16 * dpi_scale_));
        ImGui::BeginChild("##content", ImVec2(io.DisplaySize.x - sidebar_width, io.DisplaySize.y - header_height - footer_height),
            ImGuiChildFlags_AlwaysUseWindowPadding);
        switch (static_cast<Page>(page_)) {
        case Page::Dashboard: draw_dashboard(); break;
        case Page::Player: draw_player(); break;
        case Page::Attributes: draw_attributes(); break;
        case Page::Vehicle: draw_vehicle(); break;
        case Page::Weapons: draw_weapons(); break;
        case Page::Map:
            draw_teleport_card();
            if (begin_card(text(Text::SavedLocations))) draw_map();
            end_card();
            break;
        case Page::World:
            if (begin_card(plain(Text::WorldTab).c_str())) {
                draw_world();
                if (world_features::clock_frozen()) world_features::set_clock_freeze(true, clock_hour_, clock_minute_);
            }
            end_card();
            draw_world_extras();
            break;
        case Page::Automation: draw_automation(); break;
        case Page::Scripts: draw_scripts(); break;
        case Page::Logs: draw_logs(); break;
        default: draw_settings(); break;
        }
        ImGui::EndChild();
        ImGui::PopStyleVar();

        // Footer status bar.
        draw_list = ImGui::GetWindowDrawList();
        const float footer_y = io.DisplaySize.y - footer_height;
        draw_list->AddRectFilled(ImVec2(0, footer_y), io.DisplaySize, ImGui::GetColorU32(ImVec4(0.040f, 0.045f, 0.060f, 1)));
        draw_list->AddLine(ImVec2(0, footer_y), ImVec2(io.DisplaySize.x, footer_y), ImGui::GetColorU32(ImGuiCol_Border));
        ImGui::SetCursorPos(ImVec2(14 * dpi_scale_, footer_y + (footer_height - ImGui::GetTextLineHeight()) * 0.5f));
        ImGui::TextDisabled("%s", text(game_features::status()));
        ImGui::End();
        draw_notifications();

        if (settings_dirty_ && !ImGui::IsAnyItemActive()) {
            settings_dirty_ = false;
            save_settings();
        }
        ImGui::Render();

        constexpr float background[] = {0.055f, 0.062f, 0.082f, 1.0f};
        device_context_->OMSetRenderTargets(1, target_.GetAddressOf(), nullptr);
        device_context_->ClearRenderTargetView(target_.Get(), background);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        return swap_chain_->Present(0, 0);
    }

    HINSTANCE instance_;
    HWND window_{};
    int wanted_level_{};
    int max_wanted_level_{5};
    std::int64_t cash_amount_{20000};
    int bank_level_{};
    char wardrobe_filter_[64]{};
    float paint_colour_[3]{0.85f, 0.1f, 0.1f};
    int search_weapon_{-1};
    bool giving_weapons_{false};
    bool missing_search_armed_{false};
    float max_speed_{};
    int accuracy_{100};
    int opacity_{255};
    float steer_bias_{};
    ULONGLONG next_health_refresh_{};
    ULONGLONG next_world_refresh_{};
    ULONGLONG next_location_load_{};
    std::vector<saved_locations::Location> locations_;
    std::string selected_location_;
    char location_name_[128]{};
    ImGuiTextFilter location_filter_;
    float destination_coordinates_[3]{};
    float destination_heading_{};
    std::string pending_location_delete_;
    bool location_file_error_{};
    int clock_hour_{12};
    int clock_minute_{};
    float time_scale_{1.0f};
    float stamina_depletion_{1.0f};
    float noclip_speed_{10.0f};
    int progress_character_{};
    int attribute_ranks_[2][4]{{100, 100, 100, 100}, {100, 100, 100, 100}};
    int criminal_record_[2]{};
    int relationship_points_{50};
    std::size_t spawn_preset_{};
    bool spawn_tuner_{};
    bool spawn_without_tracker_{true};
    int spawn_category_{-1};
    char spawn_search_[128]{};
    float spawn_distance_{10.0f};
    const WeaponPreset* selected_weapon_{};
    int weapon_category_{-1};
    ImGuiTextFilter weapon_filter_;
    float stamina_recharge_{1.0f};
    int page_{};
    int theme_{};
    float ui_scale_{1.0f};
    float grid_width_{};
    float tp_forward_distance_{10.0f};
    bool spawn_make_owned_{true};
    UINT menu_hotkey_primary_{VK_INSERT};
    UINT menu_hotkey_secondary_{VK_F5};
    UINT waypoint_hotkey_{VK_F6};
    bool overlay_enabled_{};
    bool overlay_active_{};
    bool hotkey_conflict_{};
    int speed_unit_{};   // 0 km/h, 1 mph
    int buffer_width_{};
    int buffer_height_{};
    bool spawn_unlocked_{};
    bool spawn_enter_{};
    int weapon_ammo_{0};
    std::size_t ammo_type_{};
    int ammo_type_amount_{250};
    float coordinates_[3]{};
    float heading_{};
    int max_health_{200};
    float health_recharge_{1.0f};
    int vital_index_{};
    float vital_fraction_{1.0f};
    char ped_model_[20]{};
    float clock_speed_{1.0f};
    float wind_direction_{};
    float timecycle_strength_{1.0f};
    float camera_shake_{};
    float run_rate_{1.5f};
    float engine_power_{1.0f};
    float traffic_density_{1.0f};
    float ped_density_{1.0f};
    float rain_{};
    float wind_{};
    int gravity_{};
    int weapon_set_{};
    std::vector<vehicle_spawn::GarageEntry> garage_;
    ULONGLONG next_garage_load_{};
    int garage_selected_{-1};
    char garage_name_[96]{};
    bool notifications_{true};
    static inline bool include_equipment_{};
    bool settings_dirty_{};
    Text last_status_{Text::RuntimeStarting};
    ULONGLONG status_changed_at_{};
    ImGuiTextFilter log_filter_;
    std::uint32_t selected_weather_{};
    bool class_registered_{};
    bool win32_ready_{};
    bool dx11_ready_{};
    bool chinese_font_available_{};
    i18n::Language language_{i18n::Language::English};
    int width_{};
    int height_{};
    float dpi_scale_{};
    ImGuiContext* context_{};
    ComPtr<IDXGISwapChain> swap_chain_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> device_context_;
    ComPtr<ID3D11RenderTargetView> target_;
};

DWORD run_session(HINSTANCE instance) {
    gta6master_log::initialize();
    gta6master_log::write("gta6master session started in VIctory PID " +
        std::to_string(GetCurrentProcessId()) + ".");
    const auto pid = GetCurrentProcessId();
    Handle map(OpenFileMappingW(FILE_MAP_WRITE, FALSE, ipc_name(pid, L".state").c_str()));
    Handle ready(OpenEventW(EVENT_MODIFY_STATE, FALSE, ipc_name(pid, L".ready").c_str()));
    Handle stop(OpenEventW(SYNCHRONIZE, FALSE, ipc_name(pid, L".stop").c_str()));
    if (!map || !ready || !stop) {
        gta6master_log::write("Startup failed: loader IPC objects could not be opened.");
        gta6master_log::shutdown();
        return 1;
    }
    SessionView session(map.value, FILE_MAP_WRITE);
    if (!session.data) {
        gta6master_log::write("Startup failed: loader IPC memory could not be mapped.");
        gta6master_log::shutdown();
        return 1;
    }

    const auto report = [&](Startup status) {
        InterlockedExchange(&session.data->startup, static_cast<LONG>(status));
        SetEvent(ready.value);
    };
    const auto game = reinterpret_cast<HWND>(session.data->game_window);
    DWORD owner{};
    GetWindowThreadProcessId(game, &owner);
    if (owner != pid) {
        gta6master_log::write("Startup failed: game window owner does not match the VIctory PID.");
        report(Startup::InvalidWindow);
        gta6master_log::shutdown();
        return 1;
    }
    Menu menu(instance);
    if (!menu.initialize(game)) {
        gta6master_log::write("Startup failed: menu renderer initialization failed.");
        report(Startup::GraphicsError);
        gta6master_log::shutdown();
        return 1;
    }
    gta6master_log::write("gta6master menu initialized.");
    lua_scripts::initialize();
    report(Startup::Ready);
    // The trainer can be loaded before VIctory has mapped the game: look again every two seconds for
    // three minutes until the game image shows up.
    std::atomic<bool> leaving{false};
    std::thread runtime_thread([&leaving] {
        for (int attempt = 0; attempt < 90 && !leaving.load(); ++attempt) {
            if (native_invoker::initialize() || native_invoker::game_image_base()) return;
            if (attempt == 0) gta6master_log::write("Waiting for the game image to be mapped; retrying.");
            for (int i = 0; i < 20 && !leaving.load(); ++i) Sleep(100);
        }
    });
    menu.run(game, stop.value);
    leaving.store(true);
    lua_scripts::shutdown();
    if (runtime_thread.joinable()) runtime_thread.join();
    if (!game_features::shutdown()) gta6master_log::write("Timed out restoring temporary trainer settings before unload.");
    gta6master_log::write("gta6master menu session is stopping.");
    const bool stopped = native_invoker::shutdown();
    if (!stopped) gta6master_log::write("Native hook shutdown failed; the DLL remains pinned.");
    gta6master_log::shutdown();
    return stopped ? 0 : 2;
}

DWORD WINAPI session_thread(void* instance) {
    const auto module = static_cast<HINSTANCE>(instance);
    const auto result = run_session(module);
    if (result == 2) {
        HMODULE pinned{};
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
            reinterpret_cast<LPCWSTR>(&session_thread), &pinned);
    }
    FreeLibraryAndExitThread(module, result);
}

} // namespace

BOOL APIENTRY DllMain(HINSTANCE instance, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH) {
        // Windows calls the worker after DLL_PROCESS_ATTACH returns. Keep all
        // window, graphics and session initialization outside the loader lock.
        const HANDLE thread = CreateThread(nullptr, 0, session_thread, instance, 0, nullptr);
        if (!thread) return FALSE;
        CloseHandle(thread);
    }
    return TRUE;
}

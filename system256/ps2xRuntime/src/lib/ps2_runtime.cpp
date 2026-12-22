#include "ps2_runtime.h"
#include "tc4_gif_capture.inl"
#include "tc4_street_textures.inl"
#include "../../../tc4_shoot_button.h"
#include "ps2_log.h"
#include "ps2_stubs.h"
#include "ps2_syscalls.h"
#include "game_overrides.h"
#include "ps2_runtime_macros.h"
#include "runtime/gs/gs_frontend.h"
#include "runtime/gs/gs_cpu_backend.h"
#include "runtime/ee_scheduler.h"
#include "runtime/vpn3_aim.h"
#include "runtime/vpn3_aspect.h"
#include "tc4_aim.h"
#include "../../../tc4-link/gyro_api.h"

#include "../../../tc4-link/input_api.h"
#include "../../../tc4-link/campaign_input.h"
static std::atomic<bool> tc4Playing{false};
static std::atomic<bool> tc4NextWeapon{false};
extern "C" __declspec(dllimport) int tc4paused(int);
extern "C" __declspec(dllimport) int tc4chapter(unsigned char*,unsigned,int);
static std::atomic<int> chapterRequest{0}, chapterStatus{0};
// Publish the curtain before either cabinet releases the paused guest.
// Only the EE thread can confirm the destination (including a restart).
static std::atomic<int> chapterCurtain{0};
static std::atomic<bool> chapterSettled{false};
int tc4LoadingChapter() { return chapterCurtain.load(); }
static std::atomic<bool> tc4Practice{false}, tc4PracticeAmmo{false};
extern "C" __declspec(dllimport) int tc4link(unsigned char*,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned,unsigned*);
#include "ThreadNaming.h"
#include "Kernel/Stubs/Audio.h"
#include "Kernel/Stubs/GS.h"
#include "Kernel/Stubs/MPEG.h"
#include "ps2_host_backend.h"
#include "ps2_iop_host.h"
#include "ps2_vif1_worker.h"
#include "ps2_audio_stream.h"
#include "tc4_results_audio.h"
#include "ps2x/iop/iop_subsystem.h"

#ifdef _WIN32
#include "ps2x/iop/vpn3_cabinet_state.h"
#include "vpn3_cabinet_outputs.h"
#endif

#ifdef PS2X_HAVE_KZVU
#include "kzvu.h"
#endif
#ifdef PS2X_HAVE_KZGS
#include "runtime/gs/gs_kzgs_backend.h"
#include "runtime/vpn3_resolution.h"
#include "kzgs.h"
#include "tc4_pause.h"
#include "../../../tc4-link/local_bindings.inl"

#include "../../../royale/tc4_ui.h"
#include "../../../tc4_guide.h"
#include "../../../royale/tc4_crt.h"
#include "vpn3_lightgun_frame.h"
#if defined(_WIN32)
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include "vpn3_raw_mouse.h"
#endif
#endif
#include "vpn3_desktop.h"
#ifdef VPN3_LOCAL_BOSS_RECIPES
#include "boss_setup_file.h"
#else
#include "vpn3_boss_practice.h"
#endif
#include "vpn3_practice_records.h"
#if defined(PS2X_HAVE_KZVU) || defined(PS2X_HAVE_KZGS)
void ps2xUseLocalAssertionHandler() noexcept;
#endif

#include <iostream>
#include <stdexcept>
#include <fstream>
#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <limits>
#include <chrono>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <unordered_map>
#include <sstream>

namespace ps2_stubs
{
    void resetSifState();
}

namespace ps2x::iop::detail
{
    void setVpn3EffectsVolume(int percent);
}

#define ELF_MAGIC 0x464C457F // "\x7FELF" in little endian
#define ET_EXEC 2            // Executable file
#define EM_MIPS 8            // MIPS architecture
#define PT_LOAD 1            // Loadable segment

static constexpr int FB_WIDTH = 640;
static constexpr int FB_HEIGHT = 512;
static constexpr int DEFAULT_DISPLAY_HEIGHT = 448;
static constexpr uint32_t DEFAULT_FB_SIZE = FB_WIDTH * FB_HEIGHT * 4;
static constexpr uint32_t DEFAULT_FB_ADDR = (PS2_RAM_SIZE - DEFAULT_FB_SIZE - 0x10000u);

static uint32_t readVpn3Word(const uint8_t *rdram, uint32_t address)
{
    uint32_t value = 0u;
    const uint32_t offset = address & PS2_RAM_MASK;
    if (offset <= PS2_RAM_SIZE - sizeof(value))
        std::memcpy(&value, rdram + offset, sizeof(value));
    return value;
}

namespace
{
    struct Vpn3StreamVolume
    {
        uint32_t handleSlot;
        std::atomic<int> attenuation;
        uint32_t lastHandle = 0;
        int guestVolume = 0;
        int appliedAttenuation = 0;
    };

    Vpn3StreamVolume vpn3Music{0x425D60u, vpn3::attenuation(vpn3::setting("VPN3_VOLUME_MUSIC", 100, 0, 100))};
    Vpn3StreamVolume vpn3Voice{0x425D64u, vpn3::attenuation(vpn3::setting("VPN3_VOLUME_VOICE", 100, 0, 100))};

    void refreshVpn3StreamVolume(uint8_t *rdram, Vpn3StreamVolume &stream)
    {
        const int attenuation = stream.attenuation.load(std::memory_order_relaxed);
        if (attenuation == stream.appliedAttenuation)
            return;
        stream.appliedAttenuation = attenuation;
        const uint32_t handle = readVpn3Word(rdram, stream.handleSlot);
        if (handle != stream.lastHandle || handle < 0x100000u || handle > PS2_RAM_SIZE - 0x42u)
            return;
        const uint32_t audioHandle = readVpn3Word(rdram, handle + 0xCu);
        if (audioHandle < 0x100000u || audioHandle > PS2_RAM_SIZE - 0x34u)
            return;

        // The setters ADXT_SetOutVol and PS2RNA_SetOutVol store these two fields.
        // Perform the update on the EE thread, which owns both objects.
        const int32_t volume = std::max(-999, stream.guestVolume + attenuation);
        const int16_t adxtVolume = static_cast<int16_t>(volume);
        std::memcpy(rdram + handle + 0x40u, &adxtVolume, sizeof(adxtVolume));
        std::memcpy(rdram + audioHandle + 0x30u, &volume, sizeof(volume));
    }

#ifdef PS2X_HAVE_KZGS
    int vpn3SightFromEnvironment(const char *variable, int fallback)
    {
        if (const char *sight = std::getenv(variable))
        {
            const auto match = std::find(vpn3::sights.begin(), vpn3::sights.end(), sight);
            if (match != vpn3::sights.end())
                return static_cast<int>(match - vpn3::sights.begin());
        }
        return fallback;
    }

    int tc4WindowMode();
    KzgsPauseSettings vpn3PauseSettingsFromEnvironment(const std::array<int, vpn3::ControlCount> &bindings)
    {
        const char *aa = std::getenv("VPN3_AA");
        const int af = vpn3::setting("VPN3_AF", 0, 0, 16);
        KzgsPauseSettings settings{vpn3::setting("VPN3_VOLUME_MASTER", 100, 0, 400),
                vpn3::setting("VPN3_VOLUME_MUSIC", 100, 0, 100),
                vpn3::setting("VPN3_VOLUME_VOICE", 100, 0, 100),
                vpn3::setting("VPN3_VOLUME_EFFECTS", 100, 0, 100),
                vpn3::arcadeCrtSetting().load(std::memory_order_relaxed), aa && std::string_view(aa) == "fxaa",
                af == 2 || af == 4 || af == 8 || af == 16 ? af : 0,
                vpn3::lightgunBorderStrength(), vpn3::setting("VPN3_SHOW_FPS", 0, 0, 1) != 0};
        settings.sharpness = vpn3::sharpness();
        settings.bloom = vpn3::setting("VPN3_BLOOM", 0, 0, 2);
        settings.resolution = static_cast<int>(&vpn3::selectedResolution() - vpn3::resolutions.data());
        int lastMode = vpn3::MouseAndController;
#ifdef _WIN32
        lastMode = vpn3::RawRelative;
#endif
        settings.playerMode = vpn3::setting("VPN3_PLAYER_MODE", vpn3::Automatic, vpn3::Automatic, lastMode);
        settings.dumpAllHud = vpn3::setting("VPN3_DUMP_ALL_HUD", 0, 0, 1) != 0;
        settings.dumpHud = vpn3::setting("VPN3_DUMP_HUD", 0, 0, 1) != 0;
        settings.hdUI = vpn3::setting("VPN3_HD_UI", 0, 0, 1) != 0;
        settings.windowMode = tc4WindowMode();
        settings.arcadeSafe = vpn3::setting("VPN3_ARCADE_SAFE", 0, 0, 2);
        settings.guideFocus = vpn3::setting("VPN3_GUIDE_FOCUS", 1, 0, 1) != 0;
        settings.vsync = vpn3::setting("VPN3_VSYNC", 0, 0, 1) != 0;
        settings.sight = vpn3SightFromEnvironment("VPN3_SIGHT", 0);
        settings.p2Sight = vpn3SightFromEnvironment("VPN3_P2_SIGHT", 2);
        settings.sightSize = {vpn3::setting("VPN3_SIGHT_SIZE", 100, 50, vpn3::maxSightSize),
                              vpn3::setting("VPN3_P2_SIGHT_SIZE", 100, 50, vpn3::maxSightSize)};
        settings.sightThickness = {vpn3::setting("VPN3_SIGHT_THICKNESS", 100, 50, vpn3::maxSightThickness),
                                   vpn3::setting("VPN3_P2_SIGHT_THICKNESS", 100, 50, vpn3::maxSightThickness)};
        settings.mouseAimOffsetX = vpn3::setting("VPN3_MOUSE_AIM_OFFSET_X", 0, -vpn3::maxMouseAimOffset, vpn3::maxMouseAimOffset);
        settings.mouseAimOffsetY = vpn3::setting("VPN3_MOUSE_AIM_OFFSET_Y", 0, -vpn3::maxMouseAimOffset, vpn3::maxMouseAimOffset);
        settings.secondCabinet = std::getenv("TC4_LINK_SIDE") && *std::getenv("TC4_LINK_SIDE")=='2';
        settings.sensitivity[settings.secondCabinet]=vpn3::setting("VPN3_SENSITIVITY",100,10,300);
        settings.pedalHide=vpn3::setting("VPN3_PEDAL_HIDE",0,0,1)!=0;
        settings.cabinetOutputs=vpn3::setting("VPN3_CABINET_OUTPUTS",0,0,1)!=0;
        const char* inputMode=std::getenv("TC4_LINK_INPUT");
        settings.keyboardOnly = inputMode && (*inputMode=='k' || *inputMode=='K');
        if(!settings.secondCabinet) settings.extraBindings=KzgsPauseSettings::firstKeyboard;
        for (auto *buttons : {&settings.p1Buttons,&settings.p2Buttons}) {
            uint32_t usedButtons=0;
            for (size_t i=0;i<buttons->size();++i) {
                std::string name=vpn3::padBindings[i].environment;
                if(buttons==&settings.p1Buttons)name[6]='1';
                int key=vpn3::setting(name.c_str(),0,0,vpn3::padButtonCount-1);
                if(key!=14 && !(usedButtons & vpn3::padButtonMask(key))){
                    (*buttons)[i]=key;
                    usedButtons |= vpn3::padButtonMask(key);
                }
            }
        }
        auto valid=[](auto keys,bool keyboard){
            for(size_t i=0;i<keys.size();++i){
                const int key=keys[i];
                if(!key && (i==vpn3::NextWeapon || (!keyboard && i>=vpn3::AimLeft)))continue;
                if(!vpn3::validBinding(key) || (keyboard && key<0))return false;
                if(std::find(keys.begin(),keys.begin()+i,key)!=keys.begin()+i)return false;
            }
            return true;
        };
        if(valid(bindings,false))settings.bindings=bindings;
        auto extra=settings.extraBindings;
        for(size_t i=0;i<extra.size();++i){
            const auto name=std::string("VPN3_KEYS_")+(vpn3::controlBindings[i].environment+10);
            extra[i]=vpn3::setting(name.c_str(),extra[i],i==vpn3::NextWeapon?0:1,348);
        }
        if(valid(extra,true))settings.extraBindings=extra;
        if(settings.keyboardOnly)std::swap(settings.bindings,settings.extraBindings);
        return settings;
    }

    void fitVpn3Window(const vpn3::Resolution &resolution, bool center)
    {
        const int monitor = GetCurrentMonitor();
        const int monitorWidth = GetMonitorWidth(monitor);
        const int monitorHeight = GetMonitorHeight(monitor);
        if (monitorWidth <= 320 || monitorHeight <= 240)
            return;
        const double fit = std::min({1.0, (monitorWidth - 32.0) / resolution.width,
                                     (monitorHeight - 96.0) / resolution.height});
        const int width = static_cast<int>(resolution.width * fit);
        const int height = static_cast<int>(resolution.height * fit);
        const Vector2 position = GetMonitorPosition(monitor);
        SetWindowSize(width, height);
        if (center)
            SetWindowPosition(static_cast<int>(position.x) + (monitorWidth - width) / 2,
                              static_cast<int>(position.y) + (monitorHeight - height) / 2);
    }

    // Numbering is shared with the launcher. Each local cabinet gets half the desktop.
    int tc4WindowMode()
    {
        if (vpn3::splitScreen() != vpn3::SplitScreen::Off) return 0;
        if (std::getenv("TC4_LINK_WINDOW_TEST")) return 2;
        const int mode = vpn3::setting("VPN3_WINDOW_MODE", 0, 0, 2);
        return (mode == 1 && std::getenv("TC4_LINK_LOCAL")) ? 0 : mode;
    }

    void tc4SetWindowMode(int mode, const vpn3::Resolution& resolution)
    {
        const bool pair = std::getenv("TC4_LINK_LOCAL") != nullptr;
        if (pair)
        {
            if (mode == 2) ClearWindowState(FLAG_WINDOW_UNDECORATED);
            else SetWindowState(FLAG_WINDOW_UNDECORATED);
            const int monitor = GetCurrentMonitor();
            const auto origin = GetMonitorPosition(monitor);
            const int w = GetMonitorWidth(monitor) / 2, h = GetMonitorHeight(monitor);
            const bool right = vpn3::setting("TC4_LINK_SIDE", 1, 1, 2) == 2;
            if (vpn3::splitScreen() != vpn3::SplitScreen::Off) {
                SetWindowSize(right ? GetMonitorWidth(monitor) - w : w, h);
                SetWindowPosition(int(origin.x) + (right ? w : 0), int(origin.y));
                return;
            }
            const int height = std::min(h - 80, w * 9 / 16);
            SetWindowSize(std::max(320, w - (mode == 2 ? 18 : 0)), std::max(240, height));
            SetWindowPosition(int(origin.x) + (right ? w : 0) + (mode == 2 ? 9 : 0),
                              int(origin.y) + (h - height) / 2);
            return;
        }
        if (IsWindowFullscreen()) ToggleFullscreen();
        if (IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE)) ToggleBorderlessWindowed();
        if (mode == 2)
        {
            fitVpn3Window(resolution, true);
        }
        else if (mode == 1)
        {
            // Enter GLFW monitor mode at the desktop size, independent of the GS raster.
            const int monitor = GetCurrentMonitor();
            const auto origin = GetMonitorPosition(monitor);
            SetWindowPosition(int(origin.x), int(origin.y));
            SetWindowSize(GetMonitorWidth(monitor), GetMonitorHeight(monitor));
            ToggleFullscreen();
        }
        else
        {
            ToggleBorderlessWindowed();
            ClearWindowState(FLAG_WINDOW_TOPMOST);
        }
    }

    void setVpn3ResolutionTitle(const vpn3::Resolution &resolution)
    {
        const char *gameName = std::getenv("TC4_SUPER_SYSTEM256") ? "Time Crisis 4 - " : "Vampire Night Export - ";
        const std::string title = std::string(gameName) + resolution.label;
        SetWindowTitle(title.c_str());
    }

    void applyVpn3PauseSettings(const KzgsPauseSettings &settings)
    {
        tc4::musicPercent.store(settings.music, std::memory_order_relaxed);
        tc4::voicePercent.store(settings.voice, std::memory_order_relaxed);
        tc4ui::enabled.store(settings.hdUI);
        tc4wide::bloom.store(settings.bloom, std::memory_order_relaxed);
        tc4ui::dumpHud.store(settings.dumpHud);
        tc4ui::dumpAllHud.store(settings.dumpAllHud);
        tc4::guideFocus.store(settings.guideFocus, std::memory_order_relaxed);
        spu2AudioSetMasterVolume(settings.master);
        ps2x::iop::detail::setVpn3EffectsVolume(settings.effects);
        vpn3Music.attenuation.store(vpn3::attenuation(settings.music), std::memory_order_relaxed);
        vpn3Voice.attenuation.store(vpn3::attenuation(settings.voice), std::memory_order_relaxed);
        vpn3::arcadeCrtSetting().store(settings.crt, std::memory_order_relaxed);
        vpn3::lightgunBorderSetting().store(settings.border, std::memory_order_relaxed);
        ps2x::hardware_gs::setDisplayOptions(settings.fxaa, settings.af, settings.vsync, settings.sharpness);
        kzgsSetShowFps(settings.showFps);
    }

    bool saveVpn3PauseSettings(const char *file, const KzgsPauseSettings &settings)
    {
        if (!file || !*file)
            return true;
        const std::filesystem::path destination(file);
        auto temporary = destination;
        temporary += "." + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp";
        std::ofstream out(temporary, std::ios::trunc);
        out << "master=" << settings.master << '\n' << "music=" << settings.music << '\n'
            << "voice=" << settings.voice << '\n' << "effects=" << settings.effects << '\n'
            << "window_mode=" << settings.windowMode << '\n'
            << "arcade_safe=" << settings.arcadeSafe << '\n'
            << "bloom=" << settings.bloom << '\n'
            << "sharpness=" << settings.sharpness << '\n'
            << "dump_all_hud=" << settings.dumpAllHud << '\n'
            << "dump_hud=" << settings.dumpHud << '\n'
            << "hd_ui=" << settings.hdUI << '\n'
            << "guide_focus=" << settings.guideFocus << '\n'
            << "crt=" << settings.crt << '\n' << "aa=" << settings.fxaa << '\n'
            << "af=" << settings.af << '\n' << "border=" << settings.border << '\n'
            << "show_fps=" << settings.showFps << '\n'
            << "vsync=" << settings.vsync << '\n'
            << "resolution=" << vpn3::resolutions[settings.resolution].id << '\n'
            << "sight=" << vpn3::sights[settings.sight] << '\n'
            << "p2_sight=" << vpn3::sights[settings.p2Sight] << '\n'
            << "sight_size=" << settings.sightSize[0] << '\n'
            << "p2_sight_size=" << settings.sightSize[1] << '\n'
            << "sight_thickness=" << settings.sightThickness[0] << '\n'
            << "p2_sight_thickness=" << settings.sightThickness[1] << '\n'
            << "sensitivity=" << settings.sensitivity[settings.secondCabinet] << '\n'
            << "pedal_hide=" << settings.pedalHide << '\n'
            << "cabinet_outputs=" << settings.cabinetOutputs << '\n'
            << "mouse_aim_offset_x=" << settings.mouseAimOffsetX << '\n'
            << "mouse_aim_offset_y=" << settings.mouseAimOffsetY << '\n'
            << "player_mode=" << settings.playerMode << '\n';
        const auto& pointer=settings.keyboardOnly?settings.extraBindings:settings.bindings;
        const auto& keyboard=settings.keyboardOnly?settings.bindings:settings.extraBindings;
        for(size_t i=0;i<pointer.size();++i){
            const char* name=vpn3::controlBindings[i].id;
            out << name << '=' << pointer[i] << '\n' << "keys_" << name << '=' << keyboard[i] << '\n';
        }
        for(size_t i=0;i<settings.p2Buttons.size();++i){
            const char* name=vpn3::padBindings[i].id;
            out << "p1_" << (name+3) << '=' << settings.p1Buttons[i] << '\n'
                << name << '=' << settings.p2Buttons[i] << '\n';
        }
        out.close();
        std::error_code error;
        if (out)
            std::filesystem::rename(temporary, destination, error);
        if (out && !error)
            return true;
        std::filesystem::remove(temporary, error);
        return false;
    }

    KzgsPauseInput vpn3PauseInput(bool opening, bool captureBinding, bool cancel, uint32_t rawPresses,
                                 const std::array<vpn3::CabinetPad, 2> &pads)
    {
        KzgsPauseInput input;
        input.opening = opening;
        input.cancel = cancel;
        if (!IsWindowFocused())
            return input;
        if (captureBinding)
        {
            input.binding = GetKeyPressed();
            if (input.binding == 0)
                for (int button = MOUSE_BUTTON_LEFT; button <= 4; ++button)
                    if (IsMouseButtonPressed(button) || (rawPresses & (1u << button)))
                    {
                        input.binding = -1 - button;
                        break;
                    }
            return input;
        }
        const Vector2 mouse = GetMousePosition();
        input.x = mouse.x * GetRenderWidth() / std::max(1, GetScreenWidth());
        input.y = mouse.y * GetRenderHeight() / std::max(1, GetScreenHeight());
        input.click = IsMouseButtonDown(MOUSE_BUTTON_LEFT);
        input.wheel = GetMouseWheelMove();
        input.keys = {IsKeyDown(KEY_TAB), IsKeyDown(KEY_LEFT), IsKeyDown(KEY_RIGHT),
                      IsKeyDown(KEY_UP), IsKeyDown(KEY_DOWN), IsKeyDown(KEY_ENTER),
                      IsKeyDown(KEY_SPACE), IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT)};
        const auto down = [&](int button) { return pads[0].down(button) || pads[1].down(button); };
        input.gamepad = pads[0].index >= 0 || pads[1].index >= 0;
        input.pad = {down(GAMEPAD_BUTTON_LEFT_FACE_LEFT), down(GAMEPAD_BUTTON_LEFT_FACE_RIGHT),
                     down(GAMEPAD_BUTTON_LEFT_FACE_UP), down(GAMEPAD_BUTTON_LEFT_FACE_DOWN),
                     down(GAMEPAD_BUTTON_RIGHT_FACE_DOWN), down(GAMEPAD_BUTTON_RIGHT_FACE_RIGHT),
                     down(GAMEPAD_BUTTON_LEFT_TRIGGER_1), down(GAMEPAD_BUTTON_RIGHT_TRIGGER_1)};
        return input;
    }
#endif
}

static bool vpn3RouteProbe()
{
    static const bool enabled = std::getenv("VPN3_HIDDEN_PROBE") && std::getenv("VPN3_TEST_ROUTE");
    return enabled;
}

static int vpn3PracticeChapter()
{
    static const int chapter = [] {
        const char* value = std::getenv("VPN3_PRACTICE_CHAPTER");
        return std::getenv("VPN3_PLAY") && value && value[0] >= '1' && value[0] <= '6' && value[1] == '\0'
                   ? value[0] - '0' : 0;
    }();
    return chapter;
}

static std::string_view vpn3PracticeEntry()
{
    static const std::string_view entry = []() -> std::string_view {
        if (vpn3PracticeChapter())
            if (const char* value = std::getenv("VPN3_PRACTICE_ENTRY"))
                return value;
        return {};
    }();
    return entry;
}

static std::atomic<bool> s_vpn3PracticeStart{false};
static constexpr int VPN3_PRACTICE_RETRY_STATUS = 42;

static const vpn3::BossCheckpoint *vpn3BossPracticeCheckpoint()
{
    static const vpn3::BossCheckpoint *const checkpoint = []() -> const vpn3::BossCheckpoint * {
        if (vpn3PracticeEntry() != "boss")
            return nullptr;
#ifdef VPN3_LOCAL_BOSS_RECIPES
        return vpn3::localBossCheckpoint(vpn3PracticeChapter());
#else
        return &vpn3::bossCheckpoints[vpn3PracticeChapter() - 1];
#endif
    }();
    return checkpoint;
}

static bool readVpn3RouteVector(const uint8_t *rdram, uint32_t address, std::array<float, 3> &value)
{
    if (address < 0x200000u || address > PS2_RAM_SIZE - sizeof(value))
        return false;
    std::memcpy(value.data(), rdram + address, sizeof(value));
    return std::all_of(value.begin(), value.end(), [](float coordinate) { return std::isfinite(coordinate); });
}

static vpn3::Point vpn3RouteTarget(const uint8_t *rdram, uint64_t shot)
{
    constexpr uint32_t enemyList = 0x809000u;
    constexpr uint32_t weakList = 0x810400u;
    constexpr vpn3::Point reload{-16.0, 240.0};
    if (shot % 8u == 7u)
        return reload;

    float focal = 0.0f;
    std::memcpy(&focal, rdram + 0x2076C0u, sizeof(focal));
    const double horizontalScale = vpn3::arcadeAspect / vpn3::selectedAspect();
    std::array<vpn3::Point, 160> targets;
    size_t count = 0;
    const auto project = [&](const std::array<float, 3> &position, float offsetY) {
        if (position[2] >= -0.5f)
            return;
        const double scale = -focal / position[2];
        const double x = 320.0 + position[0] * scale * horizontalScale;
        const double y = 240.0 - (position[1] + offsetY) * scale * (480.0 / 448.0);
        if (x >= 9.0 && x <= 631.0 && y >= 9.0 && y <= 471.0)
            targets[count++] = {x, y};
    };

    // Both lists are produced by the native collision tasks. The weak point is
    // already projected onto the view plane. The enemy origin is camera-local.
    const uint32_t weakCount = std::min(readVpn3Word(rdram, 0x2077F8u), 32u);
    for (uint32_t slot = 0; slot < weakCount; ++slot)
    {
        const uint32_t weak = readVpn3Word(rdram, weakList + slot * 8u + 4u) & PS2_RAM_MASK;
        std::array<float, 3> position;
        if (readVpn3RouteVector(rdram, weak + 0x158u, position))
            project(position, 0.0f);
    }
    const size_t weakTargets = count;
    const uint32_t actorCount = std::min(readVpn3Word(rdram, 0x2077E4u), 64u);
    for (uint32_t slot = 0; slot < actorCount; ++slot)
    {
        const uint32_t entry = enemyList + slot * 20u;
        const uint32_t actor = readVpn3Word(rdram, entry) & PS2_RAM_MASK;
        const uint32_t flags = readVpn3Word(rdram, entry + 4u);
        if ((flags & 0x80u) == 0u || actor < 0x200000u)
            continue;
        const uint32_t model = readVpn3Word(rdram, actor + 4u) & PS2_RAM_MASK;
        std::array<float, 3> position;
        if (readVpn3RouteVector(rdram, model + 0x30u, position))
        {
            project(position, 0.0f);
            project(position, 4.0f);
        }
    }

    if (weakTargets != 0u && shot % 4u != 0u)
        return targets[(shot - shot / 4u) % weakTargets];
    if (count > weakTargets && shot % 13u != 0u)
        return targets[weakTargets + (shot - shot / 8u) % (count - weakTargets)];
    if (weakTargets != 0u)
        return targets[shot % weakTargets];

    // The fallback covers the entire image, including scenery-based targets
    // and objects that don't register as an enemy until a later phase.
    const uint64_t cell = (shot - shot / 8u) * 29u % 77u;
    return {20.0 + static_cast<double>(cell % 11u) * 60.0,
            27.0 + static_cast<double>(cell / 11u) * 71.0};
}

static void reportVpn3AllocationFailure(const uint8_t *rdram, const R5900Context *ctx, uint64_t frame)
{
    constexpr uint32_t heap = 0x441820u;
    const uint32_t gp = getRegU32(ctx, 28);
    const uint32_t end = readVpn3Word(rdram, gp - 0x7C50u);
    const uint32_t request = readVpn3Word(rdram, gp - 0x7440u);
    const uint32_t stage = readVpn3Word(rdram, gp - 0x7334u) & 0xFFu;
    uint32_t freeBytes = 0u;
    uint32_t largest = 0u;
    uint32_t count = 0u;
    uint32_t next = readVpn3Word(rdram, heap + 8u);
    for (; next != 0u && count < 0x10000u; ++count)
    {
        const uint32_t block = heap + 4u * next;
        if (block > PS2_RAM_SIZE - 12u)
            break;
        const int32_t length = static_cast<int32_t>(readVpn3Word(rdram, block));
        if (length >= 0 || static_cast<uint64_t>(-static_cast<int64_t>(length)) * 4u > PS2_RAM_SIZE - block)
            break;
        const uint32_t bytes = static_cast<uint32_t>(-length) * 4u;
        freeBytes += bytes;
        largest = std::max(largest, bytes);
        const uint32_t following = readVpn3Word(rdram, block + 8u);
        if (following == next)
            break;
        next = following;
    }
    const uint32_t sp = getRegU32(ctx, 29);
    std::fprintf(stderr,
                 "[VPN3 heap] allocation failed frame=%llu stage=%u request=0x%x available=0x%x largest=0x%x "
                 "blocks=%u end=0x%x next=0x%x caller=0x%x sp=0x%x\n",
                 static_cast<unsigned long long>(frame), stage + 1u, request, freeBytes,
                 largest, count, end, next, readVpn3Word(rdram, sp), sp);
    if (std::getenv("VPN3_TRACE_HEAP"))
    {
        for (uint32_t i = 0u; i < 0x200u; i += 4u)
        {
            const uint32_t word = readVpn3Word(rdram, sp + i);
            if ((word >= 0x140000u && word < 0x1C7380u) || (word >= 0x746800u && word < 0x82F800u))
                std::fprintf(stderr, "[VPN3 heap] stack+0x%x=%08x\n", i, word);
        }
    }
}

#ifdef PS2X_HAVE_KZGS
static bool captureVpn3Frame(const std::filesystem::path &path, int outputWidth = 0, int outputHeight = 0,
                             bool directReadback = false)
{
    uint32_t width = 0u;
    uint32_t height = 0u;
    std::vector<uint8_t> pixels;
    const bool captured = directReadback
        ? ps2x::hardware_gs::readFrame(pixels, width, height)
        : ps2x::hardware_gs::readFrame(pixels, width, height, outputWidth, outputHeight);
    if (!captured)
        return false;

    // The hidden campaign pilot only needs a small image for target matching. Read the current
    // presentation buffer directly, then downsample in CPU memory. GSSaveSnapshotToMemory can
    // recycle GS render targets, which risks changing later frames and stalls the live renderer.
    if (directReadback && outputWidth > 0 && outputHeight > 0 &&
        (width != static_cast<uint32_t>(outputWidth) || height != static_cast<uint32_t>(outputHeight)))
    {
        std::vector<uint8_t> resized(static_cast<size_t>(outputWidth) * outputHeight * 4u);
        for (int y = 0; y < outputHeight; ++y)
        {
            const uint32_t sourceY = std::min(height - 1u,
                static_cast<uint32_t>(static_cast<uint64_t>(y) * height / static_cast<uint32_t>(outputHeight)));
            for (int x = 0; x < outputWidth; ++x)
            {
                const uint32_t sourceX = std::min(width - 1u,
                    static_cast<uint32_t>(static_cast<uint64_t>(x) * width / static_cast<uint32_t>(outputWidth)));
                const size_t source = (static_cast<size_t>(sourceY) * width + sourceX) * 4u;
                const size_t destination = (static_cast<size_t>(y) * outputWidth + x) * 4u;
                std::memcpy(resized.data() + destination, pixels.data() + source, 4u);
            }
        }
        pixels.swap(resized);
        width = static_cast<uint32_t>(outputWidth);
        height = static_cast<uint32_t>(outputHeight);
    }

    const Image image{pixels.data(), static_cast<int>(width), static_cast<int>(height),
                      1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
    if (!ExportImage(image, path.string().c_str()))
        return false;
    std::fprintf(stderr, "[VPN3 resolution] %s %ux%u\n", path.filename().string().c_str(), width, height);
    return true;
}
#endif

static constexpr uint16_t VPN3_TRIGGER = 0x0001u;
static constexpr uint16_t VPN3_SENSOR = 0x0200u;
static constexpr uint16_t VPN3_START = 0x8000u;
static thread_local uint64_t s_vpn3SmokeShotStart = 0u;
static std::mutex s_vpn3CalibrationMutex;
static std::array<vpn3::GunCalibration, 2> s_vpn3Calibration{};
static std::array<bool, 2> s_vpn3CalibrationReady{};

static ps2x::iop::ArcadeGun vpn3Gun(vpn3::Aim aim, bool fire, bool start)
{
    const auto buttons = static_cast<uint16_t>((aim.on_screen ? VPN3_SENSOR : 0u) |
                                               (start ? VPN3_START : 0u) | (fire ? VPN3_TRIGGER : 0u));
    return {buttons, aim.on_screen ? aim.camera_x : uint16_t{0xFFFF}, aim.on_screen ? aim.camera_y : uint16_t{0xFFFF}};
}

static std::atomic<uint64_t> tc4LatestGun{0};
static bool tc4LowLatency() {
    static const bool enabled=vpn3::setting("TC4_LOW_LATENCY",0,0,1)!=0;
    return enabled;
}
static void tc4PublishGun(const ps2x::iop::ArcadeGun& gun) {
    if(tc4LowLatency())
        tc4LatestGun.store((1ull<<63)|(uint64_t(gun.buttons)<<32)|(uint64_t(gun.x)<<16)|gun.y);
}
static void tc4SampleGun(const uint8_t* ram) {
    static tc4::LateGun gun;
    if(tc4LowLatency())gun.sample(const_cast<unsigned char*>(ram),tc4LatestGun.load(),tc4Playing.load());
}

static ps2x::iop::ArcadeGun tc4Gun(const vpn3::Aim &aim, bool fire, bool start, bool pedal)
{
    constexpr auto trigger = 0x0008u;
    constexpr auto offscreen = 0x0004u;
    constexpr auto startButton = 0x0080u;
    constexpr auto footPedal = 0x8000u;
    const auto switches = static_cast<uint16_t>((fire ? trigger : 0u) |
        (aim.on_screen ? 0u : offscreen) | (start ? startButton : 0u) | (pedal ? footPedal : 0u));
    if(aim.on_screen && tc4wide::menu()){
        const double x=tc4wide::menuX(aim.normalized.x);
        return {switches,tc4wide::wideX(x),tc4wide::wideY(aim.normalized.y)};
    }
    if(aim.on_screen && tc4wide::active.load(std::memory_order_relaxed))
        return {switches,tc4wide::wideX(aim.normalized.x),tc4wide::wideY(aim.normalized.y)};
    const auto x = static_cast<uint16_t>((1.0 - std::clamp(aim.normalized.x, 0.0, 1.0)) * 65535.0);
    const auto y = static_cast<uint16_t>(std::clamp(aim.normalized.y, 0.0, 1.0) * 65535.0);
    return {switches, x, y};
}

#ifdef PS2X_HAVE_KZVU
namespace
{
    struct CompiledVu
    {
        explicit CompiledVu(PS2Memory &memory)
        {
            const std::lock_guard lock(lifetimeMutex);
            if (users != 0u)
            {
                ++users;
                active = true;
                return;
            }
            KzvuConfig config;
            config.iBitHack = false;
            config.useJit = std::getenv("TC4_TEST_VU_INTERPRETER") == nullptr;
            if (const char *clamp = std::getenv("TC4_TEST_VU_CLAMP"))
                config.clampMode = std::clamp(std::atoi(clamp), 0, 3);
            config.xgkickHack = std::getenv("PS2X_VU1_XGKICK_TIMING") != nullptr;
            config.xgkick = [](void *user, const uint8_t *packet, uint32_t size, uint32_t)
            {
                static_cast<PS2Memory *>(user)->submitGifPacket(GifPathId::Path1, packet, size);
            };
            config.xgkickUser = &memory;
            std::string error;
            active = kzvuInit(config, &error);
            if (active)
            {
                ++users;
                std::fprintf(stderr, "[VU1] microVU enabled (XGKICK timing %s)\n", config.xgkickHack ? "on" : "off");
            }
            else
                std::fprintf(stderr, "[VU1] microVU initialization failed: %s\n", error.c_str());
        }

        ~CompiledVu()
        {
            const std::lock_guard lock(lifetimeMutex);
            if (vu0Memory)
            {
                std::memcpy(savedVu0Data, kzvu0DataMem(), kKzvu0DataSize);
                vu0Memory->m_vu0Data = savedVu0Data;
            }
            if (sharedMemory)
            {
                std::memcpy(savedData, kzvuDataMem(), kKzvuDataSize);
                sharedMemory->m_vu1Data = savedData;
                std::memcpy(savedCode, kzvuCodeMem(), kKzvuCodeSize);
                sharedMemory->m_vu1Code = savedCode;
            }
            // VU0 on the EE thread and VU1 on the worker share the native
            // code cache. One thread can exit while the other drains work.
            if (active && --users == 0u)
                kzvuShutdown();
        }

        void shareData(PS2Memory &memory)
        {
            if (sharedMemory != nullptr)
                return;
            sharedMemory = &memory;
            savedData = memory.getVU1Data();
            savedCode = memory.getVU1Code();
            std::memcpy(kzvuDataMem(), savedData, kKzvuDataSize);
            kzvuWriteMicro(0u, savedCode, kKzvuCodeSize);
            memory.m_vu1Data = kzvuDataMem();
            memory.m_vu1Code = kzvuCodeMem();
            codeGeneration = memory.getVU1CodeGeneration();
        }

        bool active = false;
        bool discardContinuation = false;
        uint64_t codeGeneration = UINT64_MAX;
        PS2Memory *sharedMemory = nullptr;
        uint8_t *savedData = nullptr;
        uint8_t *savedCode = nullptr;
        PS2Memory *vu0Memory = nullptr;
        uint8_t *savedVu0Data = nullptr;
        uint64_t vu0CodeGeneration = UINT64_MAX;

        inline static std::mutex lifetimeMutex;
        inline static unsigned users = 0u;
    };

    CompiledVu &compiledVu(PS2Memory &memory)
    {
        thread_local CompiledVu backend(memory);
        return backend;
    }

    bool runCompiledVu1(PS2Memory &memory, uint32_t fbrst, uint32_t &vpuStat, uint32_t pc,
                        uint32_t top, uint32_t itop)
    {
        static const bool enabled = std::getenv("PS2X_VU1_KZVU") != nullptr;
        if (!enabled)
            return false;
        // The JIT and its callback belong to the EE thread that runs VIF1.
        auto &backend = compiledVu(memory);
        if (!backend.active)
            return false;
        if (backend.discardContinuation)
        {
            if (pc == UINT32_MAX)
                return true;
            backend.discardContinuation = false;
        }

        static_assert(PS2_VU1_CODE_SIZE == kKzvuCodeSize && PS2_VU1_DATA_SIZE == kKzvuDataSize);
        static const bool shareWorkerData = std::getenv("PS2X_VIF1_SHARE_VU_RAM") != nullptr;
        static const bool shareTc4Vu1 = std::getenv("TC4_TEST_SHARE_VU1") != nullptr;
        if ((shareWorkerData && ps2Vif1OnWorkerThread()) || (shareTc4Vu1 && !ps2Vif1Active()))
            backend.shareData(memory);
        const uint64_t generation = memory.getVU1CodeGeneration();
        if (backend.codeGeneration != generation)
        {
            if (backend.sharedMemory)
                kzvuMicroWritten(0u, PS2_VU1_CODE_SIZE);
            else
                kzvuWriteMicro(0u, memory.getVU1Code(), PS2_VU1_CODE_SIZE);
            backend.codeGeneration = generation;
        }
        if (!backend.sharedMemory)
            std::memcpy(kzvuDataMem(), memory.getVU1Data(), PS2_VU1_DATA_SIZE);
        kzvuSetTop(top, itop);
        kzvuSetFBRST(fbrst);
        static const bool traceExecution = std::getenv("TC4_TEST_VU_EXECUTION") != nullptr;
        const uint64_t frame = memory.gs().vsyncTick.load(std::memory_order_relaxed);
        const uint32_t previousTpc = traceExecution ? kzvuGetVI(26) * 8u : 0u;
        const uint64_t previousKicks = traceExecution ? kzvuXgkickCount() : 0u;
        const uint32_t cycles = kzvuExecute(pc, 65536u); // UINT32_MAX starts at the retained TPC.
        if (traceExecution && frame >= 3776)
        {
            static thread_local unsigned firstCalls = 0;
            static thread_local unsigned longCalls = 0;
            const uint64_t kicks = kzvuXgkickCount() - previousKicks;
            if (firstCalls++ < 36u || ((cycles >= 65536u || kicks > 8u) && longCalls++ < 36u))
                std::fprintf(stderr, "[TC4 VU] frame=%llu requested=%08x tpc=%04x->%04x TOP=%03x ITOP=%03x cycles=%u kicks=%llu running=%i VI1=%04x VI2=%04x VI3=%04x VI4=%04x\n",
                             static_cast<unsigned long long>(frame), pc, previousTpc, kzvuGetVI(26) * 8u,
                             top, itop, cycles, static_cast<unsigned long long>(kicks), kzvuRunning(),
                             kzvuGetVI(1), kzvuGetVI(2), kzvuGetVI(3), kzvuGetVI(4));
        }
        static const bool vpn3Arcade = std::getenv("VPN3_PLAY") && !std::getenv("TC4_SUPER_SYSTEM256");
        if (vpn3Arcade && kzvuRunning())
        {
            // Damage from a timed-out program must stop before VIF reuses its memory.
            kzvuAbort();
            backend.discardContinuation = true;
            static thread_local unsigned reports = 0;
            if (reports < 12)
            {
                ++reports;
                std::fprintf(stderr, "[VU1] discarded an over-budget program at %08x (TOP=%03x ITOP=%03x)\n",
                             pc, top, itop);
            }
        }
        if (!backend.sharedMemory)
            std::memcpy(memory.getVU1Data(), kzvuDataMem(), PS2_VU1_DATA_SIZE);
        vpuStat = (vpuStat & ~0x0600u) | (kzvuVpuStat() & 0x0600u);
        return true;
    }
}
#endif

bool ps2Vif1RunCompiled(PS2Memory &memory, uint32_t fbrst, uint32_t &vpuStat, uint32_t pc,
                        uint32_t top, uint32_t itop)
{
#ifdef PS2X_HAVE_KZVU
    return runCompiledVu1(memory, fbrst, vpuStat, pc, top, itop);
#else
    return false;
#endif
}

static void updateVpn3Calibration(const uint8_t *rdram)
{
    // The guest stores a separate nine-point grid in each GunMgrClass record.
    for (size_t seat = 0; seat < s_vpn3Calibration.size(); ++seat)
    {
        float coordinates[18];
        std::memcpy(coordinates, rdram + 0x425DE0u + seat * 0x60u, sizeof(coordinates));
        if (!std::all_of(std::begin(coordinates), std::end(coordinates), [](float value)
                         { return value >= 1.0f && value <= 65534.0f; }))
            continue;
        if (coordinates[12] - coordinates[16] < 256.0f || coordinates[11] - coordinates[15] < 256.0f)
            continue;
        std::lock_guard lock(s_vpn3CalibrationMutex);
        for (size_t i = 0; i < s_vpn3Calibration[seat].size(); ++i)
            s_vpn3Calibration[seat][i] = {coordinates[2u * i], coordinates[2u * i + 1u]};
        s_vpn3CalibrationReady[seat] = true;
    }
}

static vpn3::Aim applyVpn3Calibration(vpn3::Aim aim, size_t seat = 0)
{
    std::lock_guard lock(s_vpn3CalibrationMutex);
    return s_vpn3CalibrationReady[seat] ? vpn3::apply_calibration(aim, s_vpn3Calibration[seat]) : aim;
}
#if defined(PLATFORM_VITA)
static constexpr int HOST_WINDOW_WIDTH = 960;
static constexpr int HOST_WINDOW_HEIGHT = 544;
#else
static constexpr int HOST_WINDOW_WIDTH = FB_WIDTH;
static constexpr int HOST_WINDOW_HEIGHT = DEFAULT_DISPLAY_HEIGHT;
#endif
struct ElfHeader
{
    uint32_t magic;
    uint8_t elf_class;
    uint8_t endianness;
    uint8_t version;
    uint8_t os_abi;
    uint8_t abi_version;
    uint8_t padding[7];
    uint16_t type;
    uint16_t machine;
    uint32_t version2;
    uint32_t entry;
    uint32_t phoff;
    uint32_t shoff;
    uint32_t flags;
    uint16_t ehsize;
    uint16_t phentsize;
    uint16_t phnum;
    uint16_t shentsize;
    uint16_t shnum;
    uint16_t shstrndx;
};

struct ProgramHeader
{
    uint32_t type;
    uint32_t offset;
    uint32_t vaddr;
    uint32_t paddr;
    uint32_t filesz;
    uint32_t memsz;
    uint32_t flags;
    uint32_t align;
};

namespace
{
    constexpr uint32_t kGuestHeapDefaultBase = 0x00100000u;
    constexpr uint32_t kGuestHeapDefaultAlignment = 16u;
    constexpr uint32_t kGuestHeapSafetyPad = 0x1000u;
    constexpr uint32_t kGuestHeapHardLimit = PS2_RAM_SIZE - 0x00100000u;

    constexpr uint32_t COP0_CAUSE_EXCCODE_MASK = 0x0000007Cu;
    constexpr uint32_t COP0_CAUSE_BD = 0x80000000u;
    constexpr uint32_t COP0_STATUS_EXL = 0x00000002u;
    constexpr uint32_t COP0_STATUS_BEV = 0x00400000u;
    constexpr uint32_t EXCEPTION_VECTOR_GENERAL = 0x80000080u;
    constexpr uint32_t EXCEPTION_VECTOR_TLB_REFILL = 0x80000000u;
    constexpr uint32_t EXCEPTION_VECTOR_BOOT = 0xBFC00200u;

    struct DispatchHistory
    {
        std::array<uint32_t, 64> pcs{};
        uint32_t next = 0u;
        bool wrapped = false;
    };

    thread_local DispatchHistory g_dispatchHistory;

    bool computeFileCrc32(const std::string &path, uint32_t &crcOut)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            return false;
        }

        static const std::array<uint32_t, 256> table = []
        {
            std::array<uint32_t, 256> values{};
            for (uint32_t i = 0; i < values.size(); ++i)
            {
                uint32_t value = i;
                for (uint32_t bit = 0; bit < 8; ++bit)
                {
                    value = (value & 1u) ? (0xEDB88320u ^ (value >> 1u)) : (value >> 1u);
                }
                values[i] = value;
            }
            return values;
        }();

        uint32_t crc = 0xFFFFFFFFu;
        std::array<uint8_t, 16 * 1024> buffer{};
        while (file.good())
        {
            file.read(reinterpret_cast<char *>(buffer.data()), static_cast<std::streamsize>(buffer.size()));
            const std::streamsize count = file.gcount();
            for (std::streamsize i = 0; i < count; ++i)
            {
                crc = table[(crc ^ buffer[static_cast<size_t>(i)]) & 0xFFu] ^ (crc >> 8u);
            }
        }
        if (file.bad())
        {
            return false;
        }
        crcOut = ~crc;
        return true;
    }

    void pushDispatchPc(uint32_t pc)
    {
        DispatchHistory &h = g_dispatchHistory;
        h.pcs[h.next] = pc;
        h.next = (h.next + 1u) % static_cast<uint32_t>(h.pcs.size());
        if (h.next == 0u)
        {
            h.wrapped = true;
        }
    }

    std::string formatDispatchHistory()
    {
        const DispatchHistory &h = g_dispatchHistory;
        const uint32_t count = h.wrapped ? static_cast<uint32_t>(h.pcs.size()) : h.next;
        if (count == 0u)
        {
            return "(empty)";
        }

        std::ostringstream oss;
        bool first = true;
        for (uint32_t i = 0u; i < count; ++i)
        {
            const uint32_t idx = (h.next + h.pcs.size() - count + i) % static_cast<uint32_t>(h.pcs.size());
            if (!first)
            {
                oss << " -> ";
            }
            first = false;
            oss << "0x" << std::hex << h.pcs[idx];
        }
        return oss.str();
    }

    uint32_t selectExceptionVector(const R5900Context *ctx, bool tlbRefill)
    {
        if (ctx->cop0_status & COP0_STATUS_BEV)
        {
            return EXCEPTION_VECTOR_BOOT;
        }
        return tlbRefill ? EXCEPTION_VECTOR_TLB_REFILL : EXCEPTION_VECTOR_GENERAL;
    }

    void seedVu0IdleSuccess(R5900Context *ctx)
    {
        if (!ctx)
        {
            return;
        }

        ctx->vu0_clip_flags = 0;
        ctx->vu0_clip_flags2 = 0;
        ctx->vu0_mac_flags = 0;
        ctx->vu0_status = 0;
        ctx->vu0_q = 1.0f;
        ctx->vu0_r = _mm_castsi128_ps(_mm_set1_epi32(0x3F800000));
        ctx->vu0_vpu_stat = 0;
        ctx->vu0_vpu_stat2 = 0;
    }

    void copyVu0ContextToState(const R5900Context *ctx, VU1State &state)
    {
        std::memset(&state, 0, sizeof(state));

        for (uint32_t i = 0; i < 32u; ++i)
        {
            _mm_storeu_ps(state.vf[i], ctx->vu0_vf[i]);
        }
        for (uint32_t i = 0; i < 16u; ++i)
        {
            state.vi[i] = static_cast<int16_t>(ctx->vi[i]);
        }

        _mm_storeu_ps(state.acc, ctx->vu0_acc);
        state.q = ctx->vu0_q;
        state.p = ctx->vu0_p;
        state.i = ctx->vu0_i;
        alignas(16) uint32_t rWords[4]{};
        _mm_storeu_si128(reinterpret_cast<__m128i *>(rWords), _mm_castps_si128(ctx->vu0_r));
        state.r = 0x3F800000u | (rWords[0] & 0x007FFFFFu);
        state.pc = ctx->vu0_pc;
        state.mac = ctx->vu0_mac_flags;
        state.clip = ctx->vu0_clip_flags;
        state.status = ctx->vu0_status;
        state.itop = ctx->vu0_itop;
        state.dBitEnabled = (ctx->vu0_fbrst & (1u << 2)) != 0u;
        state.tBitEnabled = (ctx->vu0_fbrst & (1u << 3)) != 0u;

        state.vf[0][0] = 0.0f;
        state.vf[0][1] = 0.0f;
        state.vf[0][2] = 0.0f;
        state.vf[0][3] = 1.0f;
        state.vi[0] = 0;
    }

    void copyVu0StateToContext(const VU1State &state, R5900Context *ctx)
    {
        for (uint32_t i = 0; i < 32u; ++i)
        {
            ctx->vu0_vf[i] = _mm_loadu_ps(state.vf[i]);
        }
        for (uint32_t i = 0; i < 16u; ++i)
        {
            ctx->vi[i] = static_cast<uint16_t>(state.vi[i]);
        }

        ctx->vu0_acc = _mm_loadu_ps(state.acc);
        ctx->vu0_q = state.q;
        ctx->vu0_p = state.p;
        ctx->vu0_i = state.i;
        ctx->vu0_r = _mm_castsi128_ps(_mm_set1_epi32(static_cast<int32_t>(state.r)));
        ctx->vu0_mac_flags = state.mac;
        ctx->vu0_clip_flags = state.clip;
        ctx->vu0_clip_flags2 = state.clip;
        ctx->vu0_status = static_cast<uint16_t>(state.status);
        ctx->vu0_itop = state.itop;
        ctx->vu0_pc = state.pc;
        ctx->vu0_tpc = state.pc;
        ctx->vu0_vpu_stat = (ctx->vu0_vpu_stat & 0xFF00u) | (state.stoppedByD ? (1u << 1) : 0u) | (state.stoppedByT ? (1u << 2) : 0u);
        ctx->vu0_vpu_stat2 = 0;

        ctx->vu0_vf[0] = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);
        ctx->vi[0] = 0;
    }

    void raiseCop0Exception(R5900Context *ctx, uint32_t exceptionCode, bool tlbRefill = false)
    {
        if (ctx->in_delay_slot)
        {
            ctx->cop0_epc = ctx->branch_pc;
            ctx->cop0_cause = (ctx->cop0_cause & ~COP0_CAUSE_EXCCODE_MASK) |
                              ((exceptionCode << 2) & COP0_CAUSE_EXCCODE_MASK) |
                              COP0_CAUSE_BD;
        }
        else
        {
            ctx->cop0_epc = ctx->pc;
            ctx->cop0_cause = (ctx->cop0_cause & ~(COP0_CAUSE_EXCCODE_MASK | COP0_CAUSE_BD)) |
                              ((exceptionCode << 2) & COP0_CAUSE_EXCCODE_MASK);
        }

        ctx->cop0_status |= COP0_STATUS_EXL;
        ctx->pc = selectExceptionVector(ctx, tlbRefill);
        ctx->in_delay_slot = false;
    }

    std::filesystem::path normalizeAbsolutePath(const std::filesystem::path &path)
    {
        if (path.empty())
        {
            return {};
        }

#if defined(PLATFORM_VITA)
        const std::string generic = path.generic_string();
        const std::size_t colon = generic.find(':');
        if (colon != std::string::npos && colon != 0u)
        {
            const std::size_t slash = generic.find_first_of("/\\");
            if (slash == std::string::npos || colon < slash)
            {
                return path.lexically_normal();
            }
        }
#endif

        std::error_code ec;
        const std::filesystem::path absolute = std::filesystem::absolute(path, ec);
        if (ec)
        {
            return path.lexically_normal();
        }
        return absolute.lexically_normal();
    }

    PS2Runtime::IoPaths &runtimeIoPaths()
    {
        static PS2Runtime::IoPaths paths = []()
        {
            PS2Runtime::IoPaths defaults;
            std::error_code ec;
            const std::filesystem::path cwd = std::filesystem::current_path(ec);
            defaults.elfDirectory = ec ? std::filesystem::path(".") : cwd.lexically_normal();
            defaults.hostRoot = defaults.elfDirectory;
            defaults.cdRoot = defaults.elfDirectory;
            defaults.mcRoot = defaults.elfDirectory / "mc0";
            return defaults;
        }();

        return paths;
    }

    std::string readGuestPrintableString(const uint8_t *rdram, uint32_t addr, size_t maxLen)
    {
        std::string out;
        if (!rdram || maxLen == 0)
        {
            return out;
        }

        out.reserve(std::min<size_t>(maxLen, 64));
        for (size_t i = 0; i < maxLen; ++i)
        {
            const char ch = static_cast<char>(rdram[(addr + static_cast<uint32_t>(i)) & PS2_RAM_MASK]);
            if (ch == '\0')
            {
                break;
            }
            if (ch >= 0x20 && ch < 0x7F)
            {
                out.push_back(ch);
            }
            else
            {
                out.push_back('.');
            }
        }
        return out;
    }
}

static void UploadFrame(Texture2D &tex, PS2Runtime *rt, uint32_t &outWidth, uint32_t &outHeight,
                        bool captureProbe, bool gpuPresentation, bool skipHeadlessReadback)
{
    static uint64_t s_lastPresentationTick = std::numeric_limits<uint64_t>::max();
    static bool s_hasLatchedInitialFrame = false;
    static uint32_t s_lastDisplayFbp = std::numeric_limits<uint32_t>::max();
    static uint32_t s_lastSourceFbp = std::numeric_limits<uint32_t>::max();
    static bool s_lastPreferred = false;
    static uint32_t s_lastWidth = 0u;
    static uint32_t s_lastHeight = 0u;
    static bool s_hasUploadedFrame = false;
    static uint64_t s_captureGroup = std::numeric_limits<uint64_t>::max();
    static const uint64_t s_captureInterval = []
    {
        const char *interval = std::getenv("VPN3_CAPTURE_INTERVAL");
        return interval ? std::clamp(std::strtoull(interval, nullptr, 10), 1ull, 3600ull) : 120ull;
    }();
    static const bool s_captureMemoryOnly = std::getenv("VPN3_CAPTURE_MEMORY_ONLY") != nullptr;
    static std::vector<uint8_t> s_scratch;
    static std::vector<uint8_t> s_uploadBuffer(DEFAULT_FB_SIZE, 0u);

    const uint64_t currentTick = rt->memory().gs().vsyncTick.load(std::memory_order_acquire);
    // PS2X_PERF_LOG=1 prints guest vblanks/s against host frames/s every 5 s, so a
    // scripted run's log shows where the game drops below full speed. The same line counts
    // all-black frames latched for display (a black flash a player reports is one of these)
    // and the host audio ring's underruns and latency drops (audible as skips or crackle).
    static const bool s_perfLog = std::getenv("PS2X_PERF_LOG") != nullptr;
    static uint32_t s_blackFrames = 0u;
    static uint64_t s_lastBlackTick = 0u;
    static uint32_t s_lastBlackDisplayFbp = 0u;
    static uint32_t s_lastBlackSourceFbp = 0u;
    {
        if (s_perfLog)
        {
            static auto s_lastReport = std::chrono::steady_clock::now();
            static uint64_t s_lastTick = currentTick;
            static uint32_t s_hostFrames = 0u;
            static uint64_t s_lastUnderruns = 0u;
            static uint64_t s_lastAudioDrops = 0u;
            static uint64_t s_lastPushed = 0u;
            ++s_hostFrames;
            const auto now = std::chrono::steady_clock::now();
            const double elapsed = std::chrono::duration<double>(now - s_lastReport).count();
            if (elapsed >= 5.0)
            {
                const uint64_t underruns = spu2AudioUnderruns();
                const uint64_t audioDrops = spu2AudioLatencyDroppedFrames();
                const uint64_t pushed = spu2AudioPushedFrames();
                static uint64_t lastSwaps = 0u;
                const uint64_t swaps = ps2_stubs::completedGsSwaps();
                std::fprintf(stderr, "[perf-game] vsync=%llu swaps=%llu swap_fps=%.1f\n",
                             static_cast<unsigned long long>(currentTick),
                             static_cast<unsigned long long>(swaps),
                             static_cast<double>(swaps - lastSwaps) / elapsed);
                lastSwaps = swaps;
#ifdef PS2X_HAVE_KZGS
                static uint64_t lastGpuFrames = 0u;
                if (gpuPresentation)
                {
                    const uint64_t gpuFrames = ps2x::hardware_gs::completedFrames();
                    std::fprintf(stderr, "[perf-gpu] vsync=%llu completed=%llu gs_fps=%.1f\n",
                                 static_cast<unsigned long long>(currentTick),
                                 static_cast<unsigned long long>(gpuFrames),
                                 static_cast<double>(gpuFrames - lastGpuFrames) / elapsed);
                    lastGpuFrames = gpuFrames;
                }
#endif
                std::fprintf(stderr,
                             "[perf] vsync=%llu guest_vps=%.1f host_fps=%.1f black_frames=%u last_black(tick=%llu dispfbp=0x%x srcfbp=0x%x) audio_rate=%.0f audio_underruns=+%llu audio_dropped_frames=+%llu\n",
                             static_cast<unsigned long long>(currentTick),
                             static_cast<double>(currentTick - s_lastTick) / elapsed,
                             static_cast<double>(s_hostFrames) / elapsed,
                             s_blackFrames,
                             static_cast<unsigned long long>(s_lastBlackTick),
                             s_lastBlackDisplayFbp,
                             s_lastBlackSourceFbp,
                             static_cast<double>(pushed - s_lastPushed) / elapsed,
                             static_cast<unsigned long long>(underruns - s_lastUnderruns),
                             static_cast<unsigned long long>(audioDrops - s_lastAudioDrops));
                s_lastReport = now;
                s_lastTick = currentTick;
                s_hostFrames = 0u;
                s_blackFrames = 0u;
                s_lastUnderruns = underruns;
                s_lastAudioDrops = audioDrops;
                s_lastPushed = pushed;
            }
        }
    }
    // Hidden campaign runs that do not request captures have no consumer for a
    // CPU copy of the guest framebuffer. Keep the guest GS/GPU work running, but
    // avoid a full-frame readback and texture upload on every emulated vblank.
    if (skipHeadlessReadback)
        return;

    const uint64_t captureGroup = currentTick / s_captureInterval;
    if ((gpuPresentation && !captureProbe) || (captureProbe && captureGroup == s_captureGroup))
        return;
    const bool needsLatch = !s_hasLatchedInitialFrame || currentTick != s_lastPresentationTick;
    if (needsLatch)
    {
#ifdef PS2X_HAVE_KZGS
        if (!ps2x::hardware_gs::active())
#endif
        rt->gs().latchHostPresentationFrame();
        s_lastPresentationTick = currentTick;
        s_hasLatchedInitialFrame = true;
    }
    else if (s_hasUploadedFrame)
    {
        outWidth = (s_lastWidth != 0u) ? s_lastWidth : FB_WIDTH;
        outHeight = (s_lastHeight != 0u) ? s_lastHeight : DEFAULT_DISPLAY_HEIGHT;
        return;
    }

    s_scratch.clear();
    uint32_t width = 0u;
    uint32_t height = 0u;
    uint32_t displayFbp = 0u;
    uint32_t sourceFbp = 0u;
    bool usedPreferredDisplaySource = false;
    bool copiedFrame = false;
#ifdef PS2X_HAVE_KZGS
    if (ps2x::hardware_gs::active())
        copiedFrame = ps2x::hardware_gs::readFrame(s_scratch, width, height);
    else
#endif
    copiedFrame = rt->gs().copyLatchedHostPresentationFrame(s_scratch,
                                                   width,
                                                   height,
                                                   &displayFbp,
                                                   &sourceFbp,
                                                   &usedPreferredDisplaySource);
    if (!copiedFrame)
    {
        if (gpuPresentation)
            return;
        Image blank = GenImageColor(FB_WIDTH, FB_HEIGHT, MAGENTA);
        UpdateTexture(tex, blank.data);
        UnloadImage(blank);
        outWidth = FB_WIDTH;
        outHeight = DEFAULT_DISPLAY_HEIGHT;
        s_lastWidth = outWidth;
        s_lastHeight = outHeight;
        s_hasUploadedFrame = true;
        return;
    }

    if (s_perfLog && needsLatch && !s_scratch.empty() && width != 0u && height != 0u)
    {
        bool allBlack = true;
        const size_t rowBytes = static_cast<size_t>(width) * 4u;
        for (uint32_t y = 0; y < height && allBlack; ++y)
        {
            const uint8_t *row = s_scratch.data() + static_cast<size_t>(y) * rowBytes;
            if (static_cast<size_t>(y) * rowBytes + rowBytes > s_scratch.size())
                break;
            for (uint32_t x = 0; x < width; ++x)
            {
                if (row[x * 4u] != 0u || row[x * 4u + 1u] != 0u || row[x * 4u + 2u] != 0u)
                {
                    allBlack = false;
                    break;
                }
            }
        }
        if (allBlack)
        {
            ++s_blackFrames;
            s_lastBlackTick = currentTick;
            s_lastBlackDisplayFbp = displayFbp;
            s_lastBlackSourceFbp = sourceFbp;
        }
    }

    PS2_IF_AGRESSIVE_LOGS({
        static uint32_t s_uploadDebugCount = 0u;
        if (s_uploadDebugCount < 128u ||
            displayFbp != s_lastDisplayFbp ||
            sourceFbp != s_lastSourceFbp ||
            usedPreferredDisplaySource != s_lastPreferred ||
            width != s_lastWidth ||
            height != s_lastHeight)
        {
            std::cout << "[frame:upload] idx=" << s_uploadDebugCount
                      << " tick=" << currentTick
                      << " displayFbp=" << displayFbp
                      << " sourceFbp=" << sourceFbp
                      << " size=" << width << "x" << height
                      << " preferred=" << static_cast<uint32_t>(usedPreferredDisplaySource ? 1u : 0u)
                      << std::endl;
        }
        ++s_uploadDebugCount;
    });
    s_lastDisplayFbp = displayFbp;
    s_lastSourceFbp = sourceFbp;
    s_lastPreferred = usedPreferredDisplaySource;
    s_lastWidth = width;
    s_lastHeight = height;

    if (!gpuPresentation)
    {
        std::fill(s_uploadBuffer.begin(), s_uploadBuffer.end(), 0u);
        const uint32_t copyWidth = std::min<uint32_t>(width, FB_WIDTH);
        const uint32_t copyHeight = std::min<uint32_t>(height, FB_HEIGHT);
        const size_t srcRowBytes = static_cast<size_t>(width) * 4u;
        const size_t dstRowBytes = static_cast<size_t>(FB_WIDTH) * 4u;
        const size_t copyRowBytes = static_cast<size_t>(copyWidth) * 4u;
        for (uint32_t y = 0; y < copyHeight; ++y)
        {
            const size_t srcOffset = static_cast<size_t>(y) * srcRowBytes;
            const size_t dstOffset = static_cast<size_t>(y) * dstRowBytes;
            if (srcOffset + copyRowBytes > s_scratch.size() ||
                dstOffset + copyRowBytes > s_uploadBuffer.size())
            {
                break;
            }
            std::memcpy(s_uploadBuffer.data() + dstOffset, s_scratch.data() + srcOffset, copyRowBytes);
        }
        UpdateTexture(tex, s_uploadBuffer.data());
    }
    outWidth = width;
    outHeight = height;
    s_hasUploadedFrame = true;
    if (captureProbe && width != 0u && height != 0u && s_scratch.size() >= static_cast<size_t>(width) * height * 4u)
    {
        static std::vector<uint8_t> lastCaptured;
        if (captureGroup != s_captureGroup)
        {
            if (gpuPresentation)
                s_captureGroup = captureGroup;
            bool hasColor = false;
            const size_t frameBytes = static_cast<size_t>(width) * height * 4u;
            for (size_t offset = 0; offset < frameBytes && !hasColor; offset += 4u)
                hasColor = s_scratch[offset] || s_scratch[offset + 1u] || s_scratch[offset + 2u];
            const auto frameEnd = s_scratch.begin() + frameBytes;
            if (hasColor && !std::equal(s_scratch.begin(), frameEnd, lastCaptured.begin(), lastCaptured.end()))
            {
                s_captureGroup = captureGroup;
                lastCaptured.assign(s_scratch.begin(), frameEnd);
                Image guestFrame{s_scratch.data(), static_cast<int>(width), static_cast<int>(height),
                                 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
                if (!s_captureMemoryOnly)
                {
                    static const char *directory = std::getenv("VPN3_CAPTURE_DIR");
                    const auto name = std::filesystem::path(directory ? directory : ".") /
                                      ("vpn3-guest-" + std::to_string(captureGroup) + ".png");
                    ExportImage(guestFrame, name.string().c_str());
                }
            }
        }
    }
}

PS2Runtime::PS2Runtime()
{
    m_iopHost = std::make_unique<PS2IopHostAdapter>(*this);
    m_iopSubsystem = std::make_unique<ps2x::iop::IopSubsystem>(*m_iopHost);
    if (const char *enabled = std::getenv("PS2X_IOP_THREAD"); enabled && enabled[0] == '1')
    {
        m_iopHost->setPostSifCommands(true);
        m_iopSubsystem->enableThread(true);
    }

    m_eeScheduler = std::make_unique<EeScheduler>(*this);

    // Assign rather than memset: R5900Context's constructor zeroes itself and
    // then applies the COP0 reset values, which a memset here would discard.
    m_cpuContext = R5900Context{};

    // R0 is always zero in MIPS
    m_cpuContext.r[0] = _mm_set1_epi32(0);
    m_cpuContext.vu0_vf[0] = _mm_set_ps(1.0f, 0.0f, 0.0f, 0.0f);
    m_cpuContext.vu0_q = 1.0f;
    m_cpuContext.vu0_r = _mm_castsi128_ps(_mm_set1_epi32(0x3F800000));

    // Stack pointer (SP) and global pointer (GP) will be set by the loaded ELF

    m_loadedModules.clear();
    m_guestHeapBlocks.clear();
    m_guestHeapBase = kGuestHeapDefaultBase;
    m_guestHeapEnd = kGuestHeapDefaultBase;
    m_guestHeapLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
    m_guestHeapSuggestedBase = kGuestHeapDefaultBase;
    m_guestHeapConfigured = false;
    m_asyncCallbackStackFloor = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
    m_asyncCallbackStackTop = PS2_RAM_SIZE;
}

void PS2Runtime::setDebugUiCallbacks(DebugUiCallback initCallback,
                                     DebugUiCallback drawCallback,
                                     DebugUiCallback shutdownCallback,
                                     void *userData)
{
    if (m_debugUiInitialized && m_debugUiShutdownCallback)
    {
        m_debugUiShutdownCallback(*this, m_debugUiUserData);
        m_debugUiInitialized = false;
    }

    m_debugUiInitCallback = initCallback;
    m_debugUiDrawCallback = drawCallback;
    m_debugUiShutdownCallback = shutdownCallback;
    m_debugUiUserData = userData;
}

PS2Runtime::~PS2Runtime()
{
    try
    {
        requestStop();
        m_iopSubsystem.reset();
        m_iopHost.reset();
#if defined(PLATFORM_VITA)
        m_audioBackend.stopAll();
        m_audioBackend.setAudioReady(false);
#else
        if (IsAudioDeviceReady())
        {
            CloseAudioDevice();
            m_audioBackend.setAudioReady(false);
        }
#endif
        if (m_debugUiInitialized && m_debugUiShutdownCallback)
        {
            m_debugUiShutdownCallback(*this, m_debugUiUserData);
            m_debugUiInitialized = false;
        }

        if (IsWindowReady())
        {
            CloseWindow();
        }

        m_loadedModules.clear();
    }
    catch (const std::exception &e)
    {
        std::cerr << "[~PS2Runtime] cleanup exception: " << e.what() << std::endl;
    }
    catch (...)
    {
        std::cerr << "[~PS2Runtime] cleanup exception: unknown" << std::endl;
    }
}

ps2x::iop::ModuleLoadResult PS2Runtime::loadIopModule(std::string_view path, const void *arguments, uint32_t argumentSize)
{
    auto scope = m_iopHost->enterCall(nullptr, m_memory.getRDRAM());
    return m_iopSubsystem->loadModule(path, arguments, argumentSize);
}

ps2x::iop::ModuleLoadResult PS2Runtime::loadIopModuleBuffer(uint32_t guestAddress, const void *arguments, uint32_t argumentSize)
{
    auto scope = m_iopHost->enterCall(nullptr, m_memory.getRDRAM());
    return m_iopSubsystem->loadModuleBuffer(guestAddress, arguments, argumentSize);
}

bool PS2Runtime::stopIopModule(int32_t moduleId, int32_t *result)
{
    auto scope = m_iopHost->enterCall(nullptr, m_memory.getRDRAM());
    return m_iopSubsystem->stopModule(moduleId, result);
}

ps2x::iop::RpcAbi PS2Runtime::selectIopRpcAbi(const ps2x::iop::RpcAbiRequest &request) const
{
    return m_iopSubsystem->selectRpcAbi(request);
}

int32_t PS2Runtime::findIopModuleByAddress(uint32_t iopAddress) const noexcept
{
    return m_iopSubsystem->findModuleByAddress(iopAddress);
}

bool PS2Runtime::canBindIopRpc(uint32_t sid) const noexcept
{
    return m_iopSubsystem->canBindRpc(sid);
}

ps2x::iop::RpcResult PS2Runtime::handleIopRpc(uint8_t *rdram, R5900Context *ctx, ps2x::iop::RpcRequest request)
{
    auto scope = m_iopHost->enterCall(ctx, rdram);
    request.callToken = scope.token();
    return m_iopSubsystem->handleRpc(request);
}

void PS2Runtime::notifyIopSifTransfer(uint8_t *rdram, const ps2x::iop::SifTransfer &transfer)
{
    auto scope = m_iopHost->enterCall(nullptr, rdram);
    m_iopSubsystem->onSifTransfer(transfer);
}

void PS2Runtime::advanceIopEeCycles(uint64_t eeCycles) noexcept
{
    if (m_iopSubsystem->threadEnabled())
    {
        m_iopSubsystem->publishEeCycles(eeCycles);
        return;
    }
    m_iopSubsystem->runEeCycles(eeCycles);
}

void PS2Runtime::resetIop()
{
    m_iopSubsystem->reset();
}

ps2x::iop::DebugSnapshot PS2Runtime::iopDebugSnapshot() const
{
    return m_iopSubsystem->debugSnapshot();
}

uint32_t PS2Runtime::allocateIopMemory(uint32_t size, uint32_t alignment)
{
    return m_iopSubsystem ? m_iopSubsystem->allocateMemory(size, alignment) : 0u;
}

bool PS2Runtime::freeIopMemory(uint32_t address)
{
    return m_iopSubsystem && m_iopSubsystem->freeMemory(address);
}

bool PS2Runtime::readIopMemory(uint32_t address, void *destination, size_t size) const
{
    return m_iopSubsystem && m_iopSubsystem->readMemory(address, destination, size);
}

bool PS2Runtime::writeIopMemory(uint32_t address, const void *source, size_t size)
{
    return m_iopSubsystem && m_iopSubsystem->writeMemory(address, source, size);
}

bool PS2Runtime::zeroIopMemory(uint32_t address, size_t size)
{
    return m_iopSubsystem && m_iopSubsystem->zeroMemory(address, size);
}

bool PS2Runtime::isIopMemoryRange(uint32_t address, size_t size) const
{
    return m_iopSubsystem && m_iopSubsystem->isMemoryRange(address, size);
}

bool PS2Runtime::syncCoreSubsystems()
{
    uint8_t *const rdram = m_memory.getRDRAM();
    uint8_t *const gsVram = m_memory.getGSVRAM();
    if (!rdram || !gsVram)
    {
        return false;
    }

    if (m_boundRdram == rdram && m_boundGSVram == gsVram)
    {
        return true;
    }

    m_gs.init(gsVram, static_cast<uint32_t>(PS2_GS_VRAM_SIZE), &m_memory.gs());
    m_gifArbiter.setProcessPacketFn([this](const uint8_t *data, uint32_t size)
                                    { m_gs.processGIFPacket(data, size); });
    m_memory.setGifArbiter(&m_gifArbiter);
    m_memory.setVu1MscalCallback([this](uint32_t startPC, uint32_t top, uint32_t itop)
                                 {
                                     R5900Context *cpuContext = m_eeScheduler ? m_eeScheduler->currentContext() : nullptr;
                                     if (!cpuContext)
                                     {
                                         cpuContext = &m_cpuContext;
                                     }
#ifdef PS2X_HAVE_KZVU
                                     if (runCompiledVu1(m_memory, cpuContext->vu0_fbrst, cpuContext->vu0_vpu_stat, startPC, top, itop))
                                         return;
#endif
                                     m_vu1.state().dBitEnabled =
                                         (cpuContext->vu0_fbrst & (1u << 10)) != 0u;
                                     m_vu1.state().tBitEnabled =
                                         (cpuContext->vu0_fbrst & (1u << 11)) != 0u;
                                     m_vu1.execute(m_memory.getVU1Code(), PS2_VU1_CODE_SIZE,
                                                   m_memory.getVU1Data(), PS2_VU1_DATA_SIZE,
                                                   m_gs, &m_memory, startPC, top, itop, 65536);
                                     cpuContext->vu0_vpu_stat =
                                         (cpuContext->vu0_vpu_stat & ~0x0600u) |
                                         (m_vu1.state().stoppedByD ? 0x0200u : 0u) |
                                         (m_vu1.state().stoppedByT ? 0x0400u : 0u); });
    m_memory.setVu1MscntCallback([this](uint32_t top, uint32_t itop)
                                 {
                                     R5900Context *cpuContext = m_eeScheduler ? m_eeScheduler->currentContext() : nullptr;
                                     if (!cpuContext)
                                     {
                                         cpuContext = &m_cpuContext;
                                     }
#ifdef PS2X_HAVE_KZVU
                                     if (runCompiledVu1(m_memory, cpuContext->vu0_fbrst, cpuContext->vu0_vpu_stat, UINT32_MAX, top, itop))
                                         return;
#endif
                                     m_vu1.state().dBitEnabled =
                                         (cpuContext->vu0_fbrst & (1u << 10)) != 0u;
                                     m_vu1.state().tBitEnabled =
                                         (cpuContext->vu0_fbrst & (1u << 11)) != 0u;
                                     m_vu1.resume(m_memory.getVU1Code(), PS2_VU1_CODE_SIZE,
                                                  m_memory.getVU1Data(), PS2_VU1_DATA_SIZE,
                                                  m_gs, &m_memory, top, itop, 65536);
                                     cpuContext->vu0_vpu_stat =
                                         (cpuContext->vu0_vpu_stat & ~0x0600u) |
                                         (m_vu1.state().stoppedByD ? 0x0200u : 0u) |
                                         (m_vu1.state().stoppedByT ? 0x0400u : 0u); });
    resetIop();
    m_vu0.reset();
    m_vu1.reset();

    m_boundRdram = rdram;
    m_boundGSVram = gsVram;
    return true;
}

bool PS2Runtime::initialize(const char *title)
{
    if (std::getenv("TC4_SUPER_SYSTEM256"))
        title = "Time Crisis 4 - Windows Prototype";
#if defined(PS2X_HAVE_KZVU) || defined(PS2X_HAVE_KZGS)
    ps2xUseLocalAssertionHandler();
#endif
    try
    {
        if (!m_memory.initialize())
        {
            std::cerr << "Failed to initialize PS2 memory" << std::endl;
            return false;
        }

        if (!syncCoreSubsystems())
        {
            std::cerr << "Failed to bind runtime core subsystems" << std::endl;
            return false;
        }
#if defined(PLATFORM_VITA)
        InitWindow(HOST_WINDOW_WIDTH, HOST_WINDOW_HEIGHT, title); // raylib vita does not support audio
#else
        const bool hiddenProbe = std::getenv("VPN3_HIDDEN_PROBE") != nullptr;
        unsigned int windowFlags = hiddenProbe ? FLAG_WINDOW_HIDDEN | FLAG_WINDOW_UNFOCUSED
                                               : FLAG_WINDOW_RESIZABLE;
#ifdef PS2X_HAVE_KZGS
        const bool probePresentSize = hiddenProbe && std::getenv("VPN3_TEST_PRESENT_SIZE");
        const bool arcadeWindow = !hiddenProbe && std::getenv("VPN3_PLAY") && std::getenv("VPN3_RESOLUTION");
        const bool startFullscreen = arcadeWindow && (tc4WindowMode() != 2 || std::getenv("TC4_LINK_LOCAL"));
        if (probePresentSize)
            windowFlags |= FLAG_WINDOW_UNDECORATED;
        if (startFullscreen)
            windowFlags |= FLAG_WINDOW_HIDDEN;
#endif
        if(std::getenv("TC4_LINK_WINDOW_TEST"))windowFlags|=FLAG_WINDOW_HIDDEN | FLAG_WINDOW_UNFOCUSED;
        SetConfigFlags(windowFlags);
#ifdef PS2X_HAVE_KZGS
        if (probePresentSize)
        {
            const auto &resolution = vpn3::selectedResolution();
            InitWindow(vpn3::splitScreen() == vpn3::SplitScreen::Off ? resolution.width : resolution.width / 2, resolution.height, title);
        }
        else
#endif
            InitWindow(HOST_WINDOW_WIDTH, HOST_WINDOW_HEIGHT, title);
#ifdef PS2X_HAVE_KZGS
        if (arcadeWindow)
        {
            const auto &resolution = vpn3::selectedResolution();
            fitVpn3Window(resolution, true);
            setVpn3ResolutionTitle(resolution);
            if(const auto *side=std::getenv("TC4_LINK_SIDE")){
                SetWindowTitle(*side=='1'?"Time Crisis 4 | Link Play | 1P":"Time Crisis 4 | Link Play | 2P");
            }
            if (startFullscreen)
            {
                tc4SetWindowMode(tc4WindowMode(), resolution);
                if(!std::getenv("TC4_LINK_WINDOW_TEST"))ClearWindowState(FLAG_WINDOW_HIDDEN);
                SetWindowFocused();
            }
        }
#endif
        if (!hiddenProbe || std::getenv("VPN3_TEST_HOST_AUDIO"))
        {
            InitAudioDevice();
            if (hiddenProbe && IsAudioDeviceReady())
                SetMasterVolume(0.0f);
            m_audioBackend.setAudioReady(IsAudioDeviceReady());
        }
#endif
        SetTargetFPS(60);
        if (m_debugUiInitCallback)
        {
            m_debugUiInitCallback(*this, m_debugUiUserData);
            m_debugUiInitialized = true;
        }

        return true;
    }
    catch (const std::exception &e)
    {
        std::cerr << "Failed to initialize PS2 runtime: " << e.what() << std::endl;
    }
    catch (...)
    {
        std::cerr << "Failed to initialize PS2 runtime: unknown exception" << std::endl;
    }

    return false;
}

bool PS2Runtime::loadELF(const std::string &elfPath)
{
    configureIoPathsFromElf(elfPath);

    std::ifstream file(elfPath, std::ios::binary);
    if (!file)
    {
        std::cerr << "Failed to open ELF file: " << elfPath << std::endl;
        return false;
    }

    file.seekg(0, std::ios::end);
    const std::streamoff fileSize = file.tellg();
    if (fileSize < static_cast<std::streamoff>(sizeof(ElfHeader)))
    {
        std::cerr << "ELF file is too small: " << elfPath << std::endl;
        return false;
    }
    file.seekg(0, std::ios::beg);

    ElfHeader header{};
    if (!file.read(reinterpret_cast<char *>(&header), sizeof(header)))
    {
        std::cerr << "Failed to read ELF header from: " << elfPath << std::endl;
        return false;
    }

    if (header.magic != ELF_MAGIC)
    {
        std::cerr << "Invalid ELF magic number" << std::endl;
        return false;
    }

    if (header.elf_class != 1u || header.endianness != 1u)
    {
        std::cerr << "Unsupported ELF format (expected 32-bit little-endian)." << std::endl;
        return false;
    }

    if (header.machine != EM_MIPS || header.type != ET_EXEC)
    {
        std::cerr << "Not a MIPS executable ELF file" << std::endl;
        return false;
    }

    if (header.phnum != 0u && header.phentsize < sizeof(ProgramHeader))
    {
        std::cerr << "Unsupported ELF program-header entry size: " << header.phentsize << std::endl;
        return false;
    }

    const uint64_t programHeaderTableEnd =
        static_cast<uint64_t>(header.phoff) +
        static_cast<uint64_t>(header.phnum) * static_cast<uint64_t>(header.phentsize);
    if (programHeaderTableEnd > static_cast<uint64_t>(fileSize))
    {
        std::cerr << "ELF program-header table is out of range." << std::endl;
        return false;
    }

    m_cpuContext.pc = header.entry;
    m_debugPc.store(m_cpuContext.pc, std::memory_order_relaxed);

    uint32_t maxLoadedRdramEnd = kGuestHeapDefaultBase;
    uint32_t moduleBase = std::numeric_limits<uint32_t>::max();
    uint32_t moduleEnd = 0u;
    bool loadedAnySegment = false;

    for (uint16_t i = 0; i < header.phnum; i++)
    {
        const uint64_t phOffset =
            static_cast<uint64_t>(header.phoff) +
            static_cast<uint64_t>(i) * static_cast<uint64_t>(header.phentsize);
        if (phOffset + sizeof(ProgramHeader) > static_cast<uint64_t>(fileSize))
        {
            std::cerr << "ELF program header " << i << " is out of range." << std::endl;
            return false;
        }

        ProgramHeader ph{};
        file.seekg(static_cast<std::streamoff>(phOffset), std::ios::beg);
        if (!file.read(reinterpret_cast<char *>(&ph), sizeof(ph)))
        {
            std::cerr << "Failed to read ELF program header " << i << std::endl;
            return false;
        }

        if (ph.type != PT_LOAD || ph.memsz == 0u)
        {
            continue;
        }

        if (ph.filesz > ph.memsz)
        {
            std::cerr << "ELF segment " << i << " has filesz > memsz." << std::endl;
            return false;
        }

        const uint64_t segmentFileEnd = static_cast<uint64_t>(ph.offset) + static_cast<uint64_t>(ph.filesz);
        if (segmentFileEnd > static_cast<uint64_t>(fileSize))
        {
            std::cerr << "ELF segment " << i << " exceeds file bounds." << std::endl;
            return false;
        }

        const bool scratch =
            ph.vaddr >= PS2_SCRATCHPAD_BASE &&
            ph.vaddr < (PS2_SCRATCHPAD_BASE + PS2_SCRATCHPAD_SIZE);

        uint32_t physAddr = 0u;
        try
        {
            physAddr = m_memory.translateAddress(ph.vaddr);
        }
        catch (const std::exception &e)
        {
            std::cerr << "Failed to translate ELF segment " << i
                      << " virtual address 0x" << std::hex << ph.vaddr
                      << std::dec << ": " << e.what() << std::endl;
            return false;
        }
        const uint64_t regionSize = scratch ? static_cast<uint64_t>(PS2_SCRATCHPAD_SIZE)
                                            : static_cast<uint64_t>(PS2_RAM_SIZE);
        const uint64_t segmentMemEnd = static_cast<uint64_t>(physAddr) + static_cast<uint64_t>(ph.memsz);
        if (segmentMemEnd > regionSize)
        {
            std::cerr << "ELF segment " << i << " exceeds "
                      << (scratch ? "scratchpad" : "RDRAM")
                      << " bounds (vaddr=0x" << std::hex << ph.vaddr
                      << " memsz=0x" << ph.memsz << std::dec << ")." << std::endl;
            return false;
        }

        uint8_t *destBase = scratch ? m_memory.getScratchpad() : m_memory.getRDRAM();
        if (!destBase)
        {
            std::cerr << "ELF segment " << i << " has no destination memory backing." << std::endl;
            return false;
        }

        uint8_t *dest = destBase + physAddr;
        if (ph.filesz > 0u)
        {
            file.seekg(static_cast<std::streamoff>(ph.offset), std::ios::beg);
            if (!file.read(reinterpret_cast<char *>(dest), ph.filesz))
            {
                std::cerr << "Failed to read ELF segment " << i << " payload." << std::endl;
                return false;
            }
        }

        if (ph.memsz > ph.filesz)
        {
            std::memset(dest + ph.filesz, 0, ph.memsz - ph.filesz);
        }

        RUNTIME_LOG("Loading segment: 0x" << std::hex << ph.vaddr
                                          << " - 0x" << (static_cast<uint64_t>(ph.vaddr) + static_cast<uint64_t>(ph.memsz))
                                          << " (filesz: 0x" << ph.filesz
                                          << ", memsz: 0x" << ph.memsz << ")"
                                          << std::dec << std::endl);

        if (!scratch)
        {
            maxLoadedRdramEnd = std::max(maxLoadedRdramEnd, static_cast<uint32_t>(segmentMemEnd));
        }

        if (ph.flags & 0x1u) // PF_X
        {
            const uint64_t execEnd = static_cast<uint64_t>(ph.vaddr) + static_cast<uint64_t>(ph.filesz);
            if (execEnd <= std::numeric_limits<uint32_t>::max())
            {
                m_memory.registerCodeRegion(ph.vaddr, static_cast<uint32_t>(execEnd));
            }
        }

        loadedAnySegment = true;
        moduleBase = std::min(moduleBase, ph.vaddr);
        const uint64_t segmentVirtualEnd = static_cast<uint64_t>(ph.vaddr) + static_cast<uint64_t>(ph.memsz);
        const uint32_t clampedVirtualEnd =
            (segmentVirtualEnd > std::numeric_limits<uint32_t>::max())
                ? std::numeric_limits<uint32_t>::max()
                : static_cast<uint32_t>(segmentVirtualEnd);
        moduleEnd = std::max(moduleEnd, clampedVirtualEnd);
    }

    if (!loadedAnySegment)
    {
        std::cerr << "ELF contains no loadable PT_LOAD segments." << std::endl;
        return false;
    }

    if (maxLoadedRdramEnd > PS2_RAM_SIZE)
    {
        maxLoadedRdramEnd = PS2_RAM_SIZE;
    }

    const uint32_t paddedEnd = (maxLoadedRdramEnd > (PS2_RAM_SIZE - kGuestHeapSafetyPad))
                                   ? PS2_RAM_SIZE
                                   : (maxLoadedRdramEnd + kGuestHeapSafetyPad);
    const uint32_t suggestedHeapBase = alignGuestHeapValue(paddedEnd, kGuestHeapDefaultAlignment);
    {
        std::lock_guard<std::mutex> lock(m_guestHeapMutex);
        if (!m_guestHeapConfigured)
        {
            const uint32_t hardLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
            m_guestHeapSuggestedBase = std::min(suggestedHeapBase, hardLimit);
            m_guestHeapBase = m_guestHeapSuggestedBase;
            m_guestHeapEnd = m_guestHeapSuggestedBase;
            m_guestHeapLimit = hardLimit;
        }
    }
    {
        std::lock_guard<std::mutex> lock(m_asyncCallbackStackMutex);
        const uint32_t hardLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
        m_asyncCallbackStackFloor = std::min(std::max(hardLimit, suggestedHeapBase), PS2_RAM_SIZE);
        m_asyncCallbackStackTop = PS2_RAM_SIZE;
    }

    LoadedModule module;
    module.name = elfPath.substr(elfPath.find_last_of("/\\") + 1);
    module.baseAddress = (moduleBase == std::numeric_limits<uint32_t>::max()) ? 0x00100000u : moduleBase;
    module.size = (moduleEnd > module.baseAddress) ? static_cast<size_t>(moduleEnd - module.baseAddress) : 0u;
    module.active = true;

    m_loadedModules.push_back(module);

    uint32_t elfCrc32 = 0u;
    const bool elfCrc32Valid = computeFileCrc32(elfPath, elfCrc32);
    if (!elfCrc32Valid)
    {
        std::cerr << "[ps2xIOP] failed to compute ELF CRC32 for '" << elfPath << "'" << std::endl;
    }
    ps2x::iop::GameIdentity identity;
    identity.elfName = module.name;
    identity.entryPoint = m_cpuContext.pc;
    identity.crc32 = elfCrc32;
    std::string romError;
    if (!m_romDevice.configure(identity, &romError))
    {
        std::cerr << "[ROM0] failed to configure profile: " << romError << std::endl;
        return false;
    }

    m_iopSubsystem->reset();

    ps2_game_overrides::applyMatching(*this,
                                      elfPath,
                                      m_cpuContext.pc,
                                      elfCrc32,
                                      elfCrc32Valid);

    RUNTIME_LOG("ELF file loaded successfully. Entry point: 0x" << std::hex << m_cpuContext.pc << std::dec);
    return true;
}

const PS2Runtime::IoPaths &PS2Runtime::getIoPaths()
{
    return runtimeIoPaths();
}

void PS2Runtime::setIoPaths(const IoPaths &paths)
{
    IoPaths normalized = paths;
    normalized.elfPath = normalizeAbsolutePath(normalized.elfPath);
    normalized.elfDirectory = normalizeAbsolutePath(normalized.elfDirectory);
    normalized.hostRoot = normalizeAbsolutePath(normalized.hostRoot);
    normalized.cdRoot = normalizeAbsolutePath(normalized.cdRoot);
    normalized.mcRoot = normalizeAbsolutePath(normalized.mcRoot);
    normalized.cdImage = normalizeAbsolutePath(normalized.cdImage);

    if (normalized.elfDirectory.empty() && !normalized.elfPath.empty())
    {
        normalized.elfDirectory = normalized.elfPath.parent_path();
    }

    if (normalized.hostRoot.empty())
    {
        normalized.hostRoot = normalized.elfDirectory;
    }
    if (normalized.cdRoot.empty())
    {
        normalized.cdRoot = normalized.elfDirectory;
    }
    if (normalized.mcRoot.empty())
    {
        normalized.mcRoot = normalized.elfDirectory / "mc0";
    }

    runtimeIoPaths() = normalized;
}

void PS2Runtime::configureIoPathsFromElf(const std::string &elfPath)
{
    IoPaths paths = runtimeIoPaths();
    paths.elfPath = normalizeAbsolutePath(std::filesystem::path(elfPath));
    if (!paths.elfPath.empty())
    {
        paths.elfDirectory = paths.elfPath.parent_path();
    }

    if (!paths.elfDirectory.empty())
    {
        paths.hostRoot = paths.elfDirectory;
        paths.cdRoot = paths.elfDirectory;
        paths.mcRoot = paths.elfDirectory / "mc0";
    }

    setIoPaths(paths);
}

namespace
{
    bool generatedFunctionTableSlot(uint32_t address, uint32_t &slot)
    {
        if ((address & 3u) != 0u || g_ps2RecompiledFunctionTableSlotCount == 0u)
        {
            return false;
        }

        if (address < g_ps2RecompiledFunctionTableBase || address >= g_ps2RecompiledFunctionTableEnd)
        {
            return false;
        }

        const uint32_t offset = address - g_ps2RecompiledFunctionTableBase;
        slot = offset >> 2;
        return slot < g_ps2RecompiledFunctionTableSlotCount;
    }
}

bool PS2Runtime::replaceFunction(uint32_t address, RecompiledFunction func)
{
    uint32_t slot = 0u;
    if (!generatedFunctionTableSlot(address, slot))
    {
        std::cerr << "[function-table] cannot replace guest PC 0x" << std::hex << address
                  << ": outside generated dense table [0x" << g_ps2RecompiledFunctionTableBase
                  << ", 0x" << g_ps2RecompiledFunctionTableEnd << ")"
                  << std::dec << std::endl;
        return false;
    }

    g_ps2RecompiledFunctionTable[slot] = func;
    return true;
}

bool PS2Runtime::registerFunction(uint32_t address, RecompiledFunction func)
{
    return replaceFunction(address, func);
}

bool PS2Runtime::hasFunction(uint32_t address) const
{
    uint32_t slot = 0u;
    return generatedFunctionTableSlot(address, slot) && g_ps2RecompiledFunctionTable[slot] != nullptr;
}

const char *describeGuestBranchKind(PS2Runtime::GuestBranchKind kind)
{
    switch (kind)
    {
    case PS2Runtime::GuestBranchKind::DirectJump:
        return "DirectJump";
    case PS2Runtime::GuestBranchKind::DirectCall:
        return "DirectCall";
    case PS2Runtime::GuestBranchKind::IndirectJump:
        return "IndirectJump";
    case PS2Runtime::GuestBranchKind::IndirectCall:
        return "IndirectCall";
    case PS2Runtime::GuestBranchKind::Return:
        return "Return";
    default:
        return "Unknown";
    }
}

PS2Runtime::RecompiledFunction PS2Runtime::lookupFunction(uint32_t address)
{
    pushDispatchPc(address);

    uint32_t slot = 0u;
    if (generatedFunctionTableSlot(address, slot))
    {
        RecompiledFunction fn = g_ps2RecompiledFunctionTable[slot];
        if (fn != nullptr)
        {
            return fn;
        }
    }

    std::cerr << "Error: No exact recompiled function for guest PC 0x" << std::hex << address
              << " tableBase=0x" << g_ps2RecompiledFunctionTableBase
              << " tableEnd=0x" << g_ps2RecompiledFunctionTableEnd
              << " codeRegion=" << (m_memory.isCodeAddress(address) ? "yes" : "no")
              << " trace=" << formatDispatchHistory()
              << std::dec << std::endl;

    static RecompiledFunction missingFunction = [](uint8_t *rdram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t badPc = ctx->pc;
        runtime->reportMissingFunction(rdram,
                                       ctx,
                                       badPc,
                                       0u,
                                       PS2Runtime::GuestBranchKind::IndirectJump,
                                       "dispatch");
    };

    return missingFunction;
}

void PS2Runtime::setMissingFunctionPolicy(MissingFunctionPolicy policy)
{
    m_missingFunctionPolicy.store(static_cast<uint32_t>(policy), std::memory_order_release);
}

PS2Runtime::MissingFunctionPolicy PS2Runtime::missingFunctionPolicy() const
{
    return static_cast<MissingFunctionPolicy>(m_missingFunctionPolicy.load(std::memory_order_acquire));
}

void PS2Runtime::resetMissingFunctionReportOnce()
{
    m_missingFunctionReports.store(0u, std::memory_order_release);
}

void PS2Runtime::reportMissingFunction(uint8_t *rdram,
                                       R5900Context *ctx,
                                       uint32_t targetPc,
                                       uint32_t sourcePc,
                                       GuestBranchKind kind,
                                       const char *debugName)
{
    const MissingFunctionPolicy policy = missingFunctionPolicy();
    // One line per distinct failure is what a play log needs; a game that keeps hitting missing
    // targets after the first would otherwise hide every later one, so report the first few.
    constexpr uint32_t kMaxMissingFunctionReports = 16u;
    const uint32_t reportIndex = m_missingFunctionReports.fetch_add(1u, std::memory_order_acq_rel);
    const bool firstReport = reportIndex < kMaxMissingFunctionReports;
    const bool breakOnce = reportIndex == 0u;

    const uint32_t pc = ctx->pc;
    const uint32_t ra = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[31], 0));
    const uint32_t sp = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[29], 0));
    const uint32_t gp = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[28], 0));
    const uint32_t a0 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[4], 0));
    const uint32_t a1 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[5], 0));
    const uint32_t a2 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[6], 0));
    const uint32_t a3 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[7], 0));
    const uint32_t s0 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[16], 0));
    const uint32_t s1 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[17], 0));
    const uint32_t v0 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[2], 0));
    const uint32_t v1 = static_cast<uint32_t>(_mm_extract_epi32(ctx->r[3], 0));

    auto readGuestU32At = [rdram](uint32_t addr, uint32_t &out) -> bool
    {
        // TODO this !rdram exist only because of test fix those test later
        if (!rdram || addr > PS2_RAM_SIZE - sizeof(uint32_t))
        {
            out = 0u;
            return false;
        }

        std::memcpy(&out, rdram + addr, sizeof(uint32_t));
        return true;
    };

    auto readGuestU32Offset = [&readGuestU32At](uint32_t base, uint32_t offset, uint32_t &out) -> bool
    {
        if (base > PS2_RAM_SIZE - sizeof(uint32_t) || offset > PS2_RAM_SIZE - sizeof(uint32_t) - base)
        {
            out = 0u;
            return false;
        }

        return readGuestU32At(base + offset, out);
    };

    uint32_t a0Word0 = 0u;
    uint32_t a0Word4 = 0u;
    uint32_t a0Word8 = 0u;
    uint32_t a0WordC = 0u;
    const bool a0Readable =
        readGuestU32Offset(a0, 0x00u, a0Word0) &&
        readGuestU32Offset(a0, 0x04u, a0Word4) &&
        readGuestU32Offset(a0, 0x08u, a0Word8) &&
        readGuestU32Offset(a0, 0x0cu, a0WordC);

    uint32_t s0Word0 = 0u;
    uint32_t s0Word4 = 0u;
    uint32_t s0Word8 = 0u;
    uint32_t s0WordC = 0u;
    const bool s0Readable =
        readGuestU32Offset(s0, 0x00u, s0Word0) &&
        readGuestU32Offset(s0, 0x04u, s0Word4) &&
        readGuestU32Offset(s0, 0x08u, s0Word8) &&
        readGuestU32Offset(s0, 0x0cu, s0WordC);

    uint32_t recordWord0 = 0u;
    uint32_t recordWord4 = 0u;
    uint32_t recordWord8 = 0u;
    uint32_t recordWordC = 0u;
    const bool recordReadable =
        s0Readable && s0Word4 != 0u &&
        readGuestU32Offset(s0Word4, 0x00u, recordWord0) &&
        readGuestU32Offset(s0Word4, 0x04u, recordWord4) &&
        readGuestU32Offset(s0Word4, 0x08u, recordWord8) &&
        readGuestU32Offset(s0Word4, 0x0cu, recordWordC);

    uint32_t vtableSlot0 = 0u;
    uint32_t vtableSlot4 = 0u;
    uint32_t vtableSlot8 = 0u;
    uint32_t vtableSlotC = 0u;
    const bool vtableReadable =
        a0Readable && a0Word0 != 0u &&
        readGuestU32Offset(a0Word0, 0x00u, vtableSlot0) &&
        readGuestU32Offset(a0Word0, 0x04u, vtableSlot4) &&
        readGuestU32Offset(a0Word0, 0x08u, vtableSlot8) &&
        readGuestU32Offset(a0Word0, 0x0cu, vtableSlotC);

    if (firstReport)
    {
        std::ostringstream oss;
        oss << "[guest-branch:missing-target] kind=" << describeGuestBranchKind(kind)
            << " op=" << (debugName ? debugName : "<unknown>")
            << " source=0x" << std::hex << sourcePc
            << " target=0x" << targetPc
            << " pc=0x" << pc
            << " ra=0x" << ra
            << " sp=0x" << sp
            << " gp=0x" << gp
            << " a0=0x" << a0
            << " a1=0x" << a1
            << " a2=0x" << a2
            << " a3=0x" << a3
            << " s0=0x" << s0
            << " s1=0x" << s1
            << " v0=0x" << v0
            << " v1=0x" << v1
            << " a0Readable=" << (a0Readable ? "yes" : "no")
            << " a0[0]=0x" << a0Word0
            << " a0[4]=0x" << a0Word4
            << " a0[8]=0x" << a0Word8
            << " a0[c]=0x" << a0WordC
            << " s0Readable=" << (s0Readable ? "yes" : "no")
            << " s0[0]=0x" << s0Word0
            << " s0[4]=0x" << s0Word4
            << " s0[8]=0x" << s0Word8
            << " s0[c]=0x" << s0WordC
            << " recordReadable=" << (recordReadable ? "yes" : "no")
            << " record[0]=0x" << recordWord0
            << " record[4]=0x" << recordWord4
            << " record[8]=0x" << recordWord8
            << " record[c]=0x" << recordWordC
            << " vtableReadable=" << (vtableReadable ? "yes" : "no")
            << " vtbl[0]=0x" << vtableSlot0
            << " vtbl[4]=0x" << vtableSlot4
            << " vtbl[8]=0x" << vtableSlot8
            << " vtbl[c]=0x" << vtableSlotC
            << " codeRegion=" << (m_memory.isCodeAddress(targetPc) ? "yes" : "no")
            << " policy=" << static_cast<uint32_t>(policy)
            << " trace=" << formatDispatchHistory()
            << std::dec;

        static std::mutex s_missingFunctionLogMutex;
        {
            std::lock_guard<std::mutex> lock(s_missingFunctionLogMutex);
            std::cerr << oss.str() << std::endl;
        }
    }

    if (breakOnce && policy == MissingFunctionPolicy::BreakOnce)
    {
#if defined(_MSC_VER)
        __debugbreak();
#endif // TODO others breakpoints
    }

    if (ctx)
    {
        ctx->pc = targetPc;
    }

    if (policy == MissingFunctionPolicy::Stop)
    {
        requestStop();
    }
}

#ifdef PS2X_HAVE_KZGS
void tc4CabinetText(int x, int y, unsigned color, const char *text, size_t length);
void tc4CabinetTextPresent();
#endif

static bool tc4FreePlay()
{
    static const bool enabled = vpn3::setting("TC4_FREE_PLAY", 0, 0, 1) != 0;
    return enabled;
}

static bool tc4Service()
{
    static const bool enabled = vpn3::setting("TC4_OPERATOR_TEST", 0, 0, 1) != 0 &&
                                !std::getenv("TC4_LINK_ID");
    return enabled;
}

static uint16_t tc4ServiceKeys(bool up, bool down, bool enter)
{
    return (up ? 0x20u : 0u) | (down ? 0x10u : 0u) | (enter ? 0x02u : 0u);
}

bool PS2Runtime::dispatchGuestBranch(uint8_t *rdram,
                                     R5900Context *ctx,
                                     uint32_t targetPc,
                                     uint32_t sourcePc,
                                     uint32_t fallthroughPc,
                                     GuestBranchKind kind,
                                     const char *debugName)
{
#ifdef PS2X_HAVE_KZGS
    // A49's Test Menu formats each label before submitting its field-based
    // font sprites. Present those strings on the PC overlay in both fields.
    if (sourcePc == 0x346DB0u && targetPc == 0x2B5080u && tc4Service())
    {
        const uint32_t ptr = getRegU32(ctx, 11);
        if (ptr < PS2_RAM_SIZE)
        {
            const char *text = reinterpret_cast<const char *>(rdram + ptr);
            const size_t length = strnlen(text, std::min<size_t>(128, PS2_RAM_SIZE - ptr));
            tc4CabinetText(int(getRegU32(ctx, 5)), int(getRegU32(ctx, 6)) * 2, getRegU32(ctx, 10), text, length);
            ctx->pc = fallthroughPc;
            return true;
        }
    }
#endif
    // A49 reads coin options via the cabinet settings lock. Set only
    // the Free Play flag in the live copy, including after a guest reset.
    if (targetPc == 0x345DE0u && kind == GuestBranchKind::DirectCall && tc4FreePlay() && !tc4Service())
        rdram[0xC1EF10u] |= 2u;

    // A49 game language getter. The delay slot has read the arcade setting
    // into s0. Select its return value before the original unlock and epilogue.
    // Leave the card, cabinet data and all other service settings untouched.
    if (sourcePc == 0x2193C0u && targetPc == 0x345DD0u && kind == GuestBranchKind::DirectCall)
    {
        static const int language = [] {
            const char *choice = std::getenv("TC4_GAME_LANGUAGE");
            if (choice && std::string_view(choice) == "ja") return 0;
            if (choice && std::string_view(choice) == "es") return 3;
            return 1;
        }();
        constexpr const char *names[] = {"Japanese", "English", "French", "Spanish"};
        static const bool logged = (std::fprintf(stderr, "[TC4 language] %s (card setting %u)\n",
            names[language], getRegU32(ctx, 16)), true);
        (void)logged;
        SET_GPR_S32(ctx, 16, language);
    }
    // A49 game assignment reader. Both signed bytes are already in the
    // saved registers at the unlock call. Leave the original card intact.
    if (sourcePc == 0x2780B8u && targetPc == 0x345DD0u && kind == GuestBranchKind::DirectCall)
    {
        static const int lives = vpn3::setting("TC4_LIVES", 3, 1, 9);
        static const int difficulty = vpn3::setting("TC4_DIFFICULTY", 2, 0, 4);
        SET_GPR_S32(ctx, 16, difficulty);
        SET_GPR_S32(ctx, 17, lives);
        std::fprintf(stderr, "[TC4 arcade] lives=%d difficulty=%c\n", lives, 'A' + difficulty);
    }
    if (sourcePc == 0x1D8DA8u && targetPc == 0x3662A0u && std::getenv("TC4_TEST_CAMPAIGN"))
    {
        // The gameplay command xjsr_set_boss_murder just issued its native event.
        const uint64_t frame = m_memory.gs().vsyncTick.load(std::memory_order_relaxed);
        std::fprintf(stderr, "[TC4 QA] frame %llu boss outcome event (flag %u)\n",
                     static_cast<unsigned long long>(frame), readVpn3Word(rdram, getRegU32(ctx, 29) + 0x2Cu) & 0xffu);
    }
    // Indirect table entry 0x4cf0f8 is a small signed-division thunk
    // missing from the generated table. Tail-call the existing function
    // with its original argument and keep the caller's return address.
    if(sourcePc==0x349404u && rdram && targetPc==0x34ca70u && kind==GuestBranchKind::IndirectCall){
        const unsigned p=getRegU32(ctx,4);
        if(p<=PS2_RAM_SIZE-0x64u){
            const auto arg=int32_t(readVpn3Word(rdram,p+0x60u))/5;
            ctx->r[5]=_mm_cvtsi64_si128(arg);
            targetPc=0x34caa0u;
        }
    }
    if ((targetPc>=0x363700u && targetPc<0x366c40u) || (sourcePc>=0x365600u && sourcePc<0x366c40u) || targetPc==0x346400u || targetPc==0x346dd0u){
        static const bool linked = std::getenv("TC4_LINK_ID")!=nullptr;
        // Solo keeps its own controls and save profile. Only emulate the
        // right cabinet switch, without opening a Link Play transport.
        static const bool soloRight=!linked && std::getenv("TC4_SOLO_P2")!=nullptr;
        if(soloRight && targetPc==0x346400u && rdram &&
           (kind==GuestBranchKind::DirectCall || kind==GuestBranchKind::IndirectCall)){
            ctx->r[2]=_mm_cvtsi64_si128(int(readVpn3Word(rdram,0xc1e11c)|64u));
            ctx->pc=fallthroughPc;
            return true;
        }
        if(linked && rdram && (kind==GuestBranchKind::DirectCall || kind==GuestBranchKind::IndirectCall)){
            unsigned out=0;
            if(tc4link(rdram, targetPc, sourcePc, getRegU32(ctx,4), getRegU32(ctx,5), getRegU32(ctx,6),getRegU32(ctx,28), (unsigned)m_memory.gs().vsyncTick.load(std::memory_order_relaxed), &out)){
                ctx->r[2]=_mm_cvtsi64_si128((int)out);
                ctx->pc=fallthroughPc;
                return true;
            }
        }
    }

#include "tc4_camera.inl"
    static const bool traceTc4Camera = std::getenv("TC4_TEST_TRACE_CAMERA") != nullptr;
    if (traceTc4Camera && rdram && m_memory.gs().vsyncTick.load(std::memory_order_relaxed) >= 3720)
    {
        if (targetPc == 0x1979D0u || targetPc == 0x199730u)
        {
            static uint64_t lastSample = 0;
            const uint64_t frame = m_memory.gs().vsyncTick.load(std::memory_order_relaxed);
            if (frame == 3776 || frame == 3890 || frame == 4150 || frame == 4200)
            {
                const uint32_t a0 = getRegU32(ctx, 4);
                const uint32_t addr = targetPc == 0x1979D0u ? a0 & (PS2_RAM_SIZE - 1) : 0xA2E880u + a0 * 64;
                if (addr <= PS2_RAM_SIZE - 64 && lastSample++ < 32)
                {
                    std::array<float, 16> values;
                    std::memcpy(values.data(), rdram + addr, sizeof(values));
                    std::fprintf(stderr, "[TC4 CAMERA SOURCE] frame=%llu source=%08x target=%08x addr=%08x", 
                                 static_cast<unsigned long long>(frame), sourcePc, targetPc, addr);
                    for (float value : values)
                        std::fprintf(stderr, " %.8g", value);
                    std::fputc('\n', stderr);
                }
            }
        }
        static thread_local std::array<float, 16> lastMatrix{};
        static thread_local uint32_t previousSource = 0;
        static thread_local uint32_t previousTarget = 0;
        static thread_local unsigned reports = 0;
        const uint8_t *matrix = rdram + 0xA2E580u;
        if (reports < 48u && std::memcmp(lastMatrix.data(), matrix, sizeof(lastMatrix)) != 0)
        {
            std::memcpy(lastMatrix.data(), matrix, sizeof(lastMatrix));
            std::fprintf(stderr, "[TC4 CAMERA] frame=%llu after %08x -> %08x before %08x -> %08x RA=%08x",
                         static_cast<unsigned long long>(m_memory.gs().vsyncTick.load(std::memory_order_relaxed)),
                         previousSource, previousTarget, sourcePc, targetPc, getRegU32(ctx, 31));
            for (float value : lastMatrix)
                std::fprintf(stderr, " %.8g", value);
            std::fputc('\n', stderr);
            ++reports;
        }
        previousSource = sourcePc;
        previousTarget = targetPc;
    }
    static const bool traceTc4Callback = std::getenv("TC4_TEST_TRACE_CALLBACK") != nullptr;
    static const bool traceHangCallback = std::getenv("TC4_TRACE_HANG_EE") != nullptr;
    if (traceHangCallback &&
        (targetPc == 0x169240u || (sourcePc >= 0x169200u && sourcePc < 0x169400u)))
    {
        static unsigned samples = 0u;
        if (samples++ < 320u)
        {
            const uint32_t callback = readVpn3Word(rdram, 0x5C8B48u);
            const uint32_t callbackArg = readVpn3Word(rdram, 0x5C8B4Cu);
            const uint32_t gate = readVpn3Word(rdram, 0x425CD8u);
            std::fprintf(stderr,
                         "[TC4 EE branch] frame=%llu source=%08x target=%08x return=%08x kind=%u name=%s ra=%08x sp=%08x v0=%08x a0=%08x a1=%08x slot=%08x arg=%08x gate=%08x\n",
                         static_cast<unsigned long long>(m_memory.gs().vsyncTick.load(std::memory_order_relaxed)),
                         sourcePc, targetPc, fallthroughPc, static_cast<unsigned>(kind),
                         debugName ? debugName : "-", getRegU32(ctx, 31), getRegU32(ctx, 29),
                         getRegU32(ctx, 2), getRegU32(ctx, 4), getRegU32(ctx, 5), callback,
                         callbackArg, gate);
        }
    }
    static const bool traceTc4Mesh = std::getenv("TC4_TEST_GIF_TRACE") != nullptr;
    if (traceTc4Mesh && targetPc == 0x1A09A0u && m_memory.gs().vsyncTick.load(std::memory_order_relaxed) >= 3720)
    {
        static unsigned samples = 0;
        if (samples++ < 36u)
            std::fprintf(stderr, "[TC4 MESH] PC=%08x selected=%08x DMA-tail=%08x\n", sourcePc,
                         getRegU32(ctx, 4), readVpn3Word(rdram, getRegU32(ctx, 28) - 0x7A88u));
    }
    static uint32_t previousTc4Callback = 0;
    if (traceTc4Callback && rdram)
    {
        const uint32_t callback = readVpn3Word(rdram, 0x4037C0u);
        if (callback != previousTc4Callback)
        {
            std::fprintf(stderr, "[TC4 QA] VBlank callback %08x -> %08x before %08x -> %08x sp=%08x\n",
                         previousTc4Callback, callback, sourcePc, targetPc, getRegU32(ctx, 29));
            previousTc4Callback = callback;
        }
    }
    ctx->pc = targetPc;
    const bool isCall = (kind == GuestBranchKind::DirectCall || kind == GuestBranchKind::IndirectCall);
    static const bool traceBufram = std::getenv("VPN3_TRACE_BUFRAM") != nullptr;
    // Keep the shared scheduler and dispatch below. The legacy title's
    // practice, HUD and audio hooks never apply to System 256 branches.
    static const bool system256 = std::getenv("TC4_SUPER_SYSTEM256") != nullptr;
    if (!system256)
    {
        static const bool vpn3Arcade = std::getenv("VPN3_IOPRP_PROBE") != nullptr;
        if (vpn3Arcade && kind == GuestBranchKind::IndirectCall && sourcePc == 0x18EC4Cu && targetPc == 0x0C000040u)
        {
            const uint32_t task = getRegU32(ctx, 4) & PS2_RAM_MASK;
            if (task <= PS2_RAM_SIZE - 16u && readVpn3Word(rdram, task) == 0x1901D0u &&
                readVpn3Word(rdram, task + 8u) == 0x100u && readVpn3Word(rdram, task + 12u) == 0x25000040u)
            {
                // This damaged SystemTask2 record has data in its optional close callback slot.
                // Continue with TaskClose's own cleanup instead of dispatching it as code.
                std::fprintf(stderr, "[VPN3] Recovered invalid task close callback at frame=%llu\n",
                             static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()));
                ctx->pc = fallthroughPc;
                return true;
            }
        }
        constexpr uint32_t cabinetDifficulty = 0x423908u;
        constexpr uint32_t cabinetBackupRequested = 0x423AC2u;
        if (vpn3Arcade && isCall && sourcePc == 0x7B6590u && targetPc == 0x1AE410u)
        {
            // NameEntryLoop has just written the confirmed initials. Request the same
            // cabinet backup that the game processes at its next synchronization.
            constexpr uint16_t requested = 1u;
            std::memcpy(rdram + cabinetBackupRequested, &requested, sizeof(requested));
        }
        if (vpn3Arcade && isCall && targetPc == 0x19A230u)
        {
            // PowerOnInitComm copies the cabinet option into the gameplay settings.
            // The operator menu stores presets AÃ¢â‚¬â€œI as the even values from 0 to 16.
            static const char *preset = std::getenv("VPN3_DIFFICULTY");
            if (preset && preset[0] >= 'A' && preset[0] <= 'I' && preset[1] == '\0')
                rdram[cabinetDifficulty] = static_cast<uint8_t>((preset[0] - 'A') * 2);
        }
        static const bool traceDifficulty = std::getenv("VPN3_HIDDEN_PROBE") && std::getenv("VPN3_TRACE_DIFFICULTY");
        if (vpn3Arcade && isCall && traceDifficulty && (sourcePc == 0x19A258u || sourcePc == 0x783878u))
        {
            const uint32_t gp = getRegU32(ctx, 28);
            const uint32_t cached = readVpn3Word(rdram, gp - 0x7324u) & 0xFFFFu;
            if (sourcePc == 0x19A258u)
                std::fprintf(stderr, "[VPN3 DIFFICULTY] cabinet=%u cached=%u\n", rdram[cabinetDifficulty], cached);
            else if ((readVpn3Word(rdram, 0x3CC264u) & 0xFFFFu) == 6u)
            {
                static unsigned tracedEnemies = 0;
                if (tracedEnemies++ < 8u)
                {
                    const uint32_t actor = readVpn3Word(rdram, getRegU32(ctx, 29) + 0x4Cu);
                    const uint32_t kind = readVpn3Word(rdram, actor + 0x5Cu) & 0xFFFFu;
                    const uint32_t health = readVpn3Word(rdram, actor + 0x14u) >> 16;
                    std::fprintf(stderr, "[VPN3 DIFFICULTY] zombie kind=%u cached=%u health=%u\n", kind, cached, health);
                }
            }
        }
        static const float wideScale = vpn3::selectedAspect() / vpn3::arcadeAspect;
        if (vpn3Arcade && wideScale != 1.0f && isCall)
        {
            // Widen the 3D projection and preserve the proportions of the 2D sprites.
            if (targetPc == 0x1775C0u || targetPc == 0x178940u)
                ctx->f[12] *= wideScale;
            // The shot ray and sight translation are calculated separately from nlPerspective.
            if (targetPc == 0x197CB0u || (sourcePc == 0x1B03E4u && targetPc == 0x17B230u))
                ctx->f[12] *= wideScale;
            // bulletConst builds the flash and tracer separately from Ent_ShotRay.
            // Scale the flash angle and its camera-space translation in bullet().
            if ((sourcePc == 0x1B0890u && targetPc == 0x193350u) ||
                (sourcePc == 0x1B0B00u && targetPc == 0x17B230u))
                ctx->f[12] *= wideScale;
            if (sourcePc == 0x1B0950u && targetPc == 0x17A640u)
            {
                const uint32_t point = getRegU32(ctx, 4) & PS2_RAM_MASK;
                float x = 0.0f;
                if (point <= PS2_RAM_SIZE - sizeof(x))
                {
                    std::memcpy(&x, rdram + point, sizeof(x));
                    x *= wideScale;
                    std::memcpy(rdram + point, &x, sizeof(x));
                }
            }
            // GameScreenPut and MaskScreen use a flat black model for the film bars and fades.
            const bool maskScale = (sourcePc >= 0x1ADDD0u && sourcePc < 0x1AE410u) || sourcePc == 0x1AE470u;
            if (targetPc == 0x17B0F4u && maskScale)
                ctx->f[12] *= wideScale;
        }
        // The chapter 2 transformation's face modifier writes outside its mesh
        // data, corrupting both BS2MOD and the renderer's model packets. Keep the
        // current face for these two calls in CtrlPre__15TBoss2TransformFv.
        if (vpn3Arcade && isCall && targetPc == 0x19B290u &&
            (sourcePc == 0x821888u || sourcePc == 0x8218D4u) &&
            readVpn3Word(rdram, 0x814800u) == 0x336F574Du && readVpn3Word(rdram, 0x814804u) == 3u)
        {
            static bool reported = false;
            if (!reported)
            {
                reported = true;
                std::fprintf(stderr, "[VPN3 FACE] retaining the mesh during the chapter 2 boss transformation\n");
            }
            ctx->pc = fallthroughPc;
            return true;
        }
        if (vpn3Arcade && isCall && sourcePc == 0x18E58Cu && targetPc == 0x1A4690u)
            reportVpn3AllocationFailure(rdram, ctx, m_eeScheduler->currentVSyncTick());
        static const bool traceHeap = std::getenv("VPN3_TRACE_HEAP") != nullptr;
        if (traceHeap && targetPc == 0x190080u && isCall)
            std::fprintf(stderr, "[VPN3 heap] game arena=0x%x..0x%x\n", getRegU32(ctx, 4), getRegU32(ctx, 5));
        if (traceHeap && targetPc == 0x18E140u && isCall)
            std::fprintf(stderr, "[VPN3 heap] init caller=%x end=%x host-base=%x host-end=%x sp=%x frame=%llu\n", sourcePc,
                         readVpn3Word(rdram, getRegU32(ctx, 28) - 0x7C50u),
                         guestHeapBase(), guestHeapEnd(), getRegU32(ctx, 29),
                         static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()));
        if (traceHeap && targetPc == 0x18E520u && isCall && getRegU32(ctx, 4) >= 0x20000u)
            std::fprintf(stderr, "[VPN3 heap] allocation caller=%x bytes=%x frame=%llu\n", sourcePc, getRegU32(ctx, 4),
                         static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()));
        static const bool testKeepLives = std::getenv("VPN3_HIDDEN_PROBE") && std::getenv("VPN3_TEST_KEEP_LIVES");
        if (testKeepLives && targetPc == 0x1AF520u && isCall && (readVpn3Word(rdram, 0x3CC264u) & 0xFFFFu) == 6u)
        {
            const uint32_t player = getRegU32(ctx, 4) & PS2_RAM_MASK;
            const uint32_t state = readVpn3Word(rdram, player + 0x2020u) & PS2_RAM_MASK;
            if (state >= 0x140000u && state <= PS2_RAM_SIZE - 0x14u && readVpn3Word(rdram, state + 0x10u) <= 1u)
            {
                constexpr uint32_t lives = 3u;
                std::memcpy(rdram + state + 0x10u, &lives, sizeof(lives));
            }
        }
        static const bool traceTitle = std::getenv("VPN3_TRACE_SYNC") != nullptr;
        static bool sawAttractLogo = false;
        if (traceTitle && !sawAttractLogo && targetPc == 0x774720u)
        {
            sawAttractLogo = true;
            std::fprintf(stderr, "[VPN3] native attract title actor entered\n");
        }
        static const bool traceShot = std::getenv("VPN3_SMOKE_PLAY") != nullptr;
        static const bool traceStage = std::getenv("VPN3_TRACE_STAGE") != nullptr;
        static const bool traceAudio = std::getenv("VPN3_TRACE_AUDIO") != nullptr;
        if (vpn3Arcade && isCall && targetPc == 0x1674B0u)
        {
            const uint32_t handle = getRegU32(ctx, 4);
            Vpn3StreamVolume *stream = nullptr;
            if (handle != 0u && handle == readVpn3Word(rdram, vpn3Music.handleSlot))
                stream = &vpn3Music;
            else if (handle != 0u && handle == readVpn3Word(rdram, vpn3Voice.handleSlot))
                stream = &vpn3Voice;
            if (stream)
            {
                const int volume = std::clamp(static_cast<int32_t>(getRegU32(ctx, 5)), -999, 0);
                stream->lastHandle = handle;
                stream->guestVolume = volume;
                stream->appliedAttenuation = stream->attenuation.load(std::memory_order_relaxed);
                const int adjusted = std::max(-999, volume + stream->appliedAttenuation);
                if (stream->appliedAttenuation != 0)
                    SET_GPR_S32(ctx, 5, adjusted);
                if (traceAudio && stream->appliedAttenuation != 0)
                    std::fprintf(stderr, "[VPN3 MIX] stream=%s volume=%d -> %d\n",
                                 stream == &vpn3Music ? "music" : "voice", volume, adjusted);
            }
        }
        if (traceAudio && isCall)
        {
            const char *request = nullptr;
            switch (targetPc)
            {
            case 0x1B7240u: request = "music"; break;
            case 0x1B7320u:
            case 0x1B7390u: request = "voice"; break;
            case 0x1B7410u:
            case 0x1B7480u: request = "sound-sequence"; break;
            }
            static unsigned soundRequests = 0;
            if (request && soundRequests++ < 60u)
                std::fprintf(stderr, "[VPN3 AUDIO] %s id=%u caller=%08x frame=%llu\n",
                             request, getRegU32(ctx, 5), sourcePc,
                             static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()));
        }
        static const int testChapter = [] {
            const char* value = std::getenv("VPN3_HIDDEN_PROBE") ? std::getenv("VPN3_TEST_CHAPTER") : nullptr;
            return value && value[0] >= '1' && value[0] <= '6' && value[1] == '\0' ? value[0] - '0' : 0;
        }();
        static const int startingChapter = vpn3PracticeChapter() ? vpn3PracticeChapter() : testChapter;
        static bool selectedStartingChapter = false;
        if (sourcePc == 0x79950Cu && targetPc == 0x799D70u && !selectedStartingChapter && startingChapter)
        {
            const uint32_t gp = getRegU32(ctx, 28) & PS2_RAM_MASK;
            if (gp >= 0x7334u)
            {
                rdram[gp - 0x7334u] = static_cast<uint8_t>(startingChapter - 1);
                selectedStartingChapter = true;
            }
        }
        static const bool testChapterThreeFirstRoute = vpn3RouteProbe() && std::getenv("VPN3_TEST_CH3_FIRST_ROUTE");
        static const uint32_t practiceRoute = [] {
            if (vpn3PracticeChapter() == 3)
            {
                if (vpn3PracticeEntry() == "route-a")
                    return 0x01FD0274u;
                if (vpn3PracticeEntry() == "route-b")
                    return 0x01FD1F54u;
            }
            return testChapterThreeFirstRoute ? 0x01FD0274u : 0u;
        }();
        static bool bossSceneSelected = false;
        if (const auto *checkpoint = targetPc == 0x7981B0u && getRegU32(ctx, 31) == 0x7972ECu && !bossSceneSelected
                ? vpn3BossPracticeCheckpoint() : nullptr;
            checkpoint)
        {
            constexpr uint32_t eventTable = 0x01FC0000u;
            const uint32_t chapter = static_cast<uint32_t>(vpn3PracticeChapter());
            const uint32_t gp = getRegU32(ctx, 28) & PS2_RAM_MASK;
            const uint32_t task = getRegU32(ctx, 4) & PS2_RAM_MASK;
            if (gp >= 0x7334u && task <= PS2_RAM_SIZE - 16u && rdram[gp - 0x7334u] + 1u == chapter)
            {
                const uint32_t phases = readVpn3Word(rdram, eventTable + (chapter - 1u) * 4u);
                const uint32_t opening = readVpn3Word(rdram, readVpn3Word(rdram, phases));
                const uint32_t phaseEvents = readVpn3Word(rdram, phases + checkpoint->phase * 4u);
                const uint32_t entry = readVpn3Word(rdram, phaseEvents + checkpoint->event * 4u);
                if (readVpn3Word(rdram, task + 12u) == opening && entry == checkpoint->entry)
                {
                    const auto setupBytes = static_cast<uint32_t>(checkpoint->setup.size_bytes());
                    const uint32_t tailBytes = checkpoint->tailWords * sizeof(uint32_t);
                    const uint32_t start = guestMalloc(setupBytes + tailBytes, 16u);
                    if (start)
                    {
                        // Let the guest loader recreate the resources present at this checkpoint.
                        // Finish on NEXTEV, or execute the end of the current event first.
                        std::memcpy(rdram + start, checkpoint->setup.data(), setupBytes);
                        if (tailBytes)
                            std::memcpy(rdram + start + setupBytes, rdram + checkpoint->tail, tailBytes);
                        bossSceneSelected = true;
                        rdram[gp - 0x7330u] = checkpoint->phase;
                        rdram[gp - 0x732Cu] = checkpoint->event - (tailBytes ? 0u : 1u);
                        std::memcpy(rdram + task + 12u, &start, sizeof(start));
                        std::fprintf(stderr, "[VPN3 BOSS] chapter=%u phase=%u scene=%08x frame=%llu\n",
                                     chapter, checkpoint->phase, tailBytes ? checkpoint->tail : entry,
                                     static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()));
                    }
                }
            }
        }
        if (practiceRoute && targetPc == 0x7981D0u &&
            readVpn3Word(rdram, getRegU32(ctx, 4) + 12u) == 0x01FD5940u)
        {
            // Exercise the alternate chapter 3 route using the game's own branch table.
            const uint32_t gp = getRegU32(ctx, 28) & PS2_RAM_MASK;
            if (gp >= 0x7334u && rdram[gp - 0x7334u] == 2u)
            {
                const uint32_t currentPhase = rdram[gp - 0x7330u];
                const uint32_t branch = readVpn3Word(rdram, 0x806EA8u) + currentPhase * 8u;
                const uint32_t eventTable = readVpn3Word(rdram, 0x01FC0008u);
                if ((readVpn3Word(rdram, branch) & 0xFFFFu) == 1u)
                {
                    for (uint8_t choice = 0; choice < 3u; ++choice)
                    {
                        const uint32_t phase = rdram[(branch + 2u + choice * 2u) & PS2_RAM_MASK];
                        const uint32_t events = readVpn3Word(rdram, eventTable + phase * 4u);
                        if (readVpn3Word(rdram, events + 4u) == practiceRoute)
                        {
                            rdram[gp - 0x7328u] = choice;
                            std::fprintf(stderr, "[VPN3 ROUTE] Selected chapter 3 route %u\n", choice);
                            break;
                        }
                    }
                }
            }
        }
        static const int rankedPracticeChapter = vpn3Arcade && vpn3::practiceRecordsEnabled() ? vpn3PracticeChapter() : 0;
        static bool practiceStageStarted = false;
        static bool practiceStageFinished = false;
        static bool practiceCoop = false;
        static uint64_t practiceBossFrames = 0;
        static uint64_t lastPracticeBossTick = UINT64_MAX;
        if (rankedPracticeChapter && selectedStartingChapter && !practiceStageFinished &&
            (targetPc == 0x7995F0u || targetPc == 0x799750u || targetPc == 0x799C00u || targetPc == 0x799F90u))
        {
            const uint32_t gp = getRegU32(ctx, 28) & PS2_RAM_MASK;
            if (gp >= 0x7370u && rdram[gp - 0x7334u] + 1 == rankedPracticeChapter)
            {
                if (targetPc == 0x7995F0u)
                    practiceStageStarted = true;
                else if (targetPc == 0x799F90u)
                    practiceStageFinished = true;
                else if (practiceStageStarted && targetPc == 0x799750u)
                {
                    practiceCoop |= readVpn3Word(rdram, gp - 0x7358u) == 2u;
                    const uint64_t tick = m_eeScheduler->currentVSyncTick();
                    if (bossSceneSelected && readVpn3Word(rdram, gp - 0x7370u) != 0u && tick != lastPracticeBossTick)
                    {
                        // This is the native game loop. It only advances with the EE
                        // running, and the gun-enable flag drops during cinematics.
                        lastPracticeBossTick = tick;
                        ++practiceBossFrames;
                    }
                }
                else if (practiceStageStarted)
                {
                    practiceStageFinished = true;
                    const bool boss = vpn3PracticeEntry() == "boss";
                    constexpr uint32_t firstPlayerScore = 0x3CBBACu;
                    constexpr uint32_t playerStride = 0x2B4u;
                    const uint32_t score = std::max(readVpn3Word(rdram, firstPlayerScore),
                                                    readVpn3Word(rdram, firstPlayerScore + playerStride));
                    const uint64_t value = boss ? practiceBossFrames : score;
                    if (!boss || (bossSceneSelected && practiceBossFrames != 0u))
                    {
                        const unsigned preset = rdram[cabinetDifficulty] / 2u;
                        const char difficulty = preset <= 8u ? static_cast<char>('A' + preset) : 'E';
                        const bool saved = vpn3::appendPracticeRecord(boss, rankedPracticeChapter, value,
                                                                       difficulty, practiceCoop ? 2u : 1u);
                        std::fprintf(stderr, "[VPN3 PRACTICE] chapter=%d %s=%llu saved=%d\n",
                                     rankedPracticeChapter, boss ? "active_frames" : "score",
                                     static_cast<unsigned long long>(value), saved);
                    }
                }
            }
        }
        if (targetPc == 0x7995F0u && (traceStage || vpn3PracticeChapter()))
        {
            const uint32_t gp = getRegU32(ctx, 28) & PS2_RAM_MASK;
            if (gp >= 0x7334u)
                std::fprintf(stderr, "[VPN3 CHAPTER] stage init=%u caller=%08x frame=%llu\n",
                             static_cast<unsigned>(rdram[gp - 0x7334u]) + 1u, sourcePc,
                             static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()));
        }
        if (traceStage && targetPc == 0x75F150u)
            std::fprintf(stderr, "[VPN3 CHAPTER] banner argument=%u frame=%llu\n",
                         getRegU32(ctx, 5), static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()));
        if (traceStage && (targetPc == 0x799C00u || targetPc == 0x7CBA70u))
        {
            const uint32_t chapter = 1u + (readVpn3Word(rdram, getRegU32(ctx, 28) - 0x7334u) & 0xFFu);
            std::fprintf(stderr, "[VPN3 ROUTE] %s chapter=%u frame=%llu\n",
                         targetPc == 0x799C00u ? "clear" : "ranking", chapter,
                         static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()));
            if (targetPc == 0x799C00u && bossSceneSelected && chapter == static_cast<uint32_t>(vpn3PracticeChapter()) &&
                vpn3RouteProbe() && std::getenv("VPN3_TEST_STOP_AFTER_BOSS"))
            {
                requestStop();
                return false;
            }
            if (targetPc == 0x7CBA70u && chapter == 6u && vpn3RouteProbe() && std::getenv("VPN3_TEST_STOP_AT_RANKING"))
            {
                requestStop();
                return false;
            }
        }
        if (targetPc == 0x1ADD60u && sourcePc == 0x797618u)
        {
            // Checkpoint startup can request the persistent play display before the normal
            // entrance has enabled the gun. Use the native entrance transition in that case.
            if (bossSceneSelected && getRegU32(ctx, 5) == 2u &&
                !readVpn3Word(rdram, getRegU32(ctx, 28) - 0x7370u))
                SET_GPR_U32(ctx, 5, 1u);
            if ((traceShot || vpn3PracticeChapter()) && getRegU32(ctx, 5) == 1u && s_vpn3SmokeShotStart == 0u)
                s_vpn3SmokeShotStart = m_eeScheduler->currentVSyncTick() + 17u;
        }
        if (traceStage && getRegU32(ctx, 31) == 0x7972ECu &&
            targetPc >= 0x797370u && targetPc < 0x799000u)
        {
            const uint32_t task = getRegU32(ctx, 4) & PS2_RAM_MASK;
            uint32_t command = 0u;
            if (task <= PS2_RAM_SIZE - 16u)
                std::memcpy(&command, rdram + task + 12u, sizeof(command));
            static uint32_t lastTarget = 0u;
            static uint32_t lastCommand = 0u;
            static unsigned commandCount = 0u;
            if ((commandCount < 240u || vpn3RouteProbe()) && (targetPc != lastTarget || command != lastCommand))
            {
                ++commandCount;
                lastTarget = targetPc;
                lastCommand = command;
                std::fprintf(stderr, "[VPN3 STAGE] event handler=%08x command=%08x frame=%llu\n",
                             targetPc, command, static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()));
            }
            if (vpn3RouteProbe() && targetPc >= 0x797AE0u && targetPc <= 0x797E80u)
            {
                static uint64_t lastReport = 0;
                static uint32_t reportedCommand = 0;
                const uint64_t frame = m_eeScheduler->currentVSyncTick();
                if (reportedCommand != command || frame >= lastReport + 600u)
                {
                    reportedCommand = command;
                    lastReport = frame;
                    const uint32_t gp = getRegU32(ctx, 28);
                    const uint32_t camera = readVpn3Word(rdram, gp - 0x72BCu);
                    const auto enemies = static_cast<int16_t>(readVpn3Word(rdram, gp - 0x72E0u));
                    std::fprintf(stderr, "[VPN3 ROUTE] wait=%08x command=%08x enemies=%d camera=%08x frame=%llu\n",
                                 targetPc, command, enemies, readVpn3Word(rdram, camera + 0xD4u),
                                 static_cast<unsigned long long>(frame));
                }
            }
        }
        if (traceStage && targetPc == 0x1ADD60u)
        {
            const uint32_t task = getRegU32(ctx, 4) & PS2_RAM_MASK;
            static unsigned screenCount = 0u;
            if (screenCount < 80u && task <= PS2_RAM_SIZE - 16u)
            {
                ++screenCount;
                std::fprintf(stderr, "[VPN3 STAGE] screen %u -> %u caller=%08x frame=%llu\n",
                             rdram[task + 4u], getRegU32(ctx, 5), sourcePc,
                             static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()));
            }
        }
        if (traceStage && targetPc == 0x797CD0u)
        {
            const uint32_t gp = getRegU32(ctx, 28) & PS2_RAM_MASK;
            const uint32_t task = getRegU32(ctx, 4) & PS2_RAM_MASK;
            if (gp >= 0x72E0u && gp < PS2_RAM_SIZE && task < PS2_RAM_SIZE - 8u)
            {
                int16_t enemies = 0;
                std::memcpy(&enemies, rdram + gp - 0x72E0u, sizeof(enemies));
                const uint8_t cameraDone = rdram[gp - 0x7158u];
                const uint8_t eventReady = rdram[task + 5u];
                static uint32_t lastState = UINT32_MAX;
                const uint32_t state = static_cast<uint16_t>(enemies) | (static_cast<uint32_t>(cameraDone) << 16u) |
                                       (static_cast<uint32_t>(eventReady) << 24u);
                if (state != lastState)
                {
                    lastState = state;
                    std::fprintf(stderr, "[VPN3 STAGE] waiting enemies=%d camera=%u event=%u frame=%llu\n",
                                 enemies, cameraDone, eventReady,
                                 static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()));
                }
            }
        }
        if (sourcePc == 0x1B0588u && targetPc == 0x197CB0u && !std::getenv("TC4_SUPER_SYSTEM256"))
        {
            // PlayerTask has committed a shot. The separate reload path never reaches this call.
            const unsigned player = getRegU32(ctx, 4);
    #ifdef _WIN32
            if (player < vpn3::cabinetShots.size())
                vpn3::cabinetShots[player].fetch_add(1, std::memory_order_relaxed);
    #endif
            static std::array<unsigned, 2> tracedShots{};
            if (traceShot && player < tracedShots.size() && tracedShots[player]++ < 32u)
                std::fprintf(stderr, "[VPN3 INPUT] native shot player=%u x=%.4f y=%.4f frame=%llu\n",
                             player, ctx->f[12], ctx->f[13],
                             static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()));
        }
        if (traceShot && isCall && targetPc == 0x1B06E0u)
            std::fprintf(stderr, "[VPN3 INPUT] native reload frame=%llu player=%u\n",
                         static_cast<unsigned long long>(m_eeScheduler->currentVSyncTick()),
                         readVpn3Word(rdram, getRegU32(ctx, 4) + 0x201Cu));
        if (traceShot && targetPc == 0x1B0450u)
        {
            static bool wasPressed = false;
            const bool pressed = rdram[0x425DDEu] != 0u;
            if (pressed && !wasPressed)
            {
                uint32_t allowed = 0u;
                const uint32_t flag = (getRegU32(ctx, 28) - 0x7370u) & PS2_RAM_MASK;
                if (flag <= PS2_RAM_SIZE - sizeof(allowed))
                    std::memcpy(&allowed, rdram + flag, sizeof(allowed));
                std::fprintf(stderr, "[VPN3 INPUT] player task saw trigger screen=%u enabled=%u\n",
                             rdram[0x425DDCu], allowed);
            }
            wasPressed = pressed;
        }
        if (traceShot && targetPc == 0x176530u)
        {
            const uint32_t model = getRegU32(ctx, 4) & PS2_RAM_MASK;
            uint32_t header[12];
            if (model <= PS2_RAM_SIZE - sizeof(header))
            {
                std::memcpy(header, rdram + model, sizeof(header));
                const uint64_t object = static_cast<uint64_t>(model) + 96u + 16ull * header[11];
                uint32_t fields[2]{};
                if (object <= PS2_RAM_SIZE - sizeof(fields))
                    std::memcpy(fields, rdram + object, sizeof(fields));
                static unsigned modelTraceCount = 0u;
                if (header[0] == 0x1000u && (modelTraceCount < 12u || fields[1] == 0u) && modelTraceCount < 40u)
                {
                    ++modelTraceCount;
                    std::fprintf(stderr, "[VPN3 MODEL] caller=0x%08x model=0x%08x entry=0x%llx words=%08x,%08x count=%u\n",
                                 sourcePc, model, static_cast<unsigned long long>(object), fields[0], fields[1], header[11]);
                }
            }
        }
    }
    static uint32_t traced = 0u;
    static uint32_t tracedTextures = 0u;
    static const bool traceJvs = std::getenv("TC4_TRACE_JVS") != nullptr;
    static unsigned jvsCalls = 0;
    const bool traceJvsCall = traceJvs && jvsCalls < 120u &&
                              (targetPc == 0x348a60u || targetPc == 0x3489b0u || targetPc == 0x348930u ||
                               targetPc == 0x2db640u || sourcePc == 0x2db5d0u || sourcePc == 0x2db77cu ||
                               targetPc == 0x2db458u || targetPc == 0x348920u || sourcePc == 0x2db9bcu);
    const auto jvsWord = [rdram](uint32_t address) {
        uint32_t word;
        std::memcpy(&word, rdram + address, sizeof(word));
        return word;
    };
    if (traceJvsCall)
    {
        ++jvsCalls;
        std::fprintf(stderr, "[TC4 EE JVS] %08x -> %08x args=%08x,%08x,%08x,%08x initialized=%08x rpc=%08x,%08x\n",
                     sourcePc, targetPc, getRegU32(ctx, 4), getRegU32(ctx, 5), getRegU32(ctx, 6), getRegU32(ctx, 7),
                     jvsWord(0xc1f8e0u), jvsWord(0xbf6ac0u), jvsWord(0xbf6ac4u));
    }
    if (traceJvs && sourcePc == 0x3469a8u)
    {
        static bool reportedBoardClock = false;
        if (!reportedBoardClock)
        {
            reportedBoardClock = true;
            std::fprintf(stderr, "[TC4 CLOCK] boot measurement=%u, expected 1470 through 1530\n",
                         jvsWord(0x5acba8u));
        }
    }
    if (traceJvs && (sourcePc == 0x2e0f64u || sourcePc == 0x2e0fc4u))
    {
        static uint32_t lastControl = 0xffffffffu;
        const uint32_t state = (jvsWord(0xbf6e50u) << 16u) | (jvsWord(0xbf6b68u) & 0xffffu);
        if (state != lastControl)
        {
            lastControl = state;
            std::fprintf(stderr, "[TC4 JVS control] callback=%08x request=%04x reply=%04x command=%04x\n",
                         sourcePc, state >> 16u, state & 0xffffu, jvsWord(0xbf6e40u) & 0xffffu);
        }
    }
    const bool trace = traceBufram && traced < 80u &&
                       (sourcePc == 0x19EE54u || sourcePc == 0x152220u || sourcePc == 0x1520A0u ||
                        targetPc == 0x191A90u || sourcePc == 0x151D90u);
    if (traceBufram && targetPc == 0x175130u && tracedTextures < 64u)
    {
        ++tracedTextures;
        std::fprintf(stderr, "[VPN3 TEXTURE] from=%08x psm=%08x w=%u h=%u s0=%08x s2=%08x s3=%08x s4=%08x\n",
                     sourcePc, getRegU32(ctx, 4), getRegU32(ctx, 5), getRegU32(ctx, 6), getRegU32(ctx, 16),
                     getRegU32(ctx, 18), getRegU32(ctx, 19), getRegU32(ctx, 20));
    }
    if (trace)
    {
        ++traced;
        std::fprintf(stderr, "[VPN3 BUFRAM] %08x -> %08x args=%08x,%08x,%08x,%08x t=%08x,%08x,%08x,%08x\n",
                     sourcePc, targetPc, getRegU32(ctx, 4), getRegU32(ctx, 5), getRegU32(ctx, 6), getRegU32(ctx, 7),
                     getRegU32(ctx, 8), getRegU32(ctx, 9), getRegU32(ctx, 10), getRegU32(ctx, 11));
    }

    // Every inter-function transfer is also a deterministic EE safe point.
    // Backward edges inside generated functions use eeCheckpointDue(), while
    // this charge bounds straight-line call chains that have no local loop.
    if (m_eeScheduler && m_eeScheduler->checkpointDue(EeScheduler::kGuestDispatchCycles))
    {
        return false;
    }

    if (!isCall)
    {
        if (!hasFunction(targetPc))
        {
            reportMissingFunction(rdram, ctx, targetPc, sourcePc, kind, debugName);
        }

        ctx->pc = targetPc;
        return false;
    }

    uint32_t targetSlot = 0u;
    const RecompiledFunction targetFn = generatedFunctionTableSlot(targetPc, targetSlot)
                                            ? g_ps2RecompiledFunctionTable[targetSlot]
                                            : nullptr;
    if (targetFn == nullptr)
    {
        reportMissingFunction(rdram, ctx, targetPc, sourcePc, kind, debugName);

        const MissingFunctionPolicy policy = missingFunctionPolicy();

        if (policy == MissingFunctionPolicy::SkipCallDebug && isCall)
        {
            ctx->pc = fallthroughPc;
            return true;
        }

        if (policy == MissingFunctionPolicy::ContinueToTarget)
        {
            ctx->pc = targetPc;
            // if you need the app to keep open to open debug pannel change this to false
            return false;
        }

        return false;
    }

    pushDispatchPc(targetPc);
    const uint32_t entryPc = ctx->pc;
    const uint64_t checkpoint = m_eeScheduler->checkpointSequence();
    targetFn(rdram, ctx, this);
    if (traceJvsCall)
        std::fprintf(stderr, "[TC4 EE JVS] %08x <- %08x pc=%08x v0=%08x reply=%08x,%08x\n",
                     sourcePc, targetPc, ctx->pc, getRegU32(ctx, 2), jvsWord(0xbf6a80u), jvsWord(0xbf6a84u));
    if (trace)
        std::fprintf(stderr, "[VPN3 BUFRAM] %08x <- %08x pc=%08x v0=%08x\n",
                     sourcePc, targetPc, ctx->pc, getRegU32(ctx, 2));

    if (isStopRequested() || ctx->pc == 0u)
    {
        return false;
    }

    // A generated loop can yield at its entry address. Leave that PC intact
    // so the scheduler resumes the loop with its partially completed work.
    if (m_eeScheduler->checkpointSequence() != checkpoint)
        return false;

    if (ctx->pc == entryPc)
    {
        ctx->pc = fallthroughPc;
    }

    return ctx->pc == fallthroughPc;
}

void PS2Runtime::SignalException(R5900Context *ctx, PS2Exception exception)
{
    if (exception == EXCEPTION_INTEGER_OVERFLOW)
    {
        HandleIntegerOverflow(ctx);
        return;
    }

    raiseCop0Exception(ctx, static_cast<uint32_t>(exception),
                       exception == EXCEPTION_TLB_REFILL);
}

void PS2Runtime::executeVU0Microprogram(uint8_t *rdram, R5900Context *ctx, uint32_t address)
{
    (void)rdram;

    uint8_t *const vu0Code = m_memory.getVU0Code();
    uint8_t *const vu0Data = m_memory.getVU0Data();
    const uint32_t startPC = address & ~0x7u;

    if (!vu0Code || !vu0Data || startPC + 8u > PS2_VU0_CODE_SIZE)
    {
        seedVu0IdleSuccess(ctx);
        return;
    }

#ifdef PS2X_HAVE_KZVU
    static const bool compiledTc4Vu0 = std::getenv("TC4_TEST_KZVU0") != nullptr;
    if (compiledTc4Vu0)
    {
        auto &backend = compiledVu(m_memory);
        if (backend.active)
        {
            static_assert(PS2_VU0_CODE_SIZE == kKzvu0CodeSize && PS2_VU0_DATA_SIZE == kKzvu0DataSize);
            if (!backend.vu0Memory)
            {
                backend.vu0Memory = &m_memory;
                backend.savedVu0Data = vu0Data;
                std::memcpy(kzvu0DataMem(), vu0Data, PS2_VU0_DATA_SIZE);
                m_memory.m_vu0Data = kzvu0DataMem();
                std::fprintf(stderr, "[TC4 VU0] microVU enabled\n");
            }
            const uint64_t generation = m_memory.getVU0CodeGeneration();
            if (backend.vu0CodeGeneration != generation)
            {
                std::memcpy(kzvu0CodeMem(), vu0Code, PS2_VU0_CODE_SIZE);
                kzvu0MicroWritten(0u, PS2_VU0_CODE_SIZE);
                backend.vu0CodeGeneration = generation;
            }
            Kzvu0Host host{
                reinterpret_cast<uint32_t (*)[4]>(ctx->vu0_vf), ctx->vi,
                reinterpret_cast<uint32_t *>(&ctx->vu0_acc), &ctx->vu0_status,
                &ctx->vu0_mac_flags, &ctx->vu0_clip_flags, &ctx->vu0_clip_flags2,
                reinterpret_cast<uint32_t *>(&ctx->vu0_r),
                reinterpret_cast<uint32_t *>(&ctx->vu0_i), reinterpret_cast<uint32_t *>(&ctx->vu0_q)};
            const auto result = kzvu0Call(host, startPC, 4096u, ctx->vu0_fbrst);
            ctx->vu0_tpc = result.tpc;
            ctx->vu0_pc = result.tpc;
            ctx->vu0_vpu_stat = (ctx->vu0_vpu_stat & ~0xFFu) | result.vpuStat;
            return;
        }
    }
#endif

    m_vu0.reset();
    copyVu0ContextToState(ctx, m_vu0.state());
    m_vu0.execute(vu0Code, PS2_VU0_CODE_SIZE,
                  vu0Data, PS2_VU0_DATA_SIZE,
                  m_gs, &m_memory,
                  startPC, 0u, ctx->vu0_itop, 4096);
    copyVu0StateToContext(m_vu0.state(), ctx);
}

void PS2Runtime::vu0StartMicroProgram(uint8_t *rdram, R5900Context *ctx, uint32_t address)
{
    // VCALLMS and VCALLMSR both route here.
    executeVU0Microprogram(rdram, ctx, address);
}

void PS2Runtime::handleSyscall(uint8_t *rdram, R5900Context *ctx)
{
    handleSyscall(rdram, ctx, 0);
}

void PS2Runtime::handleSyscall(uint8_t *rdram, R5900Context *ctx, uint32_t encodedSyscallId)
{
    if (ctx->in_delay_slot)
    {
        throw std::runtime_error("Attempted to execute a syscall inside a branch delay slot! "
                                 "This breaks the atomic basic block model and is structurally unsupported by the emulator.");
    }

    const uint32_t syscallId = (encodedSyscallId != 0u)
                                   ? encodedSyscallId
                                   : getRegU32(ctx, 3); // $v1 / $3 is the EE kernel syscall number

    if (ps2_syscalls::dispatchNumericSyscall(syscallId, rdram, ctx, this))
    {
        return;
    }

    // God help you
    ps2_syscalls::TODO(rdram, ctx, this, encodedSyscallId);
}

void PS2Runtime::handleBreak(uint8_t *rdram, R5900Context *ctx)
{
    raiseCop0Exception(ctx, EXCEPTION_BREAKPOINT);
}

void PS2Runtime::drainCompletedDmacHandlers(uint8_t *rdram)
{
    for (uint32_t cause : m_memory.consumeCompletedDmacCauses())
    {
        ps2_syscalls::dispatchDmacHandlersForCause(rdram, this, cause);
    }
}

void PS2Runtime::handleTrap(uint8_t *rdram, R5900Context *ctx)
{
    raiseCop0Exception(ctx, EXCEPTION_TRAP);
}

void PS2Runtime::handleTLBR(uint8_t *rdram, R5900Context *ctx)
{
    uint32_t vpn = 0;
    uint32_t pfn = 0;
    uint32_t mask = 0;
    bool valid = false;

    const uint32_t index = ctx->cop0_index & 0x3Fu;
    if (!m_memory.tlbRead(index, vpn, pfn, mask, valid))
    {
        raiseCop0Exception(ctx, EXCEPTION_RESERVED_INSTRUCTION);
        return;
    }

    // Preserve low ASID bits in EntryHi.
    ctx->cop0_entryhi = (ctx->cop0_entryhi & 0x00000FFFu) | (vpn & 0xFFFFF000u);
    ctx->cop0_entrylo0 = (ctx->cop0_entrylo0 & ~0x03FFFFC2u) |
                         ((pfn & 0x000FFFFFu) << 6) |
                         (valid ? 0x2u : 0u);
    ctx->cop0_pagemask = mask & 0x01FFE000u;
}

void PS2Runtime::handleTLBWI(uint8_t *rdram, R5900Context *ctx)
{
    const uint32_t index = ctx->cop0_index & 0x3Fu;
    const uint32_t vpn = ctx->cop0_entryhi & 0xFFFFF000u;
    const uint32_t pfn = (ctx->cop0_entrylo0 >> 6) & 0x000FFFFFu;
    const uint32_t mask = ctx->cop0_pagemask & 0x01FFE000u;
    const bool valid = (ctx->cop0_entrylo0 & 0x2u) != 0u;

    if (!m_memory.tlbWrite(index, vpn, pfn, mask, valid))
    {
        raiseCop0Exception(ctx, EXCEPTION_RESERVED_INSTRUCTION);
    }
}

void PS2Runtime::handleTLBWR(uint8_t *rdram, R5900Context *ctx)
{
    const uint32_t entryCount = static_cast<uint32_t>(m_memory.tlbEntryCount());
    if (entryCount == 0)
    {
        raiseCop0Exception(ctx, EXCEPTION_RESERVED_INSTRUCTION);
        return;
    }

    const uint32_t wired = std::min(ctx->cop0_wired, entryCount - 1);
    uint32_t random = ctx->cop0_random % entryCount;
    if (random < wired)
    {
        random = wired;
    }

    const uint32_t vpn = ctx->cop0_entryhi & 0xFFFFF000u;
    const uint32_t pfn = (ctx->cop0_entrylo0 >> 6) & 0x000FFFFFu;
    const uint32_t mask = ctx->cop0_pagemask & 0x01FFE000u;
    const bool valid = (ctx->cop0_entrylo0 & 0x2u) != 0u;

    if (!m_memory.tlbWrite(random, vpn, pfn, mask, valid))
    {
        raiseCop0Exception(ctx, EXCEPTION_RESERVED_INSTRUCTION);
        return;
    }

    // Keep COP0 bookkeeping in sync with the selected slot.
    ctx->cop0_index = (ctx->cop0_index & ~0x3Fu) | (random & 0x3Fu);
    ctx->cop0_random = (random <= wired) ? (entryCount - 1) : (random - 1);
}

void PS2Runtime::handleTLBP(uint8_t *rdram, R5900Context *ctx)
{
    const int32_t index = m_memory.tlbProbe(ctx->cop0_entryhi & 0xFFFFF000u);
    if (index >= 0)
    {
        ctx->cop0_index = (ctx->cop0_index & ~0x8000003Fu) |
                          (static_cast<uint32_t>(index) & 0x3Fu);
    }
    else
    {
        // MIPS sets probe failure bit (P) in Index[31].
        ctx->cop0_index |= 0x80000000u;
    }
}

void PS2Runtime::clearLLBit(R5900Context *ctx)
{
    // LL/SC reservation is tracked separately from COP0 Status.
    ctx->llbit = 0;
    ctx->lladdr = 0;
}

uint32_t PS2Runtime::alignGuestHeapValue(uint32_t value, uint32_t alignment)
{
    if (alignment == 0)
    {
        return value;
    }

    const uint32_t mask = alignment - 1u;
    if (value > (std::numeric_limits<uint32_t>::max() - mask))
    {
        return std::numeric_limits<uint32_t>::max();
    }
    return (value + mask) & ~mask;
}

bool PS2Runtime::isGuestHeapAlignmentValid(uint32_t alignment)
{
    return alignment != 0u && (alignment & (alignment - 1u)) == 0u;
}

uint32_t PS2Runtime::normalizeGuestHeapAlignment(uint32_t alignment)
{
    if (!isGuestHeapAlignmentValid(alignment))
    {
        return kGuestHeapDefaultAlignment;
    }
    return std::max(alignment, kGuestHeapDefaultAlignment);
}

uint32_t PS2Runtime::clampGuestHeapBase(uint32_t guestBase) const
{
    uint32_t normalized = guestBase;
    if (normalized >= PS2_RAM_SIZE)
    {
        normalized &= PS2_RAM_MASK;
    }
    const uint32_t hardLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
    return std::min(normalized, hardLimit);
}

uint32_t PS2Runtime::clampGuestHeapLimit(uint32_t guestLimit) const
{
    const uint32_t hardLimit = std::min(kGuestHeapHardLimit, PS2_RAM_SIZE);
    if (guestLimit == 0u || guestLimit > hardLimit)
    {
        return hardLimit;
    }
    return guestLimit;
}

void PS2Runtime::resetGuestHeapLocked(uint32_t guestBase, uint32_t guestLimit)
{
    uint32_t base = alignGuestHeapValue(clampGuestHeapBase(guestBase), kGuestHeapDefaultAlignment);
    uint32_t limit = clampGuestHeapLimit(guestLimit);
    if (base == 0u)
    {
        const uint32_t fallbackBase = (m_guestHeapSuggestedBase != 0u) ? m_guestHeapSuggestedBase : kGuestHeapDefaultBase;
        base = alignGuestHeapValue(clampGuestHeapBase(fallbackBase), kGuestHeapDefaultAlignment);
    }

    if (limit <= base)
    {
        base = alignGuestHeapValue(clampGuestHeapBase(m_guestHeapSuggestedBase), kGuestHeapDefaultAlignment);
        limit = clampGuestHeapLimit(0u);
    }

    if (limit <= base)
    {
        base = 0u;
        limit = 0u;
    }

    m_guestHeapBlocks.clear();
    if (limit > base)
    {
        m_guestHeapBlocks.push_back({base, limit - base, true});
    }

    m_guestHeapBase = base;
    m_guestHeapEnd = base;
    m_guestHeapLimit = limit;
    m_guestHeapConfigured = true;
}

void PS2Runtime::ensureGuestHeapInitializedLocked()
{
    if (m_guestHeapConfigured)
    {
        return;
    }

    const uint32_t suggested = (m_guestHeapSuggestedBase == 0u) ? kGuestHeapDefaultBase : m_guestHeapSuggestedBase;
    resetGuestHeapLocked(suggested, clampGuestHeapLimit(0u));
}

int32_t PS2Runtime::findGuestHeapBlockIndexLocked(uint32_t guestAddr) const
{
    const uint32_t normalizedAddr = guestAddr & PS2_RAM_MASK;
    for (size_t i = 0; i < m_guestHeapBlocks.size(); ++i)
    {
        const GuestHeapBlock &block = m_guestHeapBlocks[i];
        if (!block.free && block.addr == normalizedAddr)
        {
            return static_cast<int32_t>(i);
        }
    }
    return -1;
}

uint32_t PS2Runtime::allocateGuestBlockLocked(uint32_t size, uint32_t alignment)
{
    if (size == 0u)
    {
        return 0u;
    }

    const uint32_t normalizedAlignment = normalizeGuestHeapAlignment(alignment);
    if (size > (std::numeric_limits<uint32_t>::max() - (kGuestHeapDefaultAlignment - 1u)))
    {
        return 0u;
    }

    const uint32_t allocSize = alignGuestHeapValue(size, kGuestHeapDefaultAlignment);
    if (allocSize == 0u)
    {
        return 0u;
    }

    for (size_t i = 0; i < m_guestHeapBlocks.size(); ++i)
    {
        const GuestHeapBlock block = m_guestHeapBlocks[i];
        if (!block.free)
        {
            continue;
        }

        const uint64_t blockStart = block.addr;
        const uint64_t blockEnd = blockStart + static_cast<uint64_t>(block.size);
        const uint32_t alignedAddr = alignGuestHeapValue(block.addr, normalizedAlignment);
        if (alignedAddr < block.addr)
        {
            continue;
        }

        const uint64_t alignedStart = alignedAddr;
        if (alignedStart > blockEnd)
        {
            continue;
        }

        const uint64_t allocEnd = alignedStart + static_cast<uint64_t>(allocSize);
        if (allocEnd > blockEnd)
        {
            continue;
        }

        const uint32_t prefixSize = static_cast<uint32_t>(alignedStart - blockStart);
        const uint32_t suffixSize = static_cast<uint32_t>(blockEnd - allocEnd);

        std::vector<GuestHeapBlock> replacement;
        replacement.reserve(3);
        if (prefixSize > 0u)
        {
            replacement.push_back({block.addr, prefixSize, true});
        }
        replacement.push_back({alignedAddr, allocSize, false});
        if (suffixSize > 0u)
        {
            replacement.push_back({static_cast<uint32_t>(allocEnd), suffixSize, true});
        }

        m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i));
        m_guestHeapBlocks.insert(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i),
                                 replacement.begin(),
                                 replacement.end());

        m_guestHeapEnd = std::max(m_guestHeapEnd, static_cast<uint32_t>(allocEnd));
        return alignedAddr;
    }

    return 0u;
}

void PS2Runtime::coalesceGuestHeapLocked()
{
    if (m_guestHeapBlocks.empty())
    {
        return;
    }

    size_t i = 1;
    while (i < m_guestHeapBlocks.size())
    {
        GuestHeapBlock &prev = m_guestHeapBlocks[i - 1];
        GuestHeapBlock &curr = m_guestHeapBlocks[i];
        const uint64_t prevEnd = static_cast<uint64_t>(prev.addr) + static_cast<uint64_t>(prev.size);
        if (prev.free && curr.free && prevEnd == curr.addr)
        {
            prev.size += curr.size;
            m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++i;
    }
}

void PS2Runtime::freeGuestBlockLocked(uint32_t guestAddr)
{
    const int32_t index = findGuestHeapBlockIndexLocked(guestAddr);
    if (index < 0)
    {
        return;
    }

    m_guestHeapBlocks[static_cast<size_t>(index)].free = true;
    coalesceGuestHeapLocked();
}

void PS2Runtime::configureGuestHeap(uint32_t guestBase, uint32_t guestLimit)
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    uint32_t normalizedBase = alignGuestHeapValue(clampGuestHeapBase(guestBase), kGuestHeapDefaultAlignment);
    if (normalizedBase == 0u)
    {
        normalizedBase = (m_guestHeapSuggestedBase != 0u) ? m_guestHeapSuggestedBase : kGuestHeapDefaultBase;
    }
    m_guestHeapSuggestedBase = normalizedBase;
    resetGuestHeapLocked(normalizedBase, guestLimit);
}

uint32_t PS2Runtime::guestMalloc(uint32_t size, uint32_t alignment)
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    ensureGuestHeapInitializedLocked();
    return allocateGuestBlockLocked(size, alignment);
}

uint32_t PS2Runtime::guestCalloc(uint32_t count, uint32_t size, uint32_t alignment)
{
    if (count == 0u || size == 0u)
    {
        return 0u;
    }
    if (count > (std::numeric_limits<uint32_t>::max() / size))
    {
        return 0u;
    }

    const uint32_t totalSize = count * size;
    const uint32_t guestAddr = guestMalloc(totalSize, alignment);
    if (guestAddr != 0u)
    {
        uint8_t *rdram = m_memory.getRDRAM();
        if (rdram)
        {
            uint32_t physAddr = guestAddr & PS2_RAM_MASK;
            if (physAddr + totalSize <= PS2_RAM_SIZE)
                std::memset(rdram + physAddr, 0, totalSize);
        }
    }

    return guestAddr;
}

uint32_t PS2Runtime::guestRealloc(uint32_t guestAddr, uint32_t newSize, uint32_t alignment)
{
    if (guestAddr == 0u)
    {
        return guestMalloc(newSize, alignment);
    }
    if (newSize == 0u)
    {
        guestFree(guestAddr);
        return 0u;
    }

    if (newSize > (std::numeric_limits<uint32_t>::max() - (kGuestHeapDefaultAlignment - 1u)))
    {
        return 0u;
    }

    const uint32_t normalizedAlignment = normalizeGuestHeapAlignment(alignment);
    const uint32_t requestedSize = alignGuestHeapValue(newSize, kGuestHeapDefaultAlignment);

    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    ensureGuestHeapInitializedLocked();

    const int32_t index = findGuestHeapBlockIndexLocked(guestAddr);
    if (index < 0)
    {
        return 0u;
    }

    const size_t blockIndex = static_cast<size_t>(index);
    const uint32_t oldAddr = m_guestHeapBlocks[blockIndex].addr;
    const uint32_t oldSize = m_guestHeapBlocks[blockIndex].size;

    if (requestedSize <= oldSize)
    {
        if (requestedSize < oldSize)
        {
            const uint32_t tailAddr = oldAddr + requestedSize;
            const uint32_t tailSize = oldSize - requestedSize;
            m_guestHeapBlocks[blockIndex].size = requestedSize;
            m_guestHeapBlocks.insert(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(blockIndex + 1u),
                                     GuestHeapBlock{tailAddr, tailSize, true});
            coalesceGuestHeapLocked();
        }
        return oldAddr;
    }

    if (blockIndex + 1u < m_guestHeapBlocks.size())
    {
        GuestHeapBlock &next = m_guestHeapBlocks[blockIndex + 1u];
        const uint64_t blockEnd = static_cast<uint64_t>(m_guestHeapBlocks[blockIndex].addr) +
                                  static_cast<uint64_t>(m_guestHeapBlocks[blockIndex].size);
        if (next.free && blockEnd == next.addr)
        {
            const uint64_t combined = static_cast<uint64_t>(m_guestHeapBlocks[blockIndex].size) +
                                      static_cast<uint64_t>(next.size);
            if (combined >= requestedSize)
            {
                const uint32_t extraNeeded = requestedSize - m_guestHeapBlocks[blockIndex].size;
                m_guestHeapBlocks[blockIndex].size = requestedSize;
                if (next.size == extraNeeded)
                {
                    m_guestHeapBlocks.erase(m_guestHeapBlocks.begin() + static_cast<std::ptrdiff_t>(blockIndex + 1u));
                }
                else
                {
                    next.addr += extraNeeded;
                    next.size -= extraNeeded;
                }
                m_guestHeapEnd = std::max(m_guestHeapEnd, oldAddr + requestedSize);
                return oldAddr;
            }
        }
    }

    const uint32_t newAddr = allocateGuestBlockLocked(newSize, normalizedAlignment);
    if (newAddr == 0u)
    {
        return 0u;
    }

    uint8_t *rdram = m_memory.getRDRAM();
    if (rdram)
    {
        const uint32_t copyBytes = std::min(oldSize, newSize);
        uint32_t dstPhys = newAddr & PS2_RAM_MASK;
        uint32_t srcPhys = oldAddr & PS2_RAM_MASK;
        if (dstPhys + copyBytes <= PS2_RAM_SIZE && srcPhys + copyBytes <= PS2_RAM_SIZE)
            std::memmove(rdram + dstPhys, rdram + srcPhys, copyBytes);
    }

    freeGuestBlockLocked(oldAddr);
    return newAddr;
}

void PS2Runtime::guestFree(uint32_t guestAddr)
{
    if (guestAddr == 0u)
    {
        return;
    }

    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    ensureGuestHeapInitializedLocked();
    freeGuestBlockLocked(guestAddr);
}

uint32_t PS2Runtime::guestHeapBase() const
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    return m_guestHeapConfigured ? m_guestHeapBase : m_guestHeapSuggestedBase;
}

uint32_t PS2Runtime::guestHeapEnd() const
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    return m_guestHeapConfigured ? m_guestHeapEnd : m_guestHeapSuggestedBase;
}

uint32_t PS2Runtime::guestHeapLimit() const
{
    std::lock_guard<std::mutex> lock(m_guestHeapMutex);
    return m_guestHeapConfigured ? m_guestHeapLimit : m_guestHeapSuggestedBase;
}

uint32_t PS2Runtime::reserveAsyncCallbackStack(uint32_t size, uint32_t alignment)
{
    if (size == 0u)
    {
        return 0u;
    }

    const uint32_t normalizedAlignment = normalizeGuestHeapAlignment(alignment);
    const uint32_t allocSize = alignGuestHeapValue(size, kGuestHeapDefaultAlignment);
    if (allocSize == 0u)
    {
        return 0u;
    }

    std::lock_guard<std::mutex> lock(m_asyncCallbackStackMutex);
    uint32_t top = m_asyncCallbackStackTop;
    if (top > PS2_RAM_SIZE)
    {
        top = PS2_RAM_SIZE;
    }
    top &= ~(kGuestHeapDefaultAlignment - 1u);

    if (top <= allocSize)
    {
        return 0u;
    }

    uint32_t base = top - allocSize;
    base &= ~(normalizedAlignment - 1u);
    if (base < m_asyncCallbackStackFloor || base >= top)
    {
        return 0u;
    }

    m_asyncCallbackStackTop = base;
    return top - 0x10u;
}

void PS2Runtime::excludeAsyncCallbackStackRange(uint32_t base, uint32_t end)
{
    std::lock_guard<std::mutex> lock(m_asyncCallbackStackMutex);
    if (end <= m_asyncCallbackStackFloor || base >= m_asyncCallbackStackTop)
    {
        return;
    }
    if (base < m_asyncCallbackStackFloor)
    {
        std::cerr << "[runtime] stack range 0x" << std::hex << base << "-0x" << end
                  << " covers the async callback stack area starting at 0x" << m_asyncCallbackStackFloor
                  << std::dec << "; callbacks may corrupt it" << std::endl;
        return;
    }
    m_asyncCallbackStackTop = base & ~(kGuestHeapDefaultAlignment - 1u);
}

uint8_t PS2Runtime::Load8(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read8(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return 0;
    }
}

uint16_t PS2Runtime::Load16(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read16(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return 0;
    }
}

uint32_t PS2Runtime::Load32(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read32(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return 0;
    }
}

uint64_t PS2Runtime::Load64(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read64(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return 0;
    }
}

__m128i PS2Runtime::Load128(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr)
{
    try
    {
        return m_memory.read128(vaddr);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_LOAD);
        return _mm_setzero_si128();
    }
}

void PS2Runtime::Store8(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, uint8_t value)
{
    ps2TraceGuestWrite(rdram, vaddr, 1u, value, 0u, "WRITE8", ctx);
    try
    {
        m_memory.write8(vaddr, value);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::Store16(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, uint16_t value)
{
    ps2TraceGuestWrite(rdram, vaddr, 2u, value, 0u, "WRITE16", ctx);
    try
    {
        m_memory.write16(vaddr, value);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::Store32(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, uint32_t value)
{
    ps2TraceGuestWrite(rdram, vaddr, 4u, value, 0u, "WRITE32", ctx);
    try
    {
        m_memory.write32(vaddr, value);
        drainCompletedDmacHandlers(rdram);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::Store64(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, uint64_t value)
{
    ps2TraceGuestWrite(rdram, vaddr, 8u, value, 0u, "WRITE64", ctx);
    try
    {
        m_memory.write64(vaddr, value);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::Store128(uint8_t *rdram, R5900Context *ctx, uint32_t vaddr, __m128i value)
{
    alignas(16) uint64_t _parts[2];
    _mm_storeu_si128(reinterpret_cast<__m128i *>(_parts), value);
    ps2TraceGuestWrite(rdram, vaddr, 16u, _parts[0], _parts[1], "WRITE128", ctx);
    try
    {
        m_memory.write128(vaddr, value);
    }
    catch (const std::exception &)
    {
        SignalException(ctx, EXCEPTION_ADDRESS_ERROR_STORE);
    }
}

void PS2Runtime::kickGifDmaChainFromMMIO(uint8_t *rdram,
                                         R5900Context *ctx,
                                         uint32_t dPcrValue,
                                         uint32_t dStatValue,
                                         uint32_t tadr,
                                         uint32_t chcr)
{
    constexpr uint32_t D_PCR = 0x1000E020u;
    constexpr uint32_t D_STAT = 0x1000E010u;
    constexpr uint32_t GIF_TADR = 0x1000A030u;
    constexpr uint32_t GIF_CHCR = 0x1000A000u;

    ps2TraceGuestWrite(rdram, D_PCR, 4u, dPcrValue, 0u, "WRITE32", ctx);
    m_memory.writeIORegister(D_PCR, dPcrValue);
    ps2TraceGuestWrite(rdram, D_STAT, 4u, dStatValue, 0u, "WRITE32", ctx);
    m_memory.writeIORegister(D_STAT, dStatValue);
    ps2TraceGuestWrite(rdram, GIF_TADR, 4u, tadr, 0u, "WRITE32", ctx);
    m_memory.writeIORegister(GIF_TADR, tadr);
    ps2TraceGuestWrite(rdram, GIF_CHCR, 4u, chcr, 0u, "WRITE32", ctx);
    if (m_memory.tryProcessNativeGifImageUploadChain(m_gs, tadr, chcr))
    {
        drainCompletedDmacHandlers(rdram);
        return;
    }
    if (m_memory.tryProcessNativeGifPackedChain(m_gs, tadr, chcr))
    {
        drainCompletedDmacHandlers(rdram);
        return;
    }
    m_memory.writeIORegister(GIF_CHCR, chcr);
    m_memory.processPendingTransfers();
    drainCompletedDmacHandlers(rdram);
}

void PS2Runtime::requestStop()
{
    m_stopRequested.store(true, std::memory_order_relaxed);
    if (m_eeScheduler)
    {
        m_eeScheduler->requestStop();
    }
}

bool PS2Runtime::isStopRequested() const
{
    return m_stopRequested.load(std::memory_order_relaxed);
}

EeScheduler &PS2Runtime::eeScheduler()
{
    return *m_eeScheduler;
}

const EeScheduler &PS2Runtime::eeScheduler() const
{
    return *m_eeScheduler;
}

void PS2Runtime::postEeEvent(EeEvent event)
{
    m_eeScheduler->postEvent(event);
}

bool PS2Runtime::eeCheckpointDue(uint32_t cycles) noexcept
{
    const bool due = m_eeScheduler->checkpointDue(cycles);

    // nlObjPutModifyParam deliberately spins on a nonpositive strip length.
    // The alpha-only caller can finish without modifying the rejected strip.
    static const bool vpn3Arcade = std::getenv("VPN3_PLAY") && !std::getenv("TC4_SUPER_SYSTEM256");
    if (due && vpn3Arcade)
    {
        auto* context = m_eeScheduler->currentContext();
        if (context && context->pc == 0x1765D0u)
        {
            constexpr uint32_t savedRaOffset = 112u;
            const uint32_t stack = getRegU32(context, 29) & PS2_RAM_MASK;
            const uint8_t *ram = m_memory.getRDRAM();
            if (stack <= PS2_RAM_SIZE - savedRaOffset - sizeof(uint32_t) &&
                readVpn3Word(ram, stack + savedRaOffset) == 0x1748DCu &&
                readVpn3Word(ram, 0x1765D0u) == 0x1000FFFFu)
            {
                static bool reported = false;
                if (!reported)
                {
                    std::fprintf(stderr, "[VPN3 MODEL] skipped invalid alpha strip at %08x (length %08x)\n",
                                 getRegU32(context, 16), getRegU32(context, 3));
                    reported = true;
                }
                context->pc = 0x176648u;
            }
        }
    }

    static const bool traceModel = std::getenv("VPN3_TRACE_MODEL") != nullptr;
    static bool modelReported = false;
    if (traceModel && !modelReported)
    {
        const auto *context = m_eeScheduler->currentContext();
        if (context && context->pc == 0x1765D0u)
        {
            const uint32_t chunk = getRegU32(context, 16) & PS2_RAM_MASK;
            const uint32_t end = getRegU32(context, 19) & PS2_RAM_MASK;
            uint32_t fields[8]{};
            if (chunk <= PS2_RAM_SIZE - sizeof(fields))
                std::memcpy(fields, m_memory.getRDRAM() + chunk, sizeof(fields));
            const uint32_t sp = getRegU32(context, 29) & PS2_RAM_MASK;
            uint32_t caller = 0u;
            if (sp + 112u <= PS2_RAM_SIZE - sizeof(caller))
                std::memcpy(&caller, m_memory.getRDRAM() + sp + 112u, sizeof(caller));
            std::fprintf(stderr, "[VPN3 MODEL] guest stopped at empty strip: caller=%08x addr=%08x end=%08x "
                         "register=%08x words=%08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
                         caller, chunk, end, getRegU32(context, 3), fields[0], fields[1], fields[2], fields[3],
                         fields[4], fields[5], fields[6], fields[7]);
            modelReported = true;
        }
    }
    return due;
}

[[noreturn]] void PS2Runtime::eeWaitVSyncTicks(uint32_t ticks, uint32_t resumePc)
{
    const uint64_t currentTick = m_eeScheduler->currentVSyncTick();
    const uint64_t waitTicks = std::max<uint64_t>(1u, ticks);
    m_eeScheduler->waitVSync(currentTick + waitTicks - 1u,
                             0,
                             [resumePc](R5900Context &context)
                             {
                                 context.pc = resumePc;
                             });
}

void PS2Runtime::addEeExitHandler(int threadId, uint32_t function, uint32_t argument)
{
    std::lock_guard lock(m_eeKernelStateMutex);
    m_eeExitHandlers[threadId].push_back({function, argument});
}

std::vector<PS2Runtime::EeExitHandlerRegistration> PS2Runtime::takeEeExitHandlers(int threadId)
{
    std::lock_guard lock(m_eeKernelStateMutex);
    auto it = m_eeExitHandlers.find(threadId);
    if (it == m_eeExitHandlers.end())
    {
        return {};
    }
    auto handlers = std::move(it->second);
    m_eeExitHandlers.erase(it);
    return handlers;
}

void PS2Runtime::removeEeExitHandlers(int threadId)
{
    std::lock_guard lock(m_eeKernelStateMutex);
    m_eeExitHandlers.erase(threadId);
}

bool PS2Runtime::findEeSyscallOverride(uint32_t syscallNumber, uint32_t &handler) const
{
    std::lock_guard lock(m_eeKernelStateMutex);
    const auto it = m_eeSyscallOverrides.find(syscallNumber);
    if (it == m_eeSyscallOverrides.end())
    {
        return false;
    }
    handler = it->second;
    return true;
}

void PS2Runtime::setEeSyscallOverride(uint8_t *rdram, uint32_t syscallNumber, uint32_t handler)
{
    constexpr uint32_t kTableBase = 0x80011F80u & 0x1FFFFFFFu;
    constexpr uint32_t kMirrorLimit = 0x00080000u;
    const int64_t offset = static_cast<int64_t>(static_cast<int32_t>(syscallNumber)) * 4;
    const int64_t address = static_cast<int64_t>(kTableBase) + offset;

    std::lock_guard lock(m_eeKernelStateMutex);
    if (handler == 0u)
    {
        m_eeSyscallOverrides.erase(syscallNumber);
    }
    else
    {
        m_eeSyscallOverrides[syscallNumber] = handler;
    }
    if (!rdram || address < 0 || address + 4 > kMirrorLimit)
    {
        return;
    }
    const uint32_t guestAddress = static_cast<uint32_t>(address);
    std::memcpy(rdram + guestAddress, &handler, sizeof(handler));
    if (handler == 0u)
    {
        m_eeSyscallMirrorAddresses.erase(guestAddress);
    }
    else
    {
        m_eeSyscallMirrorAddresses.insert(guestAddress);
    }
}

void PS2Runtime::initializeEeKernelState(uint8_t *rdram)
{
    if (!rdram)
    {
        return;
    }
    constexpr uint32_t kTableGuestBase = 0x80011F80u;
    constexpr uint32_t kTableBase = kTableGuestBase & 0x1FFFFFFFu;
    constexpr uint32_t kMirrorLimit = 0x00080000u;
    constexpr uint32_t kProbeBase = 0x000002F0u;

    std::lock_guard lock(m_eeKernelStateMutex);
    for (const uint32_t address : m_eeSyscallMirrorAddresses)
    {
        const uint32_t zero = 0u;
        std::memcpy(rdram + address, &zero, sizeof(zero));
    }
    m_eeSyscallMirrorAddresses.clear();
    const uint32_t high = kTableGuestBase >> 16;
    const uint32_t low = kTableGuestBase & 0xFFFFu;
    std::memcpy(rdram + kProbeBase, &high, sizeof(high));
    std::memcpy(rdram + kProbeBase + 8u, &low, sizeof(low));
    m_eeSyscallMirrorAddresses.insert(kProbeBase);
    m_eeSyscallMirrorAddresses.insert(kProbeBase + 8u);

    for (const auto &[syscallNumber, handler] : m_eeSyscallOverrides)
    {
        const int64_t offset = static_cast<int64_t>(static_cast<int32_t>(syscallNumber)) * 4;
        const int64_t address = static_cast<int64_t>(kTableBase) + offset;
        if (address < 0 || address + 4 > kMirrorLimit)
        {
            continue;
        }
        const uint32_t guestAddress = static_cast<uint32_t>(address);
        std::memcpy(rdram + guestAddress, &handler, sizeof(handler));
        m_eeSyscallMirrorAddresses.insert(guestAddress);
    }
}

void PS2Runtime::HandleIntegerOverflow(R5900Context *ctx)
{
    raiseCop0Exception(ctx, EXCEPTION_INTEGER_OVERFLOW);
}

// A49 saves 20 rows per ranking but only copies the top ten back on
// boot. Complete the other half once, before the attract loop. Never
// replace live scores or copy data outside the two fixed ranking arrays.
static void tc4RestoreRankingRows(uint8_t *ram)
{
#ifdef _WIN32
    const auto *path = ::_wgetenv(L"VPN3_ARCADE_SRAM");
#else
    const auto *path = std::getenv("VPN3_ARCADE_SRAM");
#endif
    if (!path || !*path) return;
    std::ifstream input(std::filesystem::path(path), std::ios::binary);
    std::array<uint8_t, 0xC80> banks;
    if (!input || input.seekg(0, std::ios::end).tellg() != 0x8000 ||
        !input.seekg(0).read(reinterpret_cast<char *>(banks.data()), banks.size()))
        return;
    constexpr unsigned row = 24, half = 10 * row, table = 2 * half;
    static_assert(0xC42AA0u + table * 2 <= PS2_RAM_SIZE);
    for (unsigned index = 0; index < 2; ++index)
    {
        auto *live = ram + 0xC42AA0u + index * table;
        const auto *saved = banks.data() + 0x250 + index * table;
        // Require agreement with both the arcade's restored top ten and
        // its redundant backup. A cabinet reset must remain effective.
        if (std::memcmp(saved, saved + 0x640, table) ||
            std::memcmp(live, saved, half) ||
            !std::memcmp(live + half, saved + half, half))
            continue;
        bool valid = true;
        for (unsigned n = 10; n < 20; ++n)
        {
            const unsigned pos = n * row;
            if (readVpn3Word(live, pos) != (20 - n) * 50000u ||
                readVpn3Word(saved, pos) > readVpn3Word(saved, pos - row) ||
                readVpn3Word(saved, pos) == 0)
                valid = false;
            for (unsigned name = 16; name < 24; ++name)
                if (saved[pos + name] > 31) valid = false;
        }
        if (valid)
        {
            std::memcpy(live + half, saved + half, half);
            std::fprintf(stderr, "[TC4 rankings] Restored rows 11-20 for table %u\n", index);
        }
    }
}

void PS2Runtime::updateVpn3SmokeInput(const uint8_t *rdram, uint64_t frame)
{
#ifdef PS2X_HAVE_KZGS
    ps2x::hardware_gs::vsync(m_memory.gs());
#endif
    static const bool tc4Cabinet = std::getenv("TC4_SUPER_SYSTEM256") != nullptr;
    if (tc4Cabinet)
    {
        if (frame == 600 && rdram)
            tc4RestoreRankingRows(const_cast<uint8_t *>(rdram));
        const uint32_t campaignState = rdram ? readVpn3Word(rdram, 0x5ACD1Cu) : 0u;
        const bool validCampaign = campaignState >= 0x100000u && campaignState <= PS2_RAM_SIZE - 0x227Cu;
        std::array<uint32_t, 3> stage{};
        if (validCampaign)
            std::memcpy(stage.data(), rdram + campaignState + 0x2260u, sizeof(stage));
        // Results scripts retain the preceding camera's stage tuple.
        const unsigned sectionId = validCampaign ? readVpn3Word(rdram, campaignState + 0x2278u) : 0;
        const bool showingResults=validCampaign && readVpn3Word(rdram, campaignState + 0x21f0u)==0x282470u &&
            ((stage == std::array<uint32_t,3>{1,0,1} && sectionId==5) ||
             (stage == std::array<uint32_t,3>{1,3,1} && (sectionId==14 || sectionId==15)) ||
             (stage == std::array<uint32_t,3>{2,3,1} && (sectionId==23 || sectionId==24)) ||
             (stage == std::array<uint32_t,3>{3,3,2} && (sectionId==36 || sectionId==37)));
        // The last section before each new camera is the actual tally.
        // Earlier sections (including stage movies) and the next camera can
        // share these counters. Keep the existing gameplay/input gate separate.
        const bool tally = validCampaign && readVpn3Word(rdram, campaignState + 0x21f0u)==0x282470u &&
            tc4::resultsAudio(stage[0], stage[1], stage[2], sectionId);
        tc4SetResultsAudio(tally);
        tc4_street_textures::setStreetScene(stage == std::array<uint32_t, 3>{1, 3, 1});
        if (rdram) {
            const int requested = chapterRequest.exchange(0);
            const auto current=tc4chapter(const_cast<unsigned char*>(rdram),unsigned(frame),
                                          chapterCurtain.load() ? requested : 0);
            // During the solo intro the menu can queue a destination, but
            // the guest may only switch once its play command is waiting.
            if (current == -2 && requested && chapterCurtain.load() == requested)
                chapterRequest.store(requested);
            chapterStatus.store(current);
            static unsigned stableFrames = 0;
            const int target = chapterCurtain.load();
            if (!target || current != target)
                stableFrames = 0;
            else if (++stableFrames == 12)
                chapterSettled.store(true);
            const bool playing=validCampaign && readVpn3Word(rdram,campaignState+0x21f0)==0x282470 &&
                tc4::playable(stage[0],stage[1],stage[2],sectionId) && !showingResults;
            tc4Playing.store(playing);
            static tc4::CampaignInput campaignInput;
            const bool shot=campaignInput.tick(const_cast<unsigned char*>(rdram),
                validCampaign?campaignState:0,current,tc4NextWeapon.exchange(false) && playing);
            static const bool local=std::getenv("TC4_LINK_LOCAL")!=nullptr;
            static const unsigned seat=std::getenv("TC4_LINK_SIDE") && *std::getenv("TC4_LINK_SIDE")=='2';
            unsigned sample=0;
            if(playing){
                const unsigned slot=readVpn3Word(rdram,campaignState+0x1d4);
                if(slot<4)sample=vpn3::cabinetSample(slot,readVpn3Word(rdram,campaignState+0x1b4+slot*4),
                                                   readVpn3Word(rdram,campaignState+0x44));
            }
            vpn3::telemetry[seat].store(sample);
            if(local){
                const unsigned other=tc4PeerTelemetry(sample);
                if(!seat)vpn3::telemetry[1].store(other);
            }
            if(shot)vpn3::cabinetShots[seat].fetch_add(1,std::memory_order_relaxed);
            if(local){
                const unsigned peerShots=tc4ShotEvent(shot);
                if(!seat)vpn3::cabinetShots[1].store(peerShots,std::memory_order_relaxed);
            }
            // Only touch the solo player on the EE thread, at a verified play
            // barrier. Loading, cutscenes, Continue and both Link peers own their state.
            static const bool soloSession=std::getenv("TC4_LINK_ID")==nullptr;
            static unsigned reserve=0;
            if(!validCampaign || !soloSession){
                tc4Practice.store(false);
                tc4PracticeAmmo.store(false);
            } else if(tc4PracticeAmmo.load() && playing) {
                const auto changed=tc4::refillPracticeAmmo(const_cast<unsigned char*>(rdram)+campaignState);
                static const bool traceAmmo=std::getenv("TC4_TEST_AMMO")!=nullptr;
                if(traceAmmo && changed)std::fprintf(stderr,"[TC4 practice] ammo mask=%x frame=%llu\n",changed,(unsigned long long)frame);
            }
            if(!tc4Practice.load())reserve=0;
            else if(playing) {
                unsigned lives=readVpn3Word(rdram,campaignState+0x44);
                if(lives>=1 && lives<=9) {
                    if(!reserve)std::fprintf(stderr,"[TC4 practice] active chapter=%d frame=%llu\n",current,(unsigned long long)frame);
                    if(lives>reserve)reserve=lives;
                    if(reserve<3)reserve=3;
                    if(lives<reserve) {
                        std::memcpy(const_cast<unsigned char*>(rdram)+campaignState+0x44,&reserve,sizeof(reserve));
                        std::fprintf(stderr,"[TC4 practice] refill %u -> %u frame=%llu\n",lives,reserve,(unsigned long long)frame);
                    }
                }
            }
        }

#ifdef PS2X_HAVE_KZGS
        if (tc4Service()) tc4CabinetTextPresent();
#endif
        tc4wide::tick.store(frame);
        tc4wide::Media screen=tc4wide::Media::none;
        if(validCampaign && stage==std::array<uint32_t,3>{1,0,0}) {
            const auto part=readVpn3Word(rdram,campaignState+0x2278u);
            if(part==1) screen=tc4wide::Media::tutorial;
            if(part==3) screen=tc4wide::Media::airport;
        }
        if(tc4wide::media.exchange(screen)!=screen && tc4wide::requested.load())
            std::fprintf(stderr,"[TC4 media] frame=%llu part=%d\n",(unsigned long long)frame,int(screen));
        if(tc4wide::active.load() && (!validCampaign || !tc4wide::gameView(stage[0],stage[1],stage[2]) ||
                frame > tc4wide::cameraFrame.load()+6)) {
            tc4wide::setActive(false);
        }
        vpn3::lightgunAspectWidth().store(tc4wide::wideOutput()?tc4wide::presentationRatio():4);

        static const uint64_t coinTick = []
        {
            const char *tick = std::getenv("VPN3_HIDDEN_PROBE") ? std::getenv("TC4_TEST_COIN_TICK") : nullptr;
            return tick ? std::strtoull(tick, nullptr, 10) : 0ull;
        }();
        if (coinTick == 0u) {
            tc4SampleGun(rdram);
            return;
        }
        static const uint64_t matrixFrame = []
        {
            const char *tick = std::getenv("TC4_TEST_CAPTURE_GIF");
            return tick ? std::strtoull(tick, nullptr, 10) : 0ull;
        }();
        if (matrixFrame == frame && rdram)
        {
            if (FILE *file = std::fopen("world-matrices.bin", "wb"))
            {
                std::fwrite(rdram + 0xA2D380u, 1, 0x1600u, file);
                std::fwrite(rdram + 0x5AC970u, 1, 0x200u, file);
                std::fclose(file);
            }
        }
        static const bool traceCabinetMemory = std::getenv("TC4_TEST_CABINET_MEMORY") != nullptr;
        if (traceCabinetMemory && rdram && frame >= coinTick - 1u)
        {
            const uint64_t relativeFrame = frame - (coinTick - 1u);
            if (relativeFrame == 0u || relativeFrame == 2u || relativeFrame == 5u ||
                relativeFrame == 20u || relativeFrame == 88u || relativeFrame == 94u ||
                relativeFrame == 102u || relativeFrame == 110u)
            {
                const std::string name = "cabinet-" + std::to_string(relativeFrame) + ".bin";
                if (FILE *file = std::fopen(name.c_str(), "wb"))
                {
                    // This starts at the end of code and includes game state, not the disk or BIOS.
                    std::fwrite(rdram + 0x390000u, 1, 0x7C0000u, file);
                    std::fclose(file);
                }
            }
        }
        static const bool testCampaign = std::getenv("TC4_TEST_CAMPAIGN") != nullptr;
        const uint64_t age = frame >= coinTick ? frame - coinTick : 0u;
        uint32_t section = 0u;
        if (testCampaign && rdram)
        {
            // xjsr_get_section_counter reads the progress within the stage.
            if (validCampaign)
                section = readVpn3Word(rdram, campaignState + 0x2278u);
            static std::array<uint32_t, 3> lastStage{};
            static uint32_t lastSection = 0u;
            static const bool captureGraphics = std::getenv("VPN3_HIDDEN_PROBE") &&
                                                std::getenv("TC4_TEST_CAPTURE_STREET_GIF");
            if (captureGraphics)
            {
                static uint64_t phaseStart = 0;
                if (stage != lastStage || section != lastSection)
                    phaseStart = frame;
                const uint64_t offset = frame - phaseStart;
                const bool capture =
                    (stage == std::array<uint32_t, 3>{1, 2, 1} && section == 10 && (offset == 30 || offset == 62)) ||
                    (stage == std::array<uint32_t, 3>{1, 3, 0} && section == 12 && (offset == 3 || offset == 20)) ||
                    (stage == std::array<uint32_t, 3>{1, 3, 1} && section == 13 &&
                     (offset == 80 || offset == 378 || offset == 393 || offset == 415));
                tc4_gif_capture::setFrame(frame, capture);
                const bool uploadWindow = stage[0] == 1u &&
                    ((stage[1] == 2u && section >= 11u) ||
                     (stage[1] == 3u && (section == 12u || (section == 13u && offset <= 550u))));
                tc4_gif_capture::setUploadFrame(uploadWindow ? frame : 0u);
            }
            if (stage != lastStage || section != lastSection)
            {
                std::fprintf(stderr, "[TC4 QA] frame %llu campaign %u/%u/%u section %u (state %08x)\n",
                             static_cast<unsigned long long>(frame), stage[0], stage[1], stage[2], section, campaignState);
                lastStage = stage;
                lastSection = section;
            }
        }
        const bool insert = frame == coinTick;
        if (insert)
            std::fprintf(stderr, "[TC4 QA] coin and start sequence at frame %llu\n",
                         static_cast<unsigned long long>(frame));

        bool start = age >= 90u && age < 1400u && age % 60u < 12u;
        bool pedal = age >= 180u && age % 180u < 130u;
        bool fire = pedal && frame % 12u < 5u;
        bool onScreen = true;
        vpn3::Point target{age < 1400u ? (std::getenv("TC4_LINK_TEST") ? (*std::getenv("TC4_LINK_SIDE") == '2' ? 0.27 : 0.75) : 0.22) : 0.18 + 0.64 * (age % 120u) / 119.0, 0.48};
        static const bool testCombat = std::getenv("TC4_TEST_COMBAT_AIM") != nullptr;
        if ((testCombat || testCampaign) && age >= 1400u)
        {
            // These positions cover the first wave in the terminal.
            static constexpr std::array<vpn3::Point, 10> targets{{
                {0.43, 0.60}, {0.28, 0.24}, {0.66, 0.27}, {0.66, 0.49}, {0.28, 0.49},
                {0.43, 0.67}, {0.66, 0.64}, {0.34, 0.32}, {0.60, 0.30}, {0.51, 0.46}}};
            target = targets[(frame / 12u) % targets.size()];
        }
        if (testCampaign && age >= 2200u)
        {
            // Alternate common enemy positions in the second wave with a sweep of the full viewport.
            static constexpr std::array<vpn3::Point, 8> targets{{
                {0.08, 0.42}, {0.17, 0.38}, {0.46, 0.33}, {0.47, 0.50},
                {0.34, 0.35}, {0.61, 0.54}, {0.19, 0.59}, {0.47, 0.66}}};
            const uint64_t shot = (age - 2200u) / 8u;
            if (shot % 2u == 0u && stage[0] <= 1u && stage[1] == 0u)
                target = targets[(shot / 2u) % targets.size()];
            else
            {
                const uint64_t cell = (shot * 31u) % 120u;
                target = {(static_cast<double>(cell % 12u) + 0.5) / 12.0,
                          (static_cast<double>(cell / 12u) + 0.5) / 10.0};
            }
            pedal = age % 120u < 88u;
            fire = pedal && (age - 2200u) % 8u < 4u;
            // Accept the game's ordinary Continue prompt using credits reserved on insertion.
            start = age % 180u < 14u;

            // A hidden probe can aim at targets observed in its frame captures.
            static const char *aimFile = std::getenv("TC4_TEST_CAMPAIGN_AIM_FILE");
            static std::vector<vpn3::Point> observedTargets;
            static std::string aimMode;
            static bool switchWeapon = false;
            if (aimFile && age % 30u == 0u)
            {
                std::ifstream input(aimFile);
                std::string mode;
                if (input.peek() == '!' && input >> mode)
                {
                    // A change of combat mode requests one native weapon cycle in cover.
                    if (mode == "!burst" && aimMode != mode)
                        switchWeapon = true;
                }
                aimMode = std::move(mode);
                std::vector<vpn3::Point> updated;
                vpn3::Point point{};
                while (updated.size() < 32u && input >> point.x >> point.y)
                {
                    // Out-of-bounds horizontal points exercise the cabinet's
                    // native multi-screen controls by aiming off-screen.
                    if (point.x >= -1.0 && point.x <= 2.0 && point.y >= 0.0 && point.y <= 1.0)
                        updated.push_back(point);
                }
                observedTargets = std::move(updated);
            }
            if (!observedTargets.empty())
                target = observedTargets[shot % observedTargets.size()];
            if (stage[0] != 0u && switchWeapon && age % 120u >= 98u && age % 120u < 110u)
            {
                fire = age % 120u < 105u;
                if (!fire)
                    switchWeapon = false;
            }
            if (aimMode == "!burst" && pedal)
            {
                // Long pulls exercise the original automatic fire and still leave a release for handguns.
                fire = age % 40u < 29u;
                if (!observedTargets.empty())
                    target = observedTargets[(age / 14u) % observedTargets.size()];
            }
            if (stage[0] == 0u)
            {
                target = {std::getenv("TC4_LINK_TEST") ? (*std::getenv("TC4_LINK_SIDE") == '2' ? 0.27 : 0.75) : 0.22, 0.48};
                if(tc4wide::menu() && std::getenv("TC4_TEST_SOLO_CAPTION"))
                    target = {0.35, 0.535};
                switchWeapon = false;
            }
            onScreen = target.x >= 0.0 && target.x <= 1.0;
            fire = fire && onScreen;
        }
        // Add occasional credits through JVS. The game can cap stored credits
        // even when the cabinet accepted every coin in the opening burst.
        const bool refill = testCampaign && age >= 2200u && age % 1200u == 0u;
        const unsigned coins = tc4FreePlay() ? 0u : insert ? 4u : refill ? 1u : 0u;
        if (testCampaign && stage[0] == 0u && tc4FreePlay())
        {
            // A49 prompts for the pedal in Free Play. Press it alone
            // before selecting a mode to avoid the calibration shortcut.
            pedal = age >= 110u && age < 135u;
            fire = age >= 235u && age % 30u < 5u;
        }
        else if (testCampaign && stage[0] == 0u && (start || coins != 0u))
        {
            // Trigger and pedal held during credit insertion enter calibration.
            // Release both while starting or refilling credits from the title.
            fire = false;
            pedal = false;
        }
        vpn3::Aim probe{{},target,0,0,onScreen};
        static const bool checkAim=std::getenv("TC4_TEST_SCREEN_AIM")!=nullptr;
        if(checkAim && frame>=4300 && tc4wide::active.load() && onScreen){
            probe=tc4wide::sample(target,{0,0,1,1},{},{},true);
            if(fire && frame%8==4)
                std::fprintf(stderr,"[TC4 aim] frame=%llu x=%.5f y=%.5f guest=%.5f,%.5f on=%d\n",(unsigned long long)frame,target.x,target.y,probe.normalized.x,probe.normalized.y,probe.on_screen);
        }
        auto gun = tc4Gun(probe, fire, start, pedal);
        if (tc4Service() && testCampaign)
            gun.buttons = tc4ServiceKeys(false, frame >= 1550 && frame < 1560,
                                         frame >= 1900 && frame < 1910);
        tc4PublishGun(gun);
        tc4SampleGun(rdram);
        m_iopSubsystem->setArcadeControls({gun}, coins);
        return;
    }
    refreshVpn3StreamVolume(m_memory.getRDRAM(), vpn3Music);
    refreshVpn3StreamVolume(m_memory.getRDRAM(), vpn3Voice);
    static const bool enabled = std::getenv("VPN3_HIDDEN_PROBE") && std::getenv("VPN3_SMOKE_PLAY");
    static const bool live = std::getenv("VPN3_PLAY") && !std::getenv("VPN3_HIDDEN_PROBE");
    const bool practice = vpn3PracticeChapter() != 0;
    if ((!enabled && !live && !practice) || !rdram)
        return;
    static const bool freePlay = practice || std::getenv("VPN3_FREE_PLAY") != nullptr;
    if (freePlay)
    {
        // The cabinet's Free Play flag is read by the credit checks and HUD.
        m_memory.getRDRAM()[0x423942u] = 1u;
    }
    updateVpn3Calibration(rdram);
    if (!enabled && !practice)
        return;

    uint16_t mode;
    std::memcpy(&mode, rdram + 0x3CC264u, sizeof(mode));
    static uint16_t lastMode = 0xFFFFu;
    static uint64_t attractStart = 0u;
    static uint64_t gameStart = 0u;
    if (mode != lastMode)
    {
        std::fprintf(stderr, "[VPN3 INPUT] native mode=%u at frame=%llu\n",
                     static_cast<unsigned>(mode), static_cast<unsigned long long>(frame));
        lastMode = mode;
        if (mode == 10u && attractStart == 0u)
            attractStart = frame;
        if (mode == 6u && gameStart == 0u)
            gameStart = frame;
    }

    const uint64_t attractAge = attractStart != 0u ? frame - attractStart : 0u;
    static const bool testCoop = std::getenv("VPN3_TEST_COOP") != nullptr;
    const uint64_t lastCoin = testCoop ? 146u : 66u;
    const bool insert = !freePlay && attractAge >= 2u && attractAge <= lastCoin && (attractAge - 2u) % 16u == 0u;
    static const uint64_t startDelay = [practice]
    {
        const char *delay = std::getenv("VPN3_SMOKE_START_DELAY");
        return delay ? std::clamp(std::strtoull(delay, nullptr, 10), 90ull, 1200ull) : practice ? 100ull : 270ull;
    }();
    const uint64_t startAge = attractAge >= startDelay ? attractAge - startDelay : 0u;
    const uint64_t gameAge = gameStart != 0u ? frame - gameStart : 0u;
    const bool titleStart = (mode == 4u || mode == 9u || mode == 10u) && attractAge >= startDelay &&
                            startAge % 90u < 16u && (!practice || !gameStart);
    static const bool skipIntro = practice || std::getenv("VPN3_SMOKE_SKIP_INTRO") != nullptr;
    const uint64_t introAge = gameAge >= 190u ? gameAge - 190u : 0u;
    const bool introStart = skipIntro && mode == 6u && s_vpn3SmokeShotStart == 0u &&
                            gameAge >= 190u && introAge < 2400u && introAge % 90u < 16u;
    if (practice)
    {
        s_vpn3PracticeStart.store(titleStart || introStart, std::memory_order_relaxed);
        if (!enabled && !live)
            m_iopSubsystem->setArcadeControls({vpn3Gun({}, false, titleStart || introStart)}, 0);
    }
    if (!enabled)
        return;
    static const uint64_t shotInterval = []
    {
        const char *interval = std::getenv("VPN3_SMOKE_SHOT_INTERVAL");
        return interval ? std::clamp(std::strtoull(interval, nullptr, 10), 12ull, 120ull) : 60ull;
    }();
    const bool shooting = s_vpn3SmokeShotStart != 0u && frame >= s_vpn3SmokeShotStart;
    const uint64_t shotAge = shooting ? frame - s_vpn3SmokeShotStart : 0u;
    static const bool testKeepLives = std::getenv("VPN3_TEST_KEEP_LIVES") != nullptr;
    bool fire = mode == 6u && shooting && (testKeepLives || shotAge < 4500u) && shotAge % shotInterval < 6u;
    static constexpr vpn3::Point testPositions[] = {
        {320.0, 240.0}, {240.0, 240.0}, {320.0, 340.0},
        {80.0, 60.0}, {560.0, 60.0}, {-16.0, 240.0}, {80.0, 420.0}, {560.0, 420.0},
    };
    const uint64_t testPosition = shotAge / shotInterval;
    vpn3::Point target = testPositions[testPosition % std::size(testPositions)];
    static const bool sweep = std::getenv("VPN3_SMOKE_COMBAT") != nullptr;
    if (sweep && testPosition >= std::size(testPositions))
    {
        static constexpr vpn3::Point combatPositions[] = {
            {320.0, 274.0}, {330.0, 245.0}, {315.0, 285.0}, {305.0, 252.0}, {320.0, 310.0}, {-16.0, 240.0},
            {305.0, 275.0}, {320.0, 240.0}, {335.0, 265.0}, {350.0, 283.0}, {320.0, 290.0}, {-16.0, 240.0},
        };
        target = combatPositions[(testPosition - std::size(testPositions)) % std::size(combatPositions)];
    }
    if (vpn3RouteProbe() && shooting)
    {
        static vpn3::Point shotTarget{};
        if (shotAge % shotInterval == 0u)
            shotTarget = vpn3RouteTarget(rdram, testPosition);
        target = shotTarget;
    }
    const double aimWidth = 640.0 * vpn3::selectedAspect() / vpn3::arcadeAspect;
    target.x *= aimWidth / 640.0;
    auto aim = applyVpn3Calibration(vpn3::sample_aim(target, {1.0, 1.0}, {0.0, 0.0, aimWidth, 480.0}));
    static const bool testMouseReload = std::getenv("VPN3_TEST_MOUSE_RELOAD") != nullptr;
    const bool press = fire && shotAge % shotInterval == 0u;
    const bool rightClick = testMouseReload && press && testPosition == 1u;
    if (testMouseReload)
    {
        static vpn3::MouseTrigger trigger;
        trigger.update(frame, aim, press && !rightClick, rightClick, mode == 6u);
        fire = trigger.active(frame);
        if (fire)
            aim = trigger.shot();
    }
    ps2x::iop::ArcadeGuns guns{vpn3Gun(aim, fire, titleStart || introStart)};
    if (testCoop && mode == 6u)
    {
        static vpn3::Point p2{0.72, 0.62};
        static vpn3::MouseTrigger p2Trigger;
        const bool start = gameAge > 200 && gameAge < 1300 && gameAge % 90u < 16u;
        p2 = vpn3::move_pad_aim(p2, {testPosition % 2 ? -0.75 : 0.75, testPosition % 3 ? 0.65 : -0.45}, 1.0 / 60.0);
        auto p2Aim = applyVpn3Calibration(vpn3::sample_aim(p2, {1, 1}, {0, 0, 1, 1}), 1);
        const bool reload = press && testPosition % 7u == 5u;
        p2Trigger.update(frame, p2Aim, press && !reload, reload, true);
        const bool firing = p2Trigger.active(frame);
        guns[1] = vpn3Gun(firing ? p2Trigger.shot() : p2Aim, firing, start);
#ifdef PS2X_HAVE_KZGS
        if (ps2x::hardware_gs::active())
        {
            const auto &profile = vpn3::selectedResolution();
            const auto view = vpn3::fit_arcade_image(profile.width, profile.height);
            kzgsSetArcadeCrosshair(1, 2, static_cast<float>((view.x + p2.x * view.width) / profile.width),
                                   static_cast<float>((view.y + p2.y * view.height) / profile.height));
        }
#endif
    }
    m_iopSubsystem->setArcadeControls(guns, insert ? 1u : 0u);
    uint16_t switches;
    uint16_t edges;
    std::memcpy(&switches, rdram + 0x3CC780u, sizeof(switches));
    std::memcpy(&edges, rdram + 0x3CC784u, sizeof(edges));
    static uint16_t lastSwitches = 0u;
    if (switches != lastSwitches || (edges & (VPN3_START | VPN3_TRIGGER)) != 0u)
    {
        std::fprintf(stderr, "[VPN3 INPUT] native switches=0x%04x edges=0x%04x at frame=%llu\n",
                     switches, edges, static_cast<unsigned long long>(frame));
        if ((edges & 0x0200u) != 0u && (lastSwitches & 0x0200u) == 0u)
        {
            std::array<int16_t, 4> gun;
            std::memcpy(gun.data(), rdram + 0x425DD8u, sizeof(gun));
            std::fprintf(stderr, "[VPN3 INPUT] native gun x=%d y=%d screen=%d trigger=%d\n",
                         gun[0], gun[1], gun[2], gun[3]);
        }
        lastSwitches = switches;
    }
    if (insert || (titleStart && startAge % 90u == 0u) || (introStart && introAge % 90u == 0u) ||
        (fire && shotAge % shotInterval == 0u))
        std::fprintf(stderr, "[VPN3 INPUT] cabinet %s at frame=%llu x=%u y=%u\n",
                     insert ? "coin" : titleStart ? "start" : introStart ? "intro skip" :
                     rightClick ? "right-click reload" : aim.on_screen ? "trigger" : "off-screen reload",
                     static_cast<unsigned long long>(frame), static_cast<unsigned>(aim.camera_x),
                     static_cast<unsigned>(aim.camera_y));
}

void PS2Runtime::run()
{
#ifdef _WIN32
    vpn3::cabinetJvsOutputs.store(0, std::memory_order_relaxed);
    std::unique_ptr<vpn3::CabinetOutputs> cabinetOutputs;
    auto setOutputs=[&](bool enabled){
        if(!enabled)cabinetOutputs.reset();
        else if(!cabinetOutputs)cabinetOutputs=std::make_unique<vpn3::CabinetOutputs>(true);
    };
#endif
    m_stopRequested.store(false, std::memory_order_relaxed);
    {
        std::lock_guard lock(s_vpn3CalibrationMutex);
        s_vpn3CalibrationReady = {};
    }
    ps2_stubs::resetSifState();
    resetIop();
    ps2_stubs::resetAudioStubState();
    ps2_stubs::resetMpegStubState();
    initializeEeKernelState(m_memory.getRDRAM());
    m_cpuContext.r[4] = _mm_setzero_si128();
    m_cpuContext.r[5] = _mm_setzero_si128();
    m_cpuContext.r[29] = _mm_set_epi64x(0, static_cast<int64_t>(PS2_RAM_SIZE - 0x10u));
    m_debugPc.store(m_cpuContext.pc, std::memory_order_relaxed);
    m_debugRa.store(static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[31], 0)), std::memory_order_relaxed);
    m_debugSp.store(static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[29], 0)), std::memory_order_relaxed);
    m_debugGp.store(static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[28], 0)), std::memory_order_relaxed);

    RUNTIME_LOG("Starting execution at address 0x" << std::hex << m_cpuContext.pc << std::dec);

    // A blank image to use as a framebuffer
    Image blank = GenImageColor(FB_WIDTH, FB_HEIGHT, BLANK);
    Texture2D frameTex = LoadTextureFromImage(blank);
    UnloadImage(blank);

    std::atomic<bool> gameThreadFinished{false};
    const bool hiddenProbe = std::getenv("VPN3_HIDDEN_PROBE") != nullptr;
    const bool captureProbe = hiddenProbe && std::getenv("VPN3_NO_CAPTURE") == nullptr;
    const char *stopTickValue = hiddenProbe ? std::getenv("VPN3_STOP_TICK") : nullptr;
    const uint64_t stopTick = stopTickValue ? std::strtoull(stopTickValue, nullptr, 10) : 0u;
    const bool arcadePlay = !hiddenProbe && std::getenv("VPN3_PLAY") != nullptr;
    const bool tc4Cabinet = std::getenv("TC4_SUPER_SYSTEM256") != nullptr;
    if (tc4Cabinet && !m_debugUiDrawCallback)
        m_gs.setDebugHistoryPaused(true);
    const int practiceChapter = tc4Cabinet ? 0 : vpn3PracticeChapter();
    const bool freePlay = tc4Cabinet ? tc4FreePlay() : (practiceChapter || std::getenv("VPN3_FREE_PLAY") != nullptr);
#ifdef PS2X_HAVE_KZGS
    std::array<int, vpn3::ControlCount> bindings{};
    for (size_t action = 0; action < bindings.size(); ++action)
    {
        const auto &control = vpn3::controlBindings[action];
        bindings[action] = vpn3::setting(control.environment, control.defaultKey, -5, 348);
    }
#else
    std::array<int, 11> bindings = {vpn3::setting("VPN3_BIND_SHOOT", -1, -7, 348),
                vpn3::setting("VPN3_BIND_RELOAD", -2, -7, 348),
                vpn3::setting("VPN3_BIND_COIN", KEY_FIVE, -7, 348),
                vpn3::setting("VPN3_BIND_START", KEY_ENTER, -7, 348),
                vpn3::setting("VPN3_BIND_FULLSCREEN", KEY_F11, -7, 348),
                vpn3::setting("VPN3_BIND_SCREENSHOT", KEY_F12, -7, 348)};
#endif
    const auto &[shootBinding, reloadBinding, coinBinding, startBinding, fullscreenBinding, screenshotBinding, nextWeaponBinding, aimLeft, aimUp, aimDown, aimRight] = bindings;
    bool gpuPresentation = false;

#ifdef PS2X_HAVE_KZGS
    const vpn3::Resolution *resolution = &vpn3::selectedResolution();
    const char *resolutionTickValue = hiddenProbe ? std::getenv("VPN3_RESOLUTION_CAPTURE_TICK") : nullptr;
    const uint64_t resolutionTick = resolutionTickValue ? std::strtoull(resolutionTickValue, nullptr, 10) : 0u;
    bool capturedResolution = false;
    std::vector<uint64_t> tc4CaptureFrames;
    if (const char *frames = hiddenProbe ? std::getenv("TC4_TEST_CAPTURE_FRAMES") : nullptr)
    {
        std::istringstream input(frames);
        std::string number;
        while (std::getline(input, number, ','))
            tc4CaptureFrames.push_back(std::strtoull(number.c_str(), nullptr, 10));
    }
    size_t nextTc4Capture = 0;
    const char *tc4CaptureRequest = hiddenProbe ? std::getenv("TC4_TEST_CAPTURE_REQUEST") : nullptr;
    uint64_t nextTc4CapturePoll = 0u;
    uint64_t lastTc4CaptureRequest = 0u;
    const char *screenshotDirectory = arcadePlay ? std::getenv("VPN3_SCREENSHOT_DIR") : nullptr;
    const bool presentToWindow = !hiddenProbe || std::getenv("VPN3_TEST_PRESENT_SIZE");
    gpuPresentation = ps2x::hardware_gs::open(presentToWindow ? GetWindowHandle() : nullptr);
    if (!gpuPresentation && resolution->rasterScale > 1)
    {
        std::fprintf(stderr, "[VPN3 resolution] %s requires Direct3D 11\n", resolution->label);
        while (!hiddenProbe && !WindowShouldClose())
        {
            BeginDrawing();
            ClearBackground(BLACK);
            DrawText("Direct3D 11 could not start.", 24, 24, 20, WHITE);
            DrawText("Close the window to change the graphics settings.", 24, 54, 18, WHITE);
            EndDrawing();
        }
        UnloadTexture(frameTex);
        CloseWindow();
        return;
    }
    if (gpuPresentation)
        ps2Vif1WorkerBind(*this, m_memory);
    if (gpuPresentation && arcadePlay)
    {
        SetExitKey(KEY_NULL);
        SetMouseCursor(MOUSE_CURSOR_CROSSHAIR);
    }
#if defined(_WIN32)
    vpn3::DesktopSight desktopSight;
    const char* inputMode=std::getenv("TC4_LINK_INPUT");
    const char mode=inputMode?*inputMode:0;
    const bool fixedPad=mode=='1'||mode=='2'||mode=='k'||mode=='K';
    const bool rawRequested=std::getenv("VPN3_RAW_MOUSE") || (hiddenProbe && std::getenv("VPN3_TEST_RAW_MOUSE"));
#endif
    const uint64_t pauseTestTick = hiddenProbe
        ? vpn3::setting("VPN3_TEST_PAUSE_TICK", 0, 0, 1000000) : 0;
    const int pauseTestResolution = pauseTestTick
        ? vpn3::setting("VPN3_TEST_PAUSE_RESOLUTION", -1, -1, static_cast<int>(vpn3::resolutions.size()) - 1) : -1;
    const bool pauseTestQuit = pauseTestTick && std::getenv("VPN3_TEST_PAUSE_QUIT");
    const bool pauseTestRetry = pauseTestTick && practiceChapter && std::getenv("VPN3_TEST_PAUSE_RETRY");
    const bool pauseTestMixer = pauseTestTick && std::getenv("VPN3_TEST_PAUSE_MIXER");
    const char *pauseFile = arcadePlay || pauseTestTick ? std::getenv("VPN3_PAUSE_SETTINGS") : nullptr;
    auto pauseSettings = vpn3PauseSettingsFromEnvironment(bindings);
    tc4bindings::init(pauseSettings);
    const bool outputOwner=!(pauseSettings.secondCabinet && std::getenv("TC4_LINK_LOCAL"));
    setOutputs(outputOwner && pauseSettings.cabinetOutputs);
    // Keep an automatic Sinden border out of the saved display preferences.
    auto syncBorder=[&](int layout=0){
        const bool sinden=layout?layout==5:mode=='s';
        vpn3::lightgunBorderSetting().store(sinden && !pauseSettings.border?100:pauseSettings.border);
    };
    syncBorder();
#if defined(_WIN32)
    auto syncCursor = [&] {
        if (pauseSettings.sight >= vpn3::HighContrastSight) desktopSight.reset();
        else desktopSight.install(vpn3::sights[pauseSettings.sight]);
    };
    if (arcadePlay || (hiddenProbe && std::getenv("VPN3_TEST_SIGHT"))) syncCursor();
#endif
    auto sharedSnapshot=pauseSettings;
    if (tc4Cabinet)
    {
        tc4::musicPercent.store(pauseSettings.music);
        tc4::voicePercent.store(pauseSettings.voice);
        tc4ui::enabled.store(pauseSettings.hdUI);
        tc4wide::bloom.store(pauseSettings.bloom, std::memory_order_relaxed);
        tc4ui::dumpHud.store(pauseSettings.dumpHud);
        tc4ui::dumpAllHud.store(pauseSettings.dumpAllHud);
        tc4wide::selectRatio(pauseSettings.arcadeSafe,vpn3::resolutions[pauseSettings.resolution].width); tc4wide::requested.store(pauseSettings.arcadeSafe != 0);
        tc4::guideFocus.store(pauseSettings.guideFocus);
        if (hiddenProbe && std::getenv("TC4_TEST_SETTINGS_DUMP"))
            saveVpn3PauseSettings("loaded-settings.ini", pauseSettings);
    }
    bindings = pauseSettings.bindings;
    KzgsPauseMenuState pauseState;
    int activeSight = pauseSettings.sight;
    int activeWindowMode = pauseSettings.windowMode;
    int preferredFullscreen = activeWindowMode == 1 ? 1 : 0;
    auto savedPauseSettings = pauseSettings;
    if (gpuPresentation && (arcadePlay || pauseTestTick))
        kzgsSetShowFps(pauseSettings.showFps);
    bool pauseMenu = false;
    int peerChapter=0;
    bool waiting=false, leavePeerTest=false, wasTesting=false;
    using MonitorTime=std::chrono::steady_clock::time_point;
    struct MonitorSeat {
        TC4InputTest diagnostic;
        vpn3::Point point{.5,.5};
        unsigned previousHeld=0;
        MonitorTime pauseSince{};
        std::array<MonitorTime,8> pulseUntil{};
    };
    MonitorSeat monitors[2]{};
    tc4bindings::TestSight peerSight;
    // A scaled desktop mouse needs room to keep moving at low gains.
    // Recenter only while this game window owns focus. Menus, default
    // sensitivity and hardware absolute reports keep their native coordinates.
    struct DesktopAim {
        vpn3::Point position{};
        int width=0,height=0;
        vpn3::Point update(vpn3::Point mouse,int w,int h,int percent,bool enabled){
            if(!enabled || percent==100 || w<2 || h<2){
                width=height=0;
                return mouse;
            }
            if(width!=w || height!=h){
                width=w; height=h;
                position={w*.5,h*.5};
            }else{
                position.x=std::clamp(position.x+(mouse.x-w/2)*percent*.01,0.,double(w-1));
                position.y=std::clamp(position.y+(mouse.y-h/2)*percent*.01,0.,double(h-1));
            }
            if(mouse.x!=w/2 || mouse.y!=h/2)SetMousePosition(w/2,h/2);
            return position;
        }
    } desktopAim,testAim;
    int testFrames=0;
    bool testPad=false, releaseTestPause=false;
    vpn3::Point previousMouse{};
    MonitorTime lastTestPoll{};
    bool retryPractice = false;
    bool pauseMenuPresented = false;
    bool pauseTestStarted = false;
    bool quitTargetReady = false;
    int pauseTestStep = 0;
    KzgsPauseCapture::FaderDrag pauseTestDrag;
    float pauseTestResumeX = -1;
    float pauseTestResumeY = -1;
    uint64_t pauseTestAudioFrames = 0;
    uint64_t pausedTick = 0;
    std::chrono::steady_clock::time_point pauseStarted;
#endif
    // Rasterize on a GS thread so the EE keeps running while primitives are drawn; PS2X_GS_ASYNC=0 keeps
    // drawing on the game thread.
    {
        const char *asyncSetting = std::getenv("PS2X_GS_ASYNC");
        if (!asyncSetting || asyncSetting[0] != '0')
        {
            auto backend = std::make_unique<GSCpuBackend>();
            backend->SetAsync(true);
            backend->SetDisplayRegisters(&m_memory.gs());
            m_gs.setRasterBackend(std::move(backend));
        }
    }

    std::thread gameThread([&]()
                           {
        ThreadNaming::SetCurrentThreadName("GameThread");
        try
        {
#ifdef PS2X_HAVE_KZVU
            // kzvuInit resets the shared VU0 microcode and data pointers.
            // If VU1 initializes it first, its thread-local VU0 shadow gets
            // the pointers instead of the EE. Initialize before any DMA job.
            if (ps2Vif1Active() && std::getenv("TC4_SUPER_SYSTEM256") &&
                std::getenv("TC4_TEST_KZVU0") && !compiledVu(m_memory).active)
                throw std::runtime_error("TC4 VU initialization failed");
#endif
            m_eeScheduler->reset(m_memory.getRDRAM(), m_cpuContext);
            m_eeScheduler->run();
            uint32_t pc = m_debugPc.load(std::memory_order_relaxed);
            RUNTIME_LOG("Game thread returned. PC=0x" << std::hex << pc
                      << " RA=0x" << static_cast<uint32_t>(_mm_extract_epi32(m_cpuContext.r[31], 0)) << std::dec << std::endl);
        }
        catch (const std::exception &e)
        {
            std::cerr << "Error during program execution: " << e.what() << std::endl;
        }
        catch (...)
        {
            std::cerr << "Error during program execution: unknown exception" << std::endl;
        }
        gameThreadFinished.store(true, std::memory_order_release); });

    uint64_t tick = 0;
    std::array<uint64_t, 2> startUntil{};
    std::array<vpn3::MouseTrigger, 2> triggers{};
    tc4::ShootButton tc4Shoot;
    // A launcher override must not replace the per-player styles saved on pause.
    const bool hideAim = std::getenv("TC4_HIDE_AIM") != nullptr;
    bool cursorHidden = false;
#ifdef PS2X_HAVE_KZGS
    std::array<vpn3::CabinetPad, 2> pads{};
    bool padOwnsPlayerOne = false;
    auto lastAimPoll = std::chrono::steady_clock::now();
    vpn3::Point priorPointer{};
    kzgsSetArcadeCrosshair(0);
    kzgsSetArcadeCrosshair(1);
    const bool sightProbe = !hideAim && gpuPresentation && hiddenProbe && std::getenv("VPN3_TEST_SIGHT");
    bool captureSight = false;
    if (sightProbe)
        kzgsSetArcadeCrosshair(0, pauseSettings.sight, 0.5f, 0.5f,
                             pauseSettings.sightSize[0], pauseSettings.sightThickness[0]);
#endif
    auto nextProbeTrace = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    std::chrono::steady_clock::time_point chapterDeadline{};
    auto loadChapter = [&](int choice) {
        chapterSettled.store(false);
        chapterDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        chapterCurtain.store(choice);
        chapterRequest.store(choice);
    };
    while (!isStopRequested() && !gameThreadFinished.load(std::memory_order_acquire))
    {
        if (chapterCurtain.load() && (chapterSettled.load() || std::chrono::steady_clock::now() >= chapterDeadline))
        {
            std::fprintf(stderr, "[transition] chapter %d %s at frame %llu\n", chapterCurtain.load(),
                         chapterSettled.load() ? "ready" : "timeout", (unsigned long long)m_memory.gs().vsyncTick.load());
            chapterCurtain.store(0);
            spu2AudioSetPaused(false);
        }
        if (hiddenProbe && std::chrono::steady_clock::now() >= nextProbeTrace)
        {
            nextProbeTrace = std::chrono::steady_clock::now() + std::chrono::seconds(2);
            std::fprintf(stderr, "[VPN3 hidden] EE pc=0x%08x ra=0x%08x GS writes=%llu\n",
                         m_debugPc.load(std::memory_order_relaxed), m_debugRa.load(std::memory_order_relaxed),
                         static_cast<unsigned long long>(m_memory.gsWriteCount()));
        }
        PS2_IF_AGRESSIVE_LOGS({
            tick++;
            if ((tick % 120) == 0)
            {
                uint64_t curDma = m_memory.dmaStartCount();
                uint64_t curGif = m_memory.gifCopyCount();
                uint64_t curGs = m_memory.gsWriteCount();
                uint64_t curVif = m_memory.vifWriteCount();
                const GSRegisters &gs = m_memory.gs();
                const uint32_t dbgPc = m_debugPc.load(std::memory_order_relaxed);
                const uint32_t dbgRa = m_debugRa.load(std::memory_order_relaxed);
                const uint32_t dbgSp = m_debugSp.load(std::memory_order_relaxed);
                const uint32_t dbgGp = m_debugGp.load(std::memory_order_relaxed);
                const auto eeSnapshot = m_eeScheduler->snapshot();
                if (std::getenv("TC4_TRACE_EE_THREADS"))
                {
                    for (const auto &thread : eeSnapshot.threads)
                        std::fprintf(stderr, "[TC4 EE] tick=%llu id=%d entry=%08x pc=%08x ra=%08x priority=%d state=%d wait=%d:%d\n",
                                     static_cast<unsigned long long>(tick), thread.id, thread.entry, thread.pc,
                                     thread.ra, thread.currentPriority, static_cast<int>(thread.status),
                                     static_cast<int>(thread.waitReason), thread.waitId);
                }

                RUNTIME_LOG("[run:tick] tick=" << tick
                                               << " frame=" << gs.vsyncTick.load(std::memory_order_relaxed)
                                               << " pc=0x" << std::hex << dbgPc
                                               << " ra=0x" << dbgRa
                                               << " sp=0x" << dbgSp
                                               << " gp=0x" << dbgGp
                                               << " dispfb1=0x" << gs.dispfb1
                                               << " display1=0x" << gs.display1
                                               << std::dec
                                               << " activeThreads=" << eeSnapshot.threads.size()
                                               << " runningThread=" << eeSnapshot.runningThreadId
                                               << " dma=" << curDma
                                               << " gif=" << curGif
                                               << " gsw=" << curGs
                                               << " vif=" << curVif
                                               << std::endl);

            }
        });
        uint32_t presentWidth = FB_WIDTH;
        uint32_t presentHeight = DEFAULT_DISPLAY_HEIGHT;
        const bool skipHeadlessReadback = hiddenProbe && !gpuPresentation &&
                                          std::getenv("VPN3_NO_CAPTURE") != nullptr;
        UploadFrame(frameTex, this, presentWidth, presentHeight, captureProbe, gpuPresentation,
                    skipHeadlessReadback);
#ifdef PS2X_HAVE_KZGS
        if (gpuPresentation && (nextTc4Capture < tc4CaptureFrames.size() || tc4CaptureRequest))
        {
            const uint64_t frame = m_memory.gs().vsyncTick.load(std::memory_order_acquire);
            const bool scheduled = nextTc4Capture < tc4CaptureFrames.size() && frame >= tc4CaptureFrames[nextTc4Capture];
            bool requested = false;
            if (tc4CaptureRequest && frame >= nextTc4CapturePoll)
            {
                nextTc4CapturePoll = frame + 30u;
                uint64_t request = 0u;
                std::ifstream input(tc4CaptureRequest);
                if (input >> request && request > lastTc4CaptureRequest)
                {
                    lastTc4CaptureRequest = request;
                    requested = true;
                }
            }
            if (scheduled || requested)
            {
                const char *directory = std::getenv("VPN3_CAPTURE_DIR");
                const std::filesystem::path path(directory ? directory : ".");
                const auto filename = path / ("frame-" + std::to_string(frame) + ".png");
                int outputWidth = 0;
                int outputHeight = 0;
                if (requested && !scheduled)
                {
                    const char *captureSize = std::getenv("TC4_TEST_PILOT_CAPTURE_SIZE");
                    int parsedWidth = 0;
                    int parsedHeight = 0;
                    if (captureSize && std::sscanf(captureSize, "%dx%d", &parsedWidth, &parsedHeight) == 2)
                    {
                        outputWidth = std::clamp(parsedWidth, 160, 3840);
                        outputHeight = std::clamp(parsedHeight, 112, 2688);
                    }
                }
                const bool saved = captureVpn3Frame(filename, outputWidth, outputHeight, requested && !scheduled);
                std::fprintf(stderr, "[TC4 QA] frame %llu capture %s\n",
                             static_cast<unsigned long long>(frame), saved ? "saved" : "failed");
                if (scheduled)
                    ++nextTc4Capture;
            }
        }
        if (captureSight)
        {
            std::vector<KzgsBurstFrame> frames;
            if (kzgsBurstTake(frames) && !frames.empty())
            {
                captureSight = false;
                auto &frame = frames.front();
                const char *directory = std::getenv("VPN3_CAPTURE_DIR");
                const auto path = std::filesystem::path(directory ? directory : ".") / "crosshair.png";
                const Image image{frame.rgba.data(), frame.width, frame.height, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
                std::fprintf(stderr, "[VPN3 SIGHT] presentation capture %d\n", ExportImage(image, path.string().c_str()));
            }
        }
        if (gpuPresentation && !capturedResolution && resolutionTick != 0u &&
            m_memory.gs().vsyncTick.load(std::memory_order_acquire) >= resolutionTick)
        {
            capturedResolution = true;
            const char *directory = std::getenv("VPN3_CAPTURE_DIR");
            const std::filesystem::path path(directory ? directory : ".");
            const bool outputSized = resolution->rasterScale > 1 || vpn3::arcadeCrtEnabled();
            if (!captureVpn3Frame(path / "internal.png") ||
                !captureVpn3Frame(path / "output.png", outputSized ? resolution->width : 0,
                                  outputSized ? resolution->height : 0))
                std::fprintf(stderr, "[VPN3 resolution] readback failed\n");
#ifdef _WIN32
            if (sightProbe)
            {
                captureSight = true;
                kzgsBurstArm(1, -1, -1);
            }
#endif
        }
#endif
        if (stopTick != 0u)
        {
            const uint64_t reachedTick = m_memory.gs().vsyncTick.load(std::memory_order_acquire);
            if (reachedTick >= stopTick)
            {
#ifdef PS2X_HAVE_KZGS
                // Optional snapshots from the same paused image, after the replay.
                if (gpuPresentation && hiddenProbe && std::getenv("TC4_TEST_CRT_COMPARE"))
                {
                    spu2AudioSetPaused(true);
                    m_eeScheduler->setPaused(true);
                    WaitTime(0.06);
                    const int saved = vpn3::arcadeCrtSetting().load();
                    for (int id : {0, 1, 4, 5, 6})
                    {
                        vpn3::arcadeCrtSetting().store(id);
                        const std::string name = "tc4-" + std::string(vpn3::crtProfiles[id].id) + ".png";
                        if (!captureVpn3Frame(name, resolution->width, resolution->height))
                            std::fprintf(stderr, "[TC4 CRT] snapshot failed %s\n", name.c_str());
                    }
                    vpn3::arcadeCrtSetting().store(saved);
                    m_eeScheduler->setPaused(false);
                }
#endif
                std::fprintf(stderr, "[VPN3 PROBE] stopped at tick %llu\n",
                             static_cast<unsigned long long>(reachedTick));
                break;
            }
        }

                // Keep both cabinets stopped, but let each poll and draw its own devices
        // during the shared input test. No input samples cross the LAN.
        bool flushPeerInput=false;
        int peerState=0;
        const bool chapterLink=std::getenv("TC4_LINK_ID")!=nullptr;
        if((arcadePlay || (hiddenProbe && std::getenv("TC4_TEST_CHAPTER_TAB"))) && chapterLink){
            // P2 advertises availability only once the guest is actually stopped.
            const bool canFollow=waiting && pauseSettings.secondCabinet &&
                                 m_eeScheduler->paused() && chapterStatus.load()>0;
            const int reply=canFollow ? (peerChapter ? 20+peerChapter : 4) : 0;
            peerState=tc4paused(leavePeerTest?3:pauseMenu?(pauseState.inputTest?2:1):reply);
            if(canFollow && peerState>=11 && peerState<=20)peerChapter=peerState-10;
            else if(peerState!=0)peerChapter=0;
            if(peerState>=4 && (!pauseSettings.secondCabinet || peerState<11 || peerState>20)){
                if(!pauseMenu)peerState=0;
            }
            if(peerState!=2)leavePeerTest=false;
            if(!pauseMenu && ((waiting && peerState==0) || (peerState==2 && !wasTesting && !leavePeerTest))){
                tc4bindings::refresh(pauseSettings);
#if defined(_WIN32)
                if (arcadePlay && activeSight != pauseSettings.sight) {
                    syncCursor();
                    activeSight = pauseSettings.sight;
                }
#endif
                sharedSnapshot=pauseSettings;
                bindings=pauseSettings.bindings;
            }
            if(peerState && !pauseMenu){
                if(!waiting){
                    waiting=true;
                    tc4LatestGun.store(0);
                    m_iopSubsystem->setArcadeControls({},0);
                    triggers={};tc4Shoot={};startUntil={};
                    spu2AudioSetPaused(true);
                    m_eeScheduler->setPaused(true);
                    std::fprintf(stderr,"[Link] paused by peer\n");
                }
                if(peerState!=2 || leavePeerTest){
                    PollInputEvents();
                    if(WindowShouldClose()){requestStop();break;}
                    if(wasTesting){
                        wasTesting=false;
                        kzgsSetArcadeCrosshair(0);
                        kzgsDismissPauseMenu();
                        TC4InputTest message;
                        message.waiting=true;
                        KzgsPauseInput in;
                        in.test=&message;
                        kzgsPresentPauseMenu(pauseSettings,pauseState,in);
                    }
                    WaitTime(peerChapter ? .001 : 1./60.);
                    continue;
                }
            }else if(waiting){
                if(peerChapter && canFollow && peerState==0){
                    loadChapter(peerChapter);
                    // Acknowledge release while still stopped, before the next game tick.
                    tc4paused(0);
                }
                peerChapter=0;
                waiting=false;
                flushPeerInput=true;
                if(wasTesting){
                    wasTesting=false;
                    kzgsSetArcadeCrosshair(0);
                    kzgsDismissPauseMenu();
                }
                if (!chapterCurtain.load()) spu2AudioSetPaused(false);
                m_eeScheduler->setPaused(false);
                std::fprintf(stderr,"[Link] peer resumed\n");
            }
        }
        const bool testing=(pauseMenu && pauseState.inputTest) || (waiting && peerState==2);
        if(gpuPresentation)PollInputEvents();
#ifdef PS2X_HAVE_KZGS
        const int rawMode=mode ? (mode=='r'?1:mode=='d'?2:mode=='s'?3:0) :
            pauseSettings.playerMode==vpn3::TwoLightGuns?1:
            rawRequested || pauseSettings.playerMode==vpn3::RawRelative?2:0;
        bool dedicatedPad=fixedPad;
        bool autoPad=!mode && !rawMode && pauseSettings.playerMode!=vpn3::MouseAndController;
        unsigned masks[vpn3::PadActionCount]{}, assigned=0;
        for(int i=0;i<vpn3::PadActionCount;++i){
            masks[i]=vpn3::padActionMask(pauseSettings.activePad(),static_cast<vpn3::PadAction>(i));
            assigned|=masks[i];
        }
        TC4Input device;
        const int layout=testing && !chapterLink ? pauseState.testLayout : 0;
        if(pauseMenu || waiting)desktopAim={};
        if(gpuPresentation && arcadePlay && !layout) {
            if(autoPad)vpn3::refreshCabinetPads(pads);
            else pads={};
            tc4poll(GetWindowHandle(),rawMode,testing?2:int(pauseMenu),pauseSettings.bindings.data(),masks,pauseSettings.sensitivity[pauseSettings.secondCabinet],&device);
            if(autoPad && device.motion){dedicatedPad=true;autoPad=false;}
            if(flushPeerInput)continue;
        }
        const unsigned rawPresses=device.rawPressed;
        auto padAction=[&](int action,bool edge){
            const auto& pad=pads[0];
            for(auto mask=masks[action];mask;mask&=mask-1){
                const int b=std::countr_zero(mask);
                if(edge ? pad.pressed(b) : pad.down(b))return true;
            }
            return false;
        };
        if (gpuPresentation && (arcadePlay || pauseTestTick))
        {
            const uint64_t frame = m_memory.gs().vsyncTick.load(std::memory_order_acquire);
#include "../../../tc4-link/input_test.inl"
            const bool escape = arcadePlay && ((IsWindowFocused() && IsKeyPressed(KEY_ESCAPE)) ||
                (!releaseTestPause && ((autoPad && IsWindowFocused() && padAction(vpn3::PadPause,true)) ||
                (dedicatedPad && (device.pressed & 16u)))));
            if(releaseTestPause && !(autoPad && padAction(vpn3::PadPause,false)) &&
               !(dedicatedPad && (device.held&16u)))releaseTestPause=false;
            const bool testOpen = pauseTestTick && !pauseTestStarted && frame >= pauseTestTick;
            if (!pauseMenu && !chapterCurtain.load() && (escape || testOpen))
            {
                pauseMenu = true;
                pauseTestStarted |= testOpen;
                pauseMenuPresented = false;
                pauseState = {};
                pauseState.editSecond=pauseSettings.secondCabinet;
                if(pauseTestTick && !chapterLink && std::getenv("TC4_TEST_DUAL"))
                    pauseState.chooseTest=true;
                pauseState.p1Keyboard=mode=='K';
                pauseState.p2Keyboard=pauseSettings.localProfiles ?
                    (!mode || (mode!='r' && mode!='d' && mode!='s')) : pauseSettings.keyboardOnly;
                if(pauseTestTick && pauseSettings.localProfiles) {
                    pauseState.testPanel=vpn3::setting("TC4_TEST_BIND_PANEL",0,0,2);
                    if(pauseState.testPanel) {
                        pauseState.editSecond=vpn3::setting("TC4_TEST_BIND_PLAYER",2,1,2)==2;
                        pauseState.p2Keyboard=vpn3::setting("TC4_TEST_BIND_KEYS",1,0,1)!=0;
                    }
                }
                pauseState.practiceChapter = practiceChapter;
                triggers = {};
                tc4Shoot = {};
                startUntil = {};
                tc4LatestGun.store(0);
                m_iopSubsystem->setArcadeControls({}, 0);
                spu2AudioSetPaused(true);
                m_eeScheduler->setPaused(true);
                if (arcadePlay)
                {
                    if (cursorHidden)
                    {
                        ShowCursor();
                        cursorHidden = false;
                    }
                    SetMouseCursor(MOUSE_CURSOR_ARROW);
                }
            }
            else if (pauseMenu && WindowShouldClose())
                break;
            else if (pauseMenu)
            {
                if (!hiddenProbe && IsWindowResized())
                    ps2x::hardware_gs::resize(GetScreenWidth(), GetScreenHeight());
                bool resume = escape && pauseState.binding == vpn3::ControlCount && !pauseState.confirmQuit && !pauseState.chooseTest;
                if (m_eeScheduler->paused())
                {
                    if (!pauseMenuPresented)
                    {
                        pausedTick = frame;
                        pauseStarted = std::chrono::steady_clock::now();
                        std::fprintf(stderr, "[VPN3 PAUSE] paused at tick %llu\n",
                                     static_cast<unsigned long long>(pausedTick));
                    }
                    pauseState.currentChapter=chapterStatus.load();
                    pauseState.chapterLinked=chapterLink;
                    pauseState.practiceReady=!chapterLink && tc4Playing.load();
                    pauseState.outputStatus=vpn3::outputStatus.load();
                    pauseState.chapterPeer=chapterLink && pauseSettings.secondCabinet;
                    pauseState.chapterReady=pauseState.currentChapter!=0 && !pauseState.chapterPeer &&
                        (!chapterLink || peerState==4);
                    if(!pauseMenuPresented){
                        pauseState.practiceLives=!chapterLink && (tc4Practice.load() ||
                            (hiddenProbe && pauseTestTick && pauseState.practiceReady && std::getenv("TC4_TEST_PRACTICE")));
                        pauseState.practiceAmmo=!chapterLink && (tc4PracticeAmmo.load() ||
                            (hiddenProbe && pauseTestTick && pauseState.practiceReady && std::getenv("TC4_TEST_AMMO")));
                        pauseState.selectedChapter=std::max(1,pauseState.currentChapter);
                        if(pauseTestTick && pauseState.chapterReady)
                            pauseState.selectedChapter=vpn3::setting("TC4_TEST_CHAPTER_TAB",pauseState.selectedChapter,1,10);
                    }
                    auto input = vpn3PauseInput(!pauseMenuPresented, pauseState.binding != vpn3::ControlCount,
                                               escape, rawPresses, pads);
                    if(device.connected && !releaseTestPause){
                        input.gamepad=true;
                        constexpr int buttons[]={4,2,1,3,7,6,9,11};
                        for(int i=0;i<8;++i)input.pad[i]=(device.physical&(1u<<buttons[i]))!=0;
                    }
                    KzgsPauseCapture capture;
                    const auto elapsed = std::chrono::steady_clock::now() - pauseStarted;
                    const bool captureChangedCrt = pauseTestTick && pauseTestStep == 1 &&
                                                   elapsed >= std::chrono::milliseconds(550);
                    const bool captureQuit = pauseTestQuit && pauseState.confirmQuit && !quitTargetReady;
                    const char *captureDir = pauseTestTick ? std::getenv("VPN3_CAPTURE_DIR") : nullptr;
                    if (pauseTestStep < 0)
                    {
                        input.x = pauseTestStep == -4 ? pauseTestDrag.startX : pauseTestDrag.targetX;
                        input.y = pauseTestDrag.y;
                        input.click = pauseTestStep <= -3;
                    }
                    else if (pauseTestResolution >= 0 && pauseTestStep == 2)
                        input.binding = pauseSettings.keysFor(pauseState.editSecond,pauseState.keyboardMap())[vpn3::Start];
                    else if (pauseTestResolution >= 0 && pauseTestStep == 3)
                        input.binding = pauseState.testPanel && pauseState.editSecond ? (pauseState.keyboardMap() ? KEY_K : -4) : KEY_G;
                    else if (!captureQuit && pauseTestStep >= 4 && elapsed >= std::chrono::milliseconds(950))
                    {
                        input.x = pauseTestResumeX;
                        input.y = pauseTestResumeY;
                        input.click = pauseTestStep == 4;
                    }
                    const auto previous = pauseSettings;
                    const auto action = kzgsPresentPauseMenu(pauseSettings, pauseState, input,
                        captureDir && (!pauseMenuPresented || captureChangedCrt || captureQuit) ? &capture : nullptr);
                    if (previous != pauseSettings || pauseState.saveFailed)
                        pauseState.saveFailed=!tc4bindings::save(pauseSettings,sharedSnapshot);
                    if (action == KzgsPauseAction::Quit || action == KzgsPauseAction::RetryPractice)
                    {
                        retryPractice = action == KzgsPauseAction::RetryPractice;
                        std::fprintf(stderr, "[VPN3 PAUSE] %s\n", retryPractice ? "practice retry" : "quit confirmed");
                        break;
                    }
                    const bool clicked = action == KzgsPauseAction::Resume;
                    resume |= clicked;
                    if(!chapterLink){
                        tc4Practice.store(pauseState.practiceLives);
                        tc4PracticeAmmo.store(pauseState.practiceAmmo);
                    }
                    if(action==KzgsPauseAction::LoadChapter && pauseState.chapterReady){
                        const int choice=pauseState.selectedChapter;
                        bool accepted=!chapterLink;
                        if(chapterLink){
                            // Hold the request until the other cabinet acknowledges
                            // the same chapter. A timeout returns to regular pause.
                            const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(2);
                            do {
                                if(tc4paused(10+choice)==20+choice){accepted=true; break;}
                                WaitTime(.005);
                            } while(std::chrono::steady_clock::now()<until);
                            if(!accepted)tc4paused(1);
                        }
                        if(accepted){
                            loadChapter(choice);
                            resume=true;
                        }
                    }
                    if (!capture.pixels.empty())
                    {
                        Image image{capture.pixels.data(), capture.width, capture.height, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
                        const auto path = std::filesystem::path(captureDir) /
                            (captureQuit ? "quit-confirmation.png" : captureChangedCrt ? "pause-menu-crt-changed.png" : "pause-menu.png");
                        std::fprintf(stderr, "[VPN3 PAUSE] overlay capture %d\n", ExportImage(image, path.string().c_str()));
                    }
                    if (pauseTestTick)
                    {
                        if (captureQuit)
                        {
                            pauseTestResumeX = capture.quitX;
                            pauseTestResumeY = capture.quitY;
                            quitTargetReady = true;
                            pauseTestStep = 4;
                        }
                        else if (pauseTestStep == 0 && elapsed >= std::chrono::milliseconds(350))
                        {
                            pauseSettings.crt = vpn3::setting("VPN3_TEST_PAUSE_CRT", pauseSettings.crt ? 0 : 1,
                                                               0, static_cast<int>(vpn3::crtProfiles.size()) - 1);
                            pauseSettings.bloom=vpn3::setting("TC4_TEST_PAUSE_BLOOM", pauseSettings.bloom, 0, 2);
                            pauseSettings.arcadeSafe=vpn3::setting("TC4_TEST_PAUSE_SAFE", pauseSettings.arcadeSafe, 0, 1);
                            pauseTestStep = 1;
                        }
                        else if (captureChangedCrt)
                        {
                            pauseTestResumeX = (pauseTestRetry || std::getenv("TC4_TEST_CHAPTER_TAB")) ? capture.retryX : pauseTestQuit ? capture.quitX : capture.resumeX;
                            pauseTestResumeY = (pauseTestRetry || std::getenv("TC4_TEST_CHAPTER_TAB")) ? capture.retryY : pauseTestQuit ? capture.quitY : capture.resumeY;
                            if(pauseState.chooseTest && std::getenv("TC4_TEST_DUAL")){
                                pauseState.testLayout=vpn3::setting("TC4_TEST_DUAL",1,1,6);
                                pauseState.chooseTest=false;
                                pauseState.inputTest=true;
                                pauseTestResumeX=-1;
                            }
                            pauseTestAudioFrames = spu2AudioPushedFrames();
                            if (!pauseTestMixer)
                                pauseSettings.master = 175;
                            pauseSettings.hdUI = true;
                            pauseSettings.guideFocus = false;
                            pauseSettings.music = 58;
                            pauseSettings.voice = 72;
                            pauseSettings.effects = 81;
                            pauseSettings.fxaa = false;
                            pauseSettings.af = 16;
                            if(!std::getenv("TC4_TEST_DUAL"))pauseSettings.border = 100;
                            pauseSettings.showFps = true;
                            if (pauseTestMixer)
                            {
                                pauseTestDrag = capture.masterDrag;
                                pauseTestStep = -4;
                            }
                            else if (pauseTestResolution >= 0)
                            {
                                pauseSettings.resolution = pauseTestResolution;
                                pauseSettings.sight = 2;
                                pauseState.binding = vpn3::Shoot;
                                pauseTestStep = 2;
                            }
                            else
                                pauseTestStep = 4;
                        }
                        else if (pauseTestStep == -1)
                        {
                            std::fprintf(stderr, "[VPN3 PAUSE] master volume after fader drag=%d\n", pauseSettings.master);
                            pauseTestStep = 4;
                        }
                        else if (pauseTestStep < 0)
                            ++pauseTestStep;
                        else if (pauseTestStep == 2)
                        {
                            std::fprintf(stderr, "[VPN3 PAUSE] test duplicate binding rejected=%d\n",
                                         pauseState.conflict == vpn3::Start);
                            pauseTestStep = 3;
                        }
                        else if (pauseTestStep == 3)
                        {
                            std::fprintf(stderr, "[VPN3 PAUSE] test shoot binding accepted=%d\n",
                                         pauseSettings.keysFor(pauseState.editSecond,pauseState.keyboardMap())[vpn3::Shoot] == input.binding);
                            pauseTestStep = 4;
                        }
                        else if (pauseTestStep >= 4 && elapsed >= std::chrono::milliseconds(950))
                            pauseTestStep = pauseTestStep == 4 ? 5 : 4;
                        if (clicked || elapsed >= std::chrono::seconds(4))
                        {
                            std::fprintf(stderr, "[VPN3 PAUSE] test guest stationary=%d audio stationary=%d "
                                                 "resume button=%d tick=%llu master=%d crt=%d af=%d\n",
                                         frame == pausedTick, spu2AudioPushedFrames() == pauseTestAudioFrames, clicked,
                                         static_cast<unsigned long long>(frame), pauseSettings.master, pauseSettings.crt,
                                         pauseSettings.af);
                            resume = true;
                        }
                    }
                    if (previous != pauseSettings)
                    {
                        applyVpn3PauseSettings(pauseSettings);
                        syncBorder();
                        setOutputs(outputOwner && pauseSettings.cabinetOutputs);
                    }
                    pauseMenuPresented = true;
                }
                if (resume)
                {
                    bindings = pauseSettings.bindings;
                    if(tc4Cabinet) {
                        tc4wide::selectRatio(pauseSettings.arcadeSafe,vpn3::resolutions[pauseSettings.resolution].width); tc4wide::requested.store(pauseSettings.arcadeSafe != 0);
                        triggers={};tc4Shoot={};
                        std::fprintf(stderr,"[TC4 display] resume arcade_safe=%d\n",pauseSettings.arcadeSafe);
                    }
                    if (pauseTestResolution >= 0)
                        std::fprintf(stderr, "[VPN3 PAUSE] active shoot key=%d\n", shootBinding);
                    const auto *selected = &vpn3::resolutions[pauseSettings.resolution];
                    if (selected != resolution)
                    {
                        resolution = selected;
                        ps2x::hardware_gs::setRasterScale(vpn3::rasterForSession(*resolution));
                        if (arcadePlay)
                        {
                            if (activeWindowMode == 2 && !std::getenv("TC4_LINK_LOCAL"))
                                fitVpn3Window(*resolution, false);
                            setVpn3ResolutionTitle(*resolution);
                            ps2x::hardware_gs::resize(GetRenderWidth(), GetRenderHeight());
                        }
                        else if (presentToWindow)
                        {
                            if (vpn3::splitScreen() == vpn3::SplitScreen::Off)
                                SetWindowSize(resolution->width, resolution->height);
                            ps2x::hardware_gs::resize(GetRenderWidth(), GetRenderHeight());
                        }
                        std::fprintf(stderr, "[VPN3 resolution] switched to %s, internal raster scale %dx\n",
                                     resolution->label, vpn3::rasterForSession(*resolution));
                    }
#if defined(_WIN32)
                    if (arcadePlay && activeWindowMode != pauseSettings.windowMode)
                    {
                        activeWindowMode = pauseSettings.windowMode;
                        if (activeWindowMode != 2) preferredFullscreen = activeWindowMode;
                        tc4SetWindowMode(activeWindowMode, *resolution);
                    }
                    if ((arcadePlay || pauseTestTick) && activeSight != pauseSettings.sight)
                    {
                        if (pauseSettings.sight >= vpn3::HighContrastSight)
                        {
                            desktopSight.reset();
                            activeSight = pauseSettings.sight;
                        }
                        else if (desktopSight.install(vpn3::sights[pauseSettings.sight]))
                        {
                            activeSight = pauseSettings.sight;
                            std::fprintf(stderr, "[VPN3 SIGHT] cursor %s installed from pause menu\n",
                                         vpn3::sights[activeSight].data());
                        }
                        else
                        {
                            std::fprintf(stderr, "[VPN3 SIGHT] could not install cursor %s\n",
                                         vpn3::sights[pauseSettings.sight].data());
                            pauseSettings.sight = activeSight;
                        }
                    }
#endif
                    if (pauseSettings != savedPauseSettings && saveVpn3PauseSettings(pauseFile, pauseSettings))
                        savedPauseSettings = pauseSettings;
                    kzgsDismissPauseMenu();
                    if (arcadePlay)
                    {
                        SetMouseCursor(MOUSE_CURSOR_CROSSHAIR);
#if defined(_WIN32)
                        desktopSight.restore();
#endif
                    }
                    // A chapter request is already confirmed by both cabinets.
                    // Publish release now, before the UI sleeps for another frame.
                    // Wait for P2 to arm its request before restarting the host.
                    if(chapterLink && !pauseSettings.secondCabinet && chapterRequest.load()>0){
                        const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(2);
                        while(tc4paused(0)!=0){
                            if(std::chrono::steady_clock::now()>=limit){
                                std::fprintf(stderr,"[Link] chapter release timed out\n");
                                break;
                            }
                            WaitTime(.001);
                        }
                    }
                    if (!chapterCurtain.load()) spu2AudioSetPaused(false);
                    m_eeScheduler->setPaused(false);
                    pauseMenu = false;
                    std::fprintf(stderr, "[VPN3 PAUSE] resumed\n");
                }
                // Menu clicks and key presses never go to the cabinet controls.
                WaitTime(1.0 / 60.0);
                continue;
            }
            if (pauseMenu)
                continue;
        }
#endif
        const auto bindingPressed = [&](int binding) {
            if(rawMode && binding<0)return (rawPresses & (1u<<(-1-binding)))!=0;
            return vpn3::bindingPressed(binding);
        };
        if (gpuPresentation)
        {
#ifdef PS2X_HAVE_KZGS
            if (arcadePlay && vpn3::splitScreen() == vpn3::SplitScreen::Off && ((rawMode && fullscreenBinding<0) || IsWindowFocused()) && bindingPressed(fullscreenBinding))
            {
                activeWindowMode = activeWindowMode == 2 ? preferredFullscreen : 2;
                pauseSettings.windowMode = activeWindowMode;
                tc4SetWindowMode(activeWindowMode, *resolution);
                if (saveVpn3PauseSettings(pauseFile, pauseSettings)) savedPauseSettings = pauseSettings;
            }
            if (screenshotDirectory && ((rawMode && screenshotBinding<0) || IsWindowFocused()) && bindingPressed(screenshotBinding))
            {
                const std::filesystem::path directory(screenshotDirectory);
                std::error_code error;
                std::filesystem::create_directories(directory, error);
                const auto stamp = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::system_clock::now().time_since_epoch()).count();
                const auto name = std::string("time-crisis-4-") + resolution->label + "-" + std::to_string(stamp) + ".png";
                const bool outputSized = resolution->rasterScale > 1 || vpn3::arcadeCrtEnabled();
                if (error || !captureVpn3Frame(directory / name, outputSized ? resolution->width : 0,
                                               outputSized ? resolution->height : 0))
                    std::fprintf(stderr, "[VPN3 resolution] screenshot failed\n");
            }
            if (!hiddenProbe && IsWindowResized())
                ps2x::hardware_gs::resize(GetScreenWidth(), GetScreenHeight());
#endif
        }
        else
        {
            BeginDrawing();
            ClearBackground(BLACK);
        }
        const float srcWidth = static_cast<float>(std::max<uint32_t>(1u, presentWidth));
        const float srcHeight = static_cast<float>(std::max<uint32_t>(1u, presentHeight));
        const float screenWidth = static_cast<float>(GetScreenWidth());
        const float screenHeight = static_cast<float>(GetScreenHeight());
        const float renderWidth = (arcadePlay || gpuPresentation) ? srcHeight * (tc4wide::wideOutput()?tc4wide::aspect():vpn3::selectedAspect()) : srcWidth;
        const float scale = std::min(screenWidth / renderWidth, screenHeight / srcHeight);
        const float dstWidth = renderWidth * scale;
        const float dstHeight = srcHeight * scale;
        const Rectangle srcRect{0.0f, 0.0f, srcWidth, srcHeight};
        Rectangle dstRect{
            (screenWidth - dstWidth) * 0.5f,
            (screenHeight - dstHeight) * 0.5f,
            dstWidth,
            dstHeight};
#ifdef PS2X_HAVE_KZGS
        if (gpuPresentation && screenWidth > 0 && screenHeight > 0)
        {
            const double pixelWidth = GetRenderWidth();
            const double pixelHeight = GetRenderHeight();
            const auto view = vpn3::lightgunFrame(static_cast<int>(pixelWidth), static_cast<int>(pixelHeight),
                                                  vpn3::lightgunBorderStrength());
            if (view.width > 0)
            {
                const double xScale = screenWidth / pixelWidth;
                const double yScale = screenHeight / pixelHeight;
                dstRect = {static_cast<float>(view.x * xScale), static_cast<float>(view.y * yScale),
                           static_cast<float>(view.width * xScale), static_cast<float>(view.height * yScale)};
            }
        }
#endif
        if (!gpuPresentation)
            DrawTexturePro(frameTex, srcRect, dstRect, Vector2{0.0f, 0.0f}, 0.0f, WHITE);
        if (arcadePlay)
        {
            const bool focused = IsWindowFocused();
            const auto mouse = GetMousePosition();
            const int sensitivity=pauseSettings.sensitivity[pauseSettings.secondCabinet];
            const bool scaledDesktop=gpuPresentation && !rawMode && !dedicatedPad && focused && sensitivity!=100;
            auto pointer=desktopAim.update({mouse.x,mouse.y},int(screenWidth),int(screenHeight),sensitivity,scaledDesktop);
            vpn3::Point curvature{};
#ifdef PS2X_HAVE_KZGS
            if (gpuPresentation)
            {
                const auto &crt = vpn3::crtProfiles[vpn3::arcadeCrtSetting().load(std::memory_order_relaxed)];
                curvature = {crt.warpX / 1000.0, crt.warpY / 1000.0};
            }
#endif
#if defined(PS2X_HAVE_KZGS) && defined(_WIN32)
            if(rawMode==3)pointer={vpn3::framePoint(dstRect.x,dstRect.width,device.x),vpn3::framePoint(dstRect.y,dstRect.height,device.y)};
            else if(rawMode)pointer={device.x*screenWidth,device.y*screenHeight};
#endif
            const vpn3::Viewport viewport{dstRect.x, dstRect.y, dstRect.width, dstRect.height};
            const uint64_t frame = m_memory.gs().vsyncTick.load(std::memory_order_acquire);
            std::array<vpn3::Point, 2> pointers{pointer, {}};
            std::array<bool, 2> enabled{focused, false};
            std::array<bool, 2> shoot{focused && bindingPressed(shootBinding), false};
            auto held=[&](int binding){
                return focused && (binding<0?IsMouseButtonDown(-1-binding):IsKeyDown(binding));
            };
            bool tc4Down=held(shootBinding);
            bool pedal=held(reloadBinding) || (focused && bindingPressed(reloadBinding));
            std::array<bool,2> reload{pedal,false};
            std::array<bool,2> start{focused && bindingPressed(startBinding),false};
            uint32_t coins=focused && !freePlay && bindingPressed(coinBinding)?1u:0u;
            vpn3::Point mouseAimOffset{};
#ifdef PS2X_HAVE_KZGS
            std::array<bool,2> drawSight{};
            const auto now=std::chrono::steady_clock::now();
            const double seconds=std::chrono::duration<double>(now-lastAimPoll).count();
            lastAimPoll=now;
            const bool mouseMoved=std::hypot(pointer.x-priorPointer.x,pointer.y-priorPointer.y)>1.;
            priorPointer=pointer;
            kzgsSetLightGunSetup(device.setup);
            if(rawMode || dedicatedPad){
                enabled[0]=drawSight[0]=device.active;
                padOwnsPlayerOne=dedicatedPad;
                if(dedicatedPad){
                    static vpn3::Point cursor{.5,.5};
                    cursor=vpn3::gyro_aim(vpn3::move_pad_aim(cursor,{device.x,device.y},seconds,tc4wide::wideOutput()),device.turnX,device.turnY,device.center,tc4wide::wideOutput());
                    pointers[0]={viewport.x+cursor.x*viewport.width,viewport.y+cursor.y*viewport.height};
                }
                shoot[0]=(device.pressed&1)!=0;
                tc4Down=(device.held&1)!=0;
                pedal=((device.held|device.pressed)&2)!=0;
                start[0]=(device.pressed&8)!=0;
                coins=(!freePlay && (device.pressed&4))?1u:0u;
            }else{
                auto& pad=pads[0];
                const auto stick=pad.stick(assigned);
                if(!autoPad || pad.index<0 || !focused || mouseMoved || shoot[0] || tc4Down || pedal)
                    padOwnsPlayerOne=false;
                else if(std::hypot(stick.x,stick.y)>.20 || padAction(vpn3::PadShoot,false) ||
                        padAction(vpn3::PadReload,false) || padAction(vpn3::PadStart,true))
                    padOwnsPlayerOne=true;
                if(autoPad && focused){
                    if(!freePlay && padAction(vpn3::PadCoin,true))coins=1;
                    start[0]|=padAction(vpn3::PadStart,true);
                }
                if(padOwnsPlayerOne){
                    pad.aim=vpn3::move_pad_aim(pad.aim,stick,seconds,tc4wide::wideOutput());
                    pointers[0]={viewport.x+pad.aim.x*viewport.width,viewport.y+pad.aim.y*viewport.height};
                    drawSight[0]=true;
                    shoot[0]=padAction(vpn3::PadShoot,true);
                    tc4Down=padAction(vpn3::PadShoot,false);
                    pedal=padAction(vpn3::PadReload,false);
                }
            }
            const bool cycle=(rawMode || dedicatedPad) ? device.active && (device.pressed&128u) :
                focused && ((nextWeaponBinding && bindingPressed(nextWeaponBinding)) ||
                            (autoPad && padAction(vpn3::PadNextWeapon,true)));
            if(tc4Cabinet && cycle && tc4Playing.load())tc4NextWeapon.store(true);
            const bool scaledMouseSight = pauseSettings.sight >= vpn3::HighContrastSight ||
                pauseSettings.sightSize[0] != 100 || pauseSettings.sightThickness[0] != 100;
            const bool mouseAims = !padOwnsPlayerOne;
            if (mouseAims)
                mouseAimOffset = {static_cast<double>(pauseSettings.mouseAimOffsetX),
                                  static_cast<double>(pauseSettings.mouseAimOffsetY)};
            const bool mouseOverlay = (scaledDesktop && mouseAims) ||
                (gpuPresentation && !rawMode && scaledMouseSight && focused && mouseAims &&
                pointer.x >= viewport.x && pointer.y >= viewport.y &&
                pointer.x < viewport.x + viewport.width && pointer.y < viewport.y + viewport.height);
            drawSight[0] |= mouseOverlay;
            const bool hideCursor = padOwnsPlayerOne || rawMode || mouseOverlay ||
                (focused && (hideAim || pauseSettings.sight == vpn3::HiddenSight));
            if (gpuPresentation && cursorHidden != hideCursor)
            {
                cursorHidden = hideCursor;
                if (cursorHidden)
                    HideCursor();
                else
                    ShowCursor();
            }
#endif
            ps2x::iop::ArcadeGuns guns;
            std::array<vpn3::Aim, 2> aims{};
            for (size_t seat = 0; seat < guns.size(); ++seat)
            {
                auto &trigger = triggers[seat];
#ifdef PS2X_HAVE_KZGS
                if (gpuPresentation)
                {
                    const auto &point = pointers[seat];
                    if (!hideAim && drawSight[seat] && screenWidth > 0 && screenHeight > 0 &&
                        point.x >= 0 && point.x < screenWidth && point.y >= 0 && point.y < screenHeight)
                        kzgsSetArcadeCrosshair(static_cast<int>(seat), seat == 0 ? pauseSettings.sight : pauseSettings.p2Sight,
                                             static_cast<float>(point.x / screenWidth), static_cast<float>(point.y / screenHeight),
                                             pauseSettings.sightSize[seat], pauseSettings.sightThickness[seat]);
                    else
                        kzgsSetArcadeCrosshair(static_cast<int>(seat));
                }
#endif
                if (!enabled[seat])
                {
                    trigger = {};
                    if (seat == 0)
                        tc4Shoot = {};
                    startUntil[seat] = 0u;
                    continue;
                }
                auto &aim = aims[seat];
                const vpn3::Point shotOffset = seat == 0 ? mouseAimOffset : vpn3::Point{};
                aim = tc4Cabinet ? tc4wide::sample(pointers[seat],viewport,curvature,shotOffset,tc4wide::active.load()) :
                    vpn3::sample_aim(pointers[seat], {1.0, 1.0}, viewport,
                                      tc4Cabinet ? 0.0 : 0.01, curvature, shotOffset);
                if (tc4Cabinet)
                {
                    if (seat == 0)
                    {
                        if (start[seat])
                            startUntil[seat] = frame + 16u;
                        const bool firing = tc4Shoot.update(frame, shoot[seat], tc4Down);
                        // Preserve the sampled position for short taps. Track movement during a hold.
                        if (shoot[seat])
                            trigger.update(frame, aim, true, false, true);
                        const auto &position = !tc4Down && trigger.active(frame) ? trigger.shot() : aim;
                        const bool canControl=(rawMode || dedicatedPad) ? device.active : focused;
                        guns[seat] = tc4Gun(position, firing, frame < startUntil[seat],
                            tc4::pedalState(pedal,pauseSettings.pedalHide,tc4Playing.load(),canControl));
                        if (tc4Service() && focused)
                            guns[seat].buttons |= tc4ServiceKeys(IsKeyDown(KEY_UP), IsKeyDown(KEY_DOWN),
                                                                IsKeyDown(KEY_ENTER));
                    }
                    continue;
                }
                aim = applyVpn3Calibration(aim, seat);
                trigger.update(frame, aim, shoot[seat], reload[seat], true);
                if (start[seat])
                    startUntil[seat] = frame + 16u;
                const bool firing = trigger.active(frame);
                guns[seat] = vpn3Gun(firing ? trigger.shot() : aim, firing, frame < startUntil[seat]);
            }
            if (practiceChapter && s_vpn3PracticeStart.load(std::memory_order_relaxed))
                guns[0].buttons |= VPN3_START;
            if(tc4Cabinet)tc4PublishGun(guns[0]);
            m_iopSubsystem->setArcadeControls(guns, coins);
            const auto &aim = aims[0];
            const bool showSight = focused && aim.on_screen;
            if (!gpuPresentation && cursorHidden != showSight)
            {
                if (showSight)
                    HideCursor();
                else
                    ShowCursor();
                cursorHidden = showSight;
            }
            if (!gpuPresentation && !hideAim && showSight && pauseSettings.sight != vpn3::HiddenSight)
            {
                DrawCircleLines(static_cast<int>(aim.cursor.x), static_cast<int>(aim.cursor.y), 6.0f, WHITE);
                DrawCircle(static_cast<int>(aim.cursor.x), static_cast<int>(aim.cursor.y), 1.0f, WHITE);
            }
        }
        if (!gpuPresentation && m_debugUiInitialized && m_debugUiDrawCallback)
        {
            m_debugUiDrawCallback(*this, m_debugUiUserData);
        }
        if (gpuPresentation)
        {
#if defined(_WIN32) && defined(PS2X_HAVE_KZGS)
            if (tc4LowLatency() && arcadePlay && !hiddenProbe)
                vpn3::waitForCabinetInput();
            else
#endif
                WaitTime(1.0 / 120.0);
        }
        else
            EndDrawing();

        if (WindowShouldClose())
        {
            RUNTIME_LOG("[run] window close requested, breaking out of loop");
            requestStop();
            break;
        }
    }

    requestStop();
#ifdef PS2X_HAVE_KZGS
    if ((retryPractice || pauseSettings != savedPauseSettings) && !saveVpn3PauseSettings(pauseFile, pauseSettings))
        std::fprintf(stderr, "[VPN3 PAUSE] could not save menu settings\n");
    spu2AudioSetPaused(false);
#endif
    if (gameThread.joinable())
    {
        gameThread.join();
    }
    ps2Vif1WorkerShutdown();
#ifdef PS2X_HAVE_KZGS
    tc4gyro(0,GyroStop,nullptr);
    ps2x::hardware_gs::close();
#endif

    if (m_debugUiInitialized && m_debugUiShutdownCallback)
    {
        m_debugUiShutdownCallback(*this, m_debugUiUserData);
        m_debugUiInitialized = false;
    }
    UnloadTexture(frameTex);
#if defined(PS2X_HAVE_KZGS) && defined(_WIN32)
    desktopSight.reset();
#endif
    CloseWindow();

    RUNTIME_LOG("[run] exiting loop");
#ifdef PS2X_HAVE_KZGS
    if (retryPractice)
    {
        std::cout.flush();
        std::cerr.flush();
        std::_Exit(VPN3_PRACTICE_RETRY_STATUS);
    }
#endif
}

#pragma once

#include <array>
#include <vector>
#include <cstdint>
#include <string_view>

namespace vpn3
{
	enum Control { Shoot, Reload, Coin, Start, Fullscreen, Screenshot, NextWeapon, AimLeft, AimUp, AimDown, AimRight, ControlCount };
	struct ControlBinding
	{
		const char* id;
		const char* environment;
		const char* label;
		int defaultKey;
	};
	inline constexpr std::array<ControlBinding, ControlCount> controlBindings{{
		{"shoot", "VPN3_BIND_SHOOT", "Shoot", -1},
		{"reload", "VPN3_BIND_RELOAD", "Pedal", -2},
		{"coin", "VPN3_BIND_COIN", "Insert coin", 53},
		{"start", "VPN3_BIND_START", "Start", 257},
		{"fullscreen", "VPN3_BIND_FULLSCREEN", "Fullscreen", 300},
		{"screenshot", "VPN3_BIND_SCREENSHOT", "Screenshot", 301},
		{"next_weapon", "VPN3_BIND_NEXT_WEAPON", "Next weapon", 0},
        {"aim_left", "VPN3_BIND_AIM_LEFT", "Aim left", 0},
        {"aim_up", "VPN3_BIND_AIM_UP", "Aim up", 0},
        {"aim_down", "VPN3_BIND_AIM_DOWN", "Aim down", 0},
        {"aim_right", "VPN3_BIND_AIM_RIGHT", "Aim right", 0},
	}};
	enum Sight { StandardSight, BlueCircleSight, RedSquareSight, HighContrastSight, CustomSight, HiddenSight };
	inline constexpr std::array<std::string_view, 6> sights{"standard", "blue-circle", "red-square", "high-contrast", "custom", "off"};
	inline constexpr int maxSightSize = 250;
	inline constexpr int maxSightThickness = 300;
	inline constexpr int maxMouseAimOffset = 64;
	enum PlayerMode { Automatic, MouseAndController, TwoLightGuns, SinglePlayer, RawRelative };
	enum PadAction { PadShoot, PadReload, PadCoin, PadStart, PadPause, PadNextWeapon, PadActionCount };
	struct PadBinding
	{
		const char* id;
		const char* environment;
		const char* label;
		const char* defaultLabel;
		uint32_t defaultButtons;
	};
	inline constexpr const char* padButtonNames[] = {
		"Default", "D-pad Up", "D-pad Right", "D-pad Down", "D-pad Left", "Y / Triangle",
		"B / Circle", "A / Cross", "X / Square", "LB / L1", "LT / L2", "RB / R1", "RT / R2",
		"View / Select", "Guide", "Start / Options", "L3", "R3"
	};
	inline constexpr int padButtonCount = sizeof(padButtonNames) / sizeof(padButtonNames[0]);
	inline constexpr uint32_t padButtonMask(int button) { return button ? 1u << button : 0u; }
	inline constexpr std::array<PadBinding, PadActionCount> padBindings{{
		{"p2_shoot", "VPN3_P2_SHOOT", "Shoot", "Default (RT / A)", padButtonMask(12) | padButtonMask(7)},
		{"p2_reload", "VPN3_P2_RELOAD", "Pedal", "Default (LT / B)", padButtonMask(10) | padButtonMask(6)},
		{"p2_coin", "VPN3_P2_COIN", "Insert coin", "Default (View)", padButtonMask(13)},
		{"p2_start", "VPN3_P2_START", "Start", "Default (Start)", padButtonMask(15)},
		{"p2_pause", "VPN3_P2_PAUSE", "Pause", "Default (Y)", padButtonMask(5)},
		{"p2_next_weapon", "VPN3_P2_NEXT_WEAPON", "Next weapon", "Unassigned", 0}
	}};

	inline constexpr uint32_t padActionMask(const std::array<int, PadActionCount>& buttons, PadAction action)
	{
		if (buttons[action])
			return padButtonMask(buttons[action]);
		uint32_t available = padBindings[action].defaultButtons;
		for (int button : buttons)
			available &= ~padButtonMask(button);
		return available;
	}

	inline constexpr bool validBinding(int key)
	{
		return (key >= -5 && key <= -1) || key == 32 || (key >= 48 && key <= 57) ||
			(key >= 65 && key <= 90) || (key >= 257 && key <= 269) ||
			(key >= 290 && key <= 301) || (key >= 340 && key <= 342) || (key >= 344 && key <= 346);
	}
}

struct KzgsPauseSettings
{
	int master = 100;
	int music = 100;
	int voice = 100;
	int effects = 100;
	int crt = 0;
	bool fxaa = false;
	int af = 0;
	int border = 0;
	bool showFps = false;
	int resolution = 0;
    int sharpness = 0;
    int bloom = 0;
	int sight = 0;
	std::array<int, vpn3::ControlCount> bindings{-1, -2, 53, 257, 300, 301};
	int playerMode = 0;
	int p2Sight = 2;
	std::array<int, vpn3::PadActionCount> p2Buttons{};
	bool vsync = false;
	std::array<int, 2> sightSize{100, 100};
	std::array<int, 2> sightThickness{100, 100};
	int mouseAimOffsetX = 0;
	int mouseAimOffsetY = 0;

	bool guideFocus = true;
	bool hdUI = false;
	bool dumpHud = false;
    bool dumpAllHud = false;
	int arcadeSafe = 0;
    bool secondCabinet = false;
    bool keyboardOnly = false;
    std::array<int, vpn3::ControlCount> extraBindings{345,344,54,50,300,301,0,263,265,264,262};
    std::array<int, vpn3::PadActionCount> p1Buttons{};
    auto& activePad() { return secondCabinet ? p2Buttons : p1Buttons; }
    const auto& activePad() const { return secondCabinet ? p2Buttons : p1Buttons; }

    bool localProfiles = false;
    std::array<int, vpn3::ControlCount> peerPointer{-1,-2,53,257,300,301};
    std::array<int, vpn3::ControlCount> peerKeyboard{345,344,54,50,300,301,0,263,265,264,262};
    static constexpr std::array<int, vpn3::ControlCount> firstKeyboard{341,340,53,257,300,301,0,65,87,83,68};
    auto& keysFor(bool second, bool keyboard) {
        if (second != secondCabinet) return keyboard ? peerKeyboard : peerPointer;
        return keyboard == keyboardOnly ? bindings : extraBindings;
    }

	std::array<int, 2> sensitivity{100, 100};
    bool cabinetOutputs = false;
    bool pedalHide = false;
    int windowMode = 0;
	bool operator==(const KzgsPauseSettings&) const = default;
};

struct KzgsPauseMenuState
{
    bool editSecond = false;
    bool p1Keyboard = false;
    bool p2Keyboard = true;
    bool saveFailed = false;
    int lastPanel = 0;
    bool returnToKeys = false;
    int testPanel = 0;
    bool keyboardMap() const { return editSecond ? p2Keyboard : p1Keyboard; }
	int binding = vpn3::ControlCount;
	int conflict = vpn3::ControlCount;
	bool unsupportedBinding = false;
	bool confirmQuit = false;
	int practiceChapter = 0;
    bool inputTest = false;
    bool chooseTest = false;
    // 0 = current input, 1 = mixed, 2 = XInput, 3 = absolute, 4 = relative.
    int testLayout = 0;
    int currentChapter = 0;
    int selectedChapter = 0;
    bool practiceLives = false;
    bool practiceAmmo = false;
    bool chapterLinked = false;
    bool chapterReady = false;
    bool practiceReady = false;
    int outputStatus = 0;
    bool chapterPeer = false;
};

// A frame of the diagnostic overlay. Never serialized or forwarded to the guest.
struct TC4InputTest
{
    bool waiting=false, setup=false, wide=false, active=false, onScreen=false;
    const char* source="";
    const char* status="";
    float x=0,y=0,w=1,h=1,aimX=0,aimY=0;
    float shotX=-1,shotY=-1,exitProgress=0;
    unsigned held=0, seen=0, pulse=0, mouse=0, pad=0, arrows=0;
    int lastKey=0;
    std::array<unsigned,8> count{};
    bool showMouse=false, showPad=false, showKeys=false;
};

struct KzgsPauseInput
{
	enum Key { Tab, Left, Right, Up, Down, Enter, Space, Shift, Count };
	enum Pad { PadLeft, PadRight, PadUp, PadDown, PadAccept, PadBack, PadPrevious, PadNext, PadCount };
	std::array<bool, Count> keys{};
	std::array<bool, PadCount> pad{};
	float x = -1;
	float y = -1;
	float wheel = 0;
	bool click = false;
	bool opening = false;
	int binding = 0;
	bool cancel = false;
	bool gamepad = false;
    const TC4InputTest* test = nullptr;
    const TC4InputTest* secondTest = nullptr;
};

struct KzgsPauseCapture
{
	struct FaderDrag
	{
		float startX = -1;
		float targetX = -1;
		float y = -1;
	};
	std::vector<uint8_t> pixels;
	int width = 0;
	int height = 0;
	float resumeX = -1;
	float resumeY = -1;
	float quitX = -1;
	float quitY = -1;
	float retryX = -1;
	float retryY = -1;
	FaderDrag masterDrag;
};

enum class KzgsPauseAction { None, Resume, Quit, RetryPractice, LoadChapter };

// Redraw the existing game frame and menu without submitting a guest vblank.
KzgsPauseAction kzgsPresentPauseMenu(KzgsPauseSettings& settings, KzgsPauseMenuState& menu, const KzgsPauseInput& input,
	KzgsPauseCapture* capture = nullptr);
void kzgsDismissPauseMenu();
void kzgsSetArcadeCrosshair(int seat, int style = -1, float x = 0, float y = 0,
	int size = 100, int thickness = 100);
void kzgsSetLightGunSetup(int player);

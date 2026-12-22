// kzgs shim: ImGuiManager / FullscreenUI replacements.
// The GS devices always call ImGui::Render() when presenting, so a live ImGui context is required. kzgs creates a
// minimal context for diagnostics and the Vampire Night pause menu.
// SPDX-License-Identifier: GPL-3.0+

#include "ImGui/FullscreenUI.h"
#include "ImGui/ImGuiManager.h"
#include "GS/GS.h"
#include "GS/Renderers/Common/GSDevice.h"
#include "kzgs_internal.h"
#include "tc4_pause.h"
#include "../../../../../system256/tc4-link/gyro_api.h"
#include "kzgs_vpn3_lightgun_frame.h"
#include "tc4_crt.h"

#include "common/FileSystem.h"
#include "common/Image.h"
#include "common/Timer.h"

#include "imgui.h"
#include "imgui_freetype.h"
#include "imgui_internal.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <vector>
#include <string>

// GImGui is renamed to KzGImGui by kzgs_imgui_rename.h, which makes imgui.cpp skip its own definition.
ImGuiContext* GImGui = nullptr;

static Common::Timer s_last_render_time;
static ImFont* s_pause_font = nullptr;
static ImFont* s_pause_heading = nullptr;

namespace
{
	struct PauseFrame
	{
		KzgsPauseSettings& settings;
		KzgsPauseMenuState& menu;
		const KzgsPauseInput& input;
		KzgsPauseCapture* capture;
		KzgsPauseAction action = KzgsPauseAction::None;
	};
	PauseFrame* s_pause_frame = nullptr;
	KzgsPauseCapture* s_pause_capture = nullptr;
	std::array<std::atomic<uint64_t>, 2> s_crosshairs{};
	std::array<std::unique_ptr<GSTexture>, 2> s_custom_sights;
	std::atomic<int> s_lightgun_setup{0};

	void LoadCustomSight(int seat)
	{
		const auto* path =
#ifdef _WIN32
			_wgetenv(seat == 0 ? L"VPN3_CUSTOM_CROSSHAIR" : L"VPN3_P2_CUSTOM_CROSSHAIR");
#else
			std::getenv(seat == 0 ? "VPN3_CUSTOM_CROSSHAIR" : "VPN3_P2_CUSTOM_CROSSHAIR");
#endif
		if (!path || !*path || !g_gs_device)
			return;
		const auto filename = std::filesystem::path(path).u8string();
		const char* name = reinterpret_cast<const char*>(filename.c_str());
		auto file = FileSystem::OpenManagedCFile(name, "rb");
		std::array<uint8_t, 24> header{};
		const auto dimension = [&](size_t i) {
			return (uint32_t(header[i]) << 24) | (uint32_t(header[i + 1]) << 16) |
				(uint32_t(header[i + 2]) << 8) | header[i + 3];
		};
		RGBA8Image image;
		if (file && std::fread(header.data(), 1, header.size(), file.get()) == header.size() &&
			std::memcmp(header.data(), "\x89PNG\r\n\x1a\n", 8) == 0 &&
			std::memcmp(header.data() + 12, "IHDR", 4) == 0 &&
			dimension(16) > 0 && dimension(16) <= 512 && dimension(20) > 0 && dimension(20) <= 512 &&
			std::fseek(file.get(), 0, SEEK_SET) == 0 && image.LoadFromFile("crosshair.png", file.get()))
		{
			const int width = static_cast<int>(image.GetWidth()), height = static_cast<int>(image.GetHeight());
			std::unique_ptr<GSTexture> texture(g_gs_device->CreateTexture(width, height, 1, GSTexture::Format::Color));
			if (texture && texture->Update(GSVector4i(0, 0, width, height), image.GetPixels(), image.GetPitch()))
			{
				s_custom_sights[seat] = std::move(texture);
				std::fprintf(stderr, "[VPN3 SIGHT] loaded Player %d custom PNG (%d x %d)\n", seat + 1, width, height);
				return;
			}
		}
		std::fprintf(stderr, "[VPN3 SIGHT] could not load Player %d custom PNG\n", seat + 1);
	}

	void DrawLightGunSetup()
	{
		const int player = s_lightgun_setup.load(std::memory_order_relaxed);
		if (!player)
			return;
		const char* text = player < 0 ? "Raw Input unavailable. Select another input mode." :
			player == 1 ? "Player 1: press the left button on your device" :
			"Player 2: press the left button on your device";
		const ImVec2 display = ImGui::GetIO().DisplaySize;
		ImFont* font = s_pause_font ? s_pause_font : ImGui::GetFont();
		const float size = std::clamp(display.y / 33.0f, 16.0f, 60.0f);
		const ImVec2 ext = font->CalcTextSizeA(size, display.x * 0.88f, display.x * 0.88f, text);
		const ImVec2 pos((display.x - ext.x) * 0.5f, display.y * 0.08f);
		auto* draw = ImGui::GetForegroundDrawList();
		draw->AddRectFilled(ImVec2(pos.x - size, pos.y - size * 0.4f),
			ImVec2(pos.x + ext.x + size, pos.y + ext.y + size * 0.4f), IM_COL32(5, 23, 45, 238), size * 0.3f);
		draw->AddText(font, size, pos, IM_COL32(176, 236, 255, 255), text, nullptr, display.x * 0.88f);
	}

	void DrawArcadeCrosshairs()
	{
		const ImVec2 viewport = ImGui::GetIO().DisplaySize;
		const float base = std::clamp(viewport.y / 72.0f, 9.0f, 27.0f);
		for (size_t seat = 0; seat < s_crosshairs.size(); ++seat)
		{
			const uint64_t value = s_crosshairs[seat].load(std::memory_order_relaxed);
			if (!value)
				continue;
			auto* draw = ImGui::GetForegroundDrawList();
			int style = static_cast<int>((value >> 32) & 0xFF) - 1;
			const float radius = base * static_cast<float>((value >> 40) & 0x1FF) / 100.0f;
			const float line_weight = static_cast<float>((value >> 49) & 0x1FF) / 100.0f;
			const ImVec2 pos(static_cast<float>((value >> 16) & 0xFFFF) * viewport.x / 65535.0f,
				static_cast<float>(value & 0xFFFF) * viewport.y / 65535.0f);
			if (style == vpn3::CustomSight)
			{
				if (const auto& texture = s_custom_sights[seat])
				{
					const auto size = texture->GetSize();
					const float scale = 1.28f * radius / static_cast<float>(std::max(size.x, size.y));
					const ImVec2 half(size.x * scale, size.y * scale);
					draw->AddImage(reinterpret_cast<ImTextureID>(texture->GetNativeHandle()),
						ImVec2(pos.x - half.x, pos.y - half.y), ImVec2(pos.x + half.x, pos.y + half.y));
					continue;
				}
				style = vpn3::HighContrastSight;
			}
			const int r = style == 1 ? 64 : 251, g = style == 2 ? 72 : 206, b = style == 2 ? 95 : 255;
			const auto draw_shape = [&](float offset, float thickness, ImU32 color) {
				const float length = radius + offset;
				if (style == 1)
					draw->AddCircle(pos, length, color, 0, thickness);
				if (style == 2)
					draw->AddRect(ImVec2(pos.x - length, pos.y - length), ImVec2(pos.x + length, pos.y + length), color, 0, thickness);
				draw->AddLine(ImVec2(pos.x - length * 1.28f, pos.y), ImVec2(pos.x + length * 1.28f, pos.y), color, thickness);
				draw->AddLine(ImVec2(pos.x, pos.y - length * 1.28f), ImVec2(pos.x, pos.y + length * 1.28f), color, thickness);
			};
			if (style == vpn3::HighContrastSight)
			{
				draw_shape(0, radius * 0.26f * line_weight + 1.0f, IM_COL32(0, 0, 0, 255));
				draw_shape(0, radius * 0.15f * line_weight, IM_COL32(255, 255, 255, 255));
				continue;
			}
			if (style != vpn3::StandardSight)
			{
				draw_shape(0, radius * 0.41f * line_weight, IM_COL32(r, g, b, 27));
				draw_shape(0, radius * 0.25f * line_weight, IM_COL32(r, g, b, 70));
			}
			draw_shape(0, radius * 0.11f * line_weight, IM_COL32(r, g, b, 236));
			draw->AddCircleFilled(pos, radius * 0.10f, IM_COL32(255, 247, 241, 252));
		}
	}

	void RememberButton(float& x, float& y)
	{
		const ImVec2 a = ImGui::GetItemRectMin();
		const ImVec2 b = ImGui::GetItemRectMax();
		x = (a.x + b.x) * 0.5f;
		y = (a.y + b.y) * 0.5f;
	}

	void CapturePauseFrame(const uint8_t* rgba, int width, int height)
	{
		s_pause_capture->width = width;
		s_pause_capture->height = height;
		s_pause_capture->pixels.assign(rgba, rgba + static_cast<size_t>(width) * height * 4);
	}

	std::string BindingName(int key)
	{
		if ((key >= '0' && key <= '9') || (key >= 'A' && key <= 'Z'))
			return std::string(1, static_cast<char>(key));
		if (key >= 290 && key <= 301)
			return "F" + std::to_string(key - 289);
		switch (key)
		{
			case 0: return "Unassigned";
			case -1: return "Left mouse button";
			case -2: return "Right mouse button";
			case -3: return "Middle mouse button";
			case -4: return "Mouse 4";
			case -5: return "Mouse 5";
			case 32: return "Space";
			case 257: return "Enter";
			case 258: return "Tab";
			case 259: return "Backspace";
			case 260: return "Insert";
			case 261: return "Delete";
			case 262: return "Right arrow";
			case 263: return "Left arrow";
			case 264: return "Down arrow";
			case 265: return "Up arrow";
			case 266: return "Page Up";
			case 267: return "Page Down";
			case 268: return "Home";
			case 269: return "End";
			case 340: return "Left Shift";
			case 341: return "Left Ctrl";
			case 342: return "Left Alt";
			case 344: return "Right Shift";
			case 345: return "Right Ctrl";
			case 346: return "Right Alt";
			default: return "Unassigned";
		}
	}

	void CaptureBinding(PauseFrame& frame)
	{
		auto& menu = frame.menu;
		const int key = frame.input.binding;
        if (!frame.input.cancel)
        {
            if (!key) return;
            const bool keyboard = menu.keyboardMap();
            menu.unsupportedBinding = !vpn3::validBinding(key) || (keyboard && key < 0);
            menu.conflict = vpn3::ControlCount;
            auto& bindings = frame.settings.keysFor(menu.editSecond, keyboard);
            const auto match = std::find(bindings.begin(), bindings.end(), key);
            if (match != bindings.end() && match - bindings.begin() != menu.binding)
                menu.conflict = static_cast<int>(match - bindings.begin());
            if (menu.unsupportedBinding || menu.conflict != vpn3::ControlCount) return;
            bindings[menu.binding] = key;
        }
        // Keep the selected player, device bank and chapter/practice state.
        menu.binding = menu.conflict = vpn3::ControlCount;
        menu.unsupportedBinding = false;
        menu.returnToKeys = true;
    }

	void DrawMixerFader(const char* label, int& volume, int maximum, float scale,
		KzgsPauseCapture::FaderDrag* capturedDrag = nullptr)
	{
		const ImVec2 row = ImGui::GetCursorScreenPos();
		const float width = ImGui::GetContentRegionAvail().x;
		const float capWidth = 27.0f * scale;
		const float capHeight = 14.0f * scale;
		ImGui::TextUnformatted(label);

		// Let ImGui handle mouse, keyboard and controller input while drawing our own fader.
		ImGui::PushID(label);
		ImGui::SetNextItemWidth(width);
		ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, capWidth);
		ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0, 3 * scale));
		ImGui::PushStyleColor(ImGuiCol_FrameBg, IM_COL32(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, IM_COL32(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_FrameBgActive, IM_COL32(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_SliderGrab, IM_COL32(0, 0, 0, 0));
		ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, IM_COL32(0, 0, 0, 0));
		ImGui::SliderInt("##volume", &volume, 0, maximum, "", ImGuiSliderFlags_NoInput);
		ImGui::PopStyleColor(5);
		ImGui::PopStyleVar(2);
		ImGui::PopID();

		const ImVec2 start = ImGui::GetItemRectMin();
		const ImVec2 end = ImGui::GetItemRectMax();
		const float y = (start.y + end.y) * 0.5f;
		// SliderBehavior in Dear ImGui insets the grab by two pixels at the ends.
		const float inset = 2.0f + capWidth * 0.5f;
		const float minX = start.x + inset;
		const float maxX = end.x - inset;
		const float x = ImLerp(minX, maxX, static_cast<float>(volume) / maximum);
		if (capturedDrag)
			*capturedDrag = {x, ImLerp(minX, maxX, 0.6f), y};

		char readout[12];
		std::snprintf(readout, sizeof(readout), "%d%%", volume);
		auto* draw = ImGui::GetWindowDrawList();
		draw->AddText(ImVec2(end.x - ImGui::CalcTextSize(readout).x, row.y), IM_COL32(82, 218, 255, 255), readout);
		draw->AddRectFilled(ImVec2(start.x + 2, y - 2 * scale), ImVec2(end.x - 2, y + 2 * scale),
			IM_COL32(27, 57, 85, 255), scale);
		draw->AddRect(ImVec2(start.x + 2, y - 2 * scale), ImVec2(end.x - 2, y + 2 * scale),
			IM_COL32(43, 94, 135, 255), scale, scale);

		const ImVec2 top(x - capWidth * 0.5f, y - capHeight * 0.5f);
		const ImVec2 bottom(x + capWidth * 0.5f, y + capHeight * 0.5f);
		const bool highlighted = ImGui::IsItemHovered() || ImGui::IsItemActive() || ImGui::IsItemFocused();
		const ImU32 face = highlighted ? IM_COL32(165, 240, 255, 255) : IM_COL32(82, 218, 255, 255);
		const ImU32 shine = highlighted ? IM_COL32(217, 252, 255, 255) : IM_COL32(163, 239, 255, 255);
		draw->AddRectFilled(ImVec2(top.x, top.y + scale), ImVec2(bottom.x, bottom.y + scale),
			IM_COL32(2, 18, 38, 255), scale);
		draw->AddRectFilled(top, bottom, face, scale);
		draw->AddLine(ImVec2(top.x + scale, top.y + scale), ImVec2(bottom.x - scale, top.y + scale), shine, scale);
		draw->AddLine(ImVec2(top.x + scale, bottom.y - scale), ImVec2(bottom.x - scale, bottom.y - scale),
			IM_COL32(15, 94, 143, 255), scale);
		for (const float offset : {-4.0f, 0.0f, 4.0f})
		{
			const float gripX = x + offset * scale;
			draw->AddLine(ImVec2(gripX, top.y + 3 * scale), ImVec2(gripX, bottom.y - 3 * scale),
				IM_COL32(15, 74, 107, 255), scale);
			draw->AddLine(ImVec2(gripX + scale, top.y + 3 * scale), ImVec2(gripX + scale, bottom.y - 3 * scale),
				shine, scale);
		}
	}

	void DrawAudio(PauseFrame& frame, float scale)
	{
		auto& settings = frame.settings;
		DrawMixerFader("Master volume", settings.master, 400, scale, frame.capture ? &frame.capture->masterDrag : nullptr);
		DrawMixerFader("Music", settings.music, 100, scale);
		DrawMixerFader("Voices", settings.voice, 100, scale);
		DrawMixerFader("Sound effects", settings.effects, 100, scale);
		ImGui::Checkbox("Guide speaker (close voice)", &settings.guideFocus);
	}

	void DrawDisplay(KzgsPauseSettings& settings, float width)
	{
		ImGui::PushItemWidth(width);
        if (vpn3::splitScreen() != vpn3::SplitScreen::Off) {
            ImGui::TextDisabled("Fullscreen Split-Screen (%s)  /  Change in launcher",
                                vpn3::splitScreen()==vpn3::SplitScreen::Fit ? "Fit" : "Fill");
        } else if (std::getenv("TC4_LINK_LOCAL")) {
            int tile = settings.windowMode == 2 ? 1 : 0;
            if (ImGui::Combo("Window mode", &tile, "Borderless\0Windowed\0"))
                settings.windowMode = tile ? 2 : 0;
        } else {
            ImGui::Combo("Window mode", &settings.windowMode, "Borderless\0Fullscreen\0Windowed\0");
        }
		ImGui::Combo("Resolution", &settings.resolution, "Original\0" "720p\0" "1080p\0" "4K\0" "6x (3840 x 2688)\0" "2560 x 1080\0" "3440 x 1440\0");
		ImGui::Combo("Aspect ratio", &settings.arcadeSafe, "4:3 Original\0" "16:9 Arcade Safe 2\0" "21:9 Solo (Preview)\0");
        ImGui::TextDisabled("Display changes apply on resume.");
		ImGui::Spacing();
		ImGui::Combo("CRT preset", &settings.crt, [](void*, int index) { return vpn3::crtProfiles[index].label; },
			nullptr, static_cast<int>(vpn3::crtProfiles.size()));
        ImGui::Combo("Bloom", &settings.bloom, "Original\0Reduced\0Off\0");
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Adjust the glow around bright scenery. CRT effects are separate.");
		constexpr int af_levels[] = {0, 2, 4, 8, 16};
		int af = static_cast<int>(std::find(std::begin(af_levels), std::end(af_levels), settings.af) - std::begin(af_levels));
		ImGui::SliderInt("Sharpness (CAS)", &settings.sharpness, 0, 100,
            settings.sharpness ? "%d%%" : "Off", ImGuiSliderFlags_AlwaysClamp);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Contrast Adaptive Sharpening. Set to 0 to turn it off.");
        if (ImGui::Combo("Anisotropic filtering", &af, "Off\0" "2x\0" "4x\0" "8x\0" "16x\0"))
			settings.af = af_levels[af];
		int border = settings.border / 50;
        const char* mode=std::getenv("TC4_LINK_INPUT");
        if (ImGui::Combo("Light gun border", &border, mode && *mode=='s' ?
            "Auto (Sinden)\0Thin\0Normal\0Thick\0" : "Off\0Thin\0Normal\0Thick\0"))
			settings.border = border * 50;
		ImGui::PopItemWidth();
		ImGui::Checkbox("FXAA", &settings.fxaa);
		ImGui::SameLine(width + ImGui::GetStyle().WindowPadding.x);
		ImGui::Checkbox("Show FPS", &settings.showFps);
		ImGui::Checkbox("VSync", &settings.vsync);
		ImGui::SameLine(width + ImGui::GetStyle().WindowPadding.x);
		ImGui::Checkbox("HD UI", &settings.hdUI);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Load PNG or RGBA replacements from system256/hd-ui. Upscale remaining HUD sheets locally.");
        ImGui::Checkbox("Dump HUD textures", &settings.dumpHud);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Save original HUD sheets as PNGs in system256/hd-ui/dumps. Existing files are kept.");
        ImGui::SameLine(width + ImGui::GetStyle().WindowPadding.x);
        ImGui::Checkbox("Dump all HUD textures", &settings.dumpAllHud);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Includes normal dumps and additional 2D textures for this cabinet. Enable before loading a stage. May create many PNGs.");
	}

	void DrawSightSettings(KzgsPauseSettings& settings, int seat)
	{
		int& style = seat == 0 ? settings.sight : settings.p2Sight;
        // Keep Custom PNG at its existing index in saved settings.
        const bool custom = s_custom_sights[seat] != nullptr;
        if (style == vpn3::CustomSight && !custom)
            style = vpn3::HighContrastSight;
        int choice = !custom && style == vpn3::HiddenSight ? 4 : style;
        if (ImGui::Combo("Crosshair", &choice, custom ?
                "Standard\0Blue Circle\0Red Square\0High Contrast\0Custom PNG\0Off\0" :
                "Standard\0Blue Circle\0Red Square\0High Contrast\0Off\0"))
            style = !custom && choice == 4 ? int(vpn3::HiddenSight) : choice;
        if (style == vpn3::HiddenSight || seat != 0) return;
        ImGui::SliderInt("Size", &settings.sightSize[seat], 50, vpn3::maxSightSize, "%d%%");
        ImGui::BeginDisabled(style == vpn3::CustomSight);
        ImGui::SliderInt("Thickness", &settings.sightThickness[seat], 50, vpn3::maxSightThickness, "%d%%");
        ImGui::EndDisabled();
	}

    void DrawPlayerKeys(PauseFrame& frame, float width)
    {
        auto& menu=frame.menu;
        auto& settings=frame.settings;
        const bool current=menu.editSecond==settings.secondCabinet;
        ImGui::PushItemWidth(width);
        DrawSightSettings(settings, current ? 0 : 1);
        if(current) {
            if(!std::getenv("TC4_LINK_INPUT"))
                ImGui::Combo("Player input", &settings.playerMode,
                    "Automatic\0Mouse + keyboard\0Light gun (Raw Input)\0Single player (auto)\0Mouse (Raw Input)\0");
        }
        auto& sensitivity=settings.sensitivity[menu.editSecond];
        ImGui::SliderInt("Mouse sensitivity", &sensitivity, 10, 300, "%d%%", ImGuiSliderFlags_AlwaysClamp);
        if(ImGui::Button("Reset to 100%")) sensitivity=100;
        ImGui::SameLine();
        ImGui::TextDisabled("Relative movement only");
        if(current) ImGui::Checkbox("Press pedal to hide / reload", &settings.pedalHide);
        if(current && !(settings.secondCabinet && std::getenv("TC4_LINK_LOCAL"))){
            ImGui::Checkbox("Cabinet outputs (MAME / HOTR)", &settings.cabinetOutputs);
            if(settings.cabinetOutputs)
                ImGui::TextDisabled("%s",menu.outputStatus<0?"Port 8000 unavailable. Close other output servers." :
                    menu.outputStatus==2?"TCP client connected on 127.0.0.1:8000" :
                    menu.outputStatus==1?"Listening on 127.0.0.1:8000":"Resume to start the output server.");
        }
        if(settings.localProfiles) {
            int bank=menu.keyboardMap() ? 0 : 1;
            if(ImGui::Combo("Bindings", &bank, "Keyboard\0Mouse / Raw Input\0"))
                (menu.editSecond ? menu.p2Keyboard : menu.p1Keyboard)=bank==0;
            if(!std::getenv("TC4_LINK_ID"))
                ImGui::TextDisabled(!menu.editSecond && menu.keyboardMap()
                    ? "Shared by Solo (Keyboard) and local co-op." : "Saved for local co-op.");
        } else if(!current || std::getenv("TC4_LINK_INPUT")) {
            ImGui::TextDisabled(menu.keyboardMap() ? "Keyboard" : "Mouse / Raw Input + keyboard");
        }
        ImGui::PopItemWidth();
        ImGui::Spacing();
        auto& keys=settings.keysFor(menu.editSecond,menu.keyboardMap());
        for (const int action : {vpn3::Shoot,vpn3::Reload,vpn3::NextWeapon,vpn3::Coin,vpn3::Start,
                                 vpn3::Fullscreen,vpn3::Screenshot,vpn3::AimLeft,vpn3::AimUp,vpn3::AimDown,vpn3::AimRight})
        {
            if(action>=vpn3::AimLeft && !menu.keyboardMap()) break;
			ImGui::PushID(action);
			const auto label = BindingName(keys[action]) + "###binding";
			if (ImGui::Button(label.c_str(), ImVec2(width, 0)))
				frame.menu.binding = action;
			ImGui::SameLine();
			ImGui::TextUnformatted(vpn3::controlBindings[action].label);
            if(action==vpn3::NextWeapon && keys[action]){
                ImGui::SameLine();
                if(ImGui::SmallButton("Clear"))keys[action]=0;
            }
			ImGui::PopID();
		}
		ImGui::Spacing();
		if (frame.menu.keyboardMap()) ImGui::TextDisabled("Use separate keys for each player.");
		
	}

    // Keep the selected player when moving between Controls and Gamepad.
    void DrawGamepadBindings(PauseFrame& frame,float width);
    void DrawPlayers(PauseFrame& frame,float width,bool gamepad)
    {
        auto& menu=frame.menu;
        if(!ImGui::BeginTabBar(gamepad ? "Gamepad settings" : "Control settings")) return;
        const int panel=gamepad ? 2 : 1;
        const bool entering=menu.lastPanel!=panel;
        menu.lastPanel=panel;
        const int selected=menu.editSecond;
        for(int seat=0;seat<2;++seat) {
            if(!frame.settings.localProfiles && seat!=int(frame.settings.secondCabinet)) continue;
            const auto flags=entering && seat==selected ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None;
            if(ImGui::BeginTabItem(seat ? "Player 2" : "Player 1",nullptr,flags)) {
                if(!entering || seat==selected) {
                    menu.editSecond=seat==1;
                    if(gamepad) DrawGamepadBindings(frame,width);
                    else DrawPlayerKeys(frame,width);
                }
                ImGui::EndTabItem();
            }
        }
        if(gamepad && ImGui::BeginTabItem("Gyro aim")){
            if(frame.menu.chapterLinked)menu.editSecond=frame.settings.secondCabinet;
            if(!frame.menu.chapterLinked){
                if(ImGui::RadioButton("Player 1",!menu.editSecond))menu.editSecond=false;
                ImGui::SameLine();
                if(ImGui::RadioButton("Player 2",menu.editSecond))menu.editSecond=true;
            }
            int player=menu.editSecond;
            TC4Gyro g;
            tc4gyro(player,GyroRead,&g);
            bool on=g.enabled;
            bool changed=ImGui::Checkbox("Gyro aim + stick",&on);
            g.enabled=on;
            ImGui::SameLine();
            ImGui::TextDisabled("P%d   /   %s",player+1,g.saveFailed?"Save failed":g.calibrated?"Calibrated":"Input Test to calibrate");
            ImGui::PushItemWidth(width);
            changed|=ImGui::SliderInt("Sensitivity",&g.sensitivity,25,300,"%d%%",ImGuiSliderFlags_AlwaysClamp);
            changed|=ImGui::Combo("Grip",&g.hold,"Two hands\0Right hand up\0Left hand up\0");
            const auto& map=player?frame.settings.p2Buttons:frame.settings.p1Buttons;
            unsigned taken=0;
            for(int i=0;i<vpn3::PadActionCount;i++)taken|=vpn3::padActionMask(map,vpn3::PadAction(i));
            if(ImGui::BeginCombo("Recenter",g.center?vpn3::padButtonNames[g.center]:"Off")){
                for(int button=0;button<vpn3::padButtonCount;button++){
                    if(button==14 || (taken & (1u<<button)))continue;
                    if(ImGui::Selectable(button?vpn3::padButtonNames[button]:"Off",g.center==button)){
                        g.center=button;changed=true;
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::PopItemWidth();
            if(changed)tc4gyro(player,GyroConfigure,&g);
            if(g.center && (taken&(1u<<g.center)))ImGui::TextWrapped("Recenter shares a button. Pick a free button.");
            if(ImGui::Button("Open Input Test",ImVec2(width,0))){
                frame.menu.testLayout=frame.menu.chapterLinked?0:2;
                frame.menu.inputTest=true;
            }
            ImGui::TextWrapped("Choose a gamepad in the launcher. In Input Test press F5 for P1 or F6 for P2, then keep the controller still until calibrated.");
            ImGui::EndTabItem();
        }
        if(!gamepad && ImGui::BeginTabItem("Mouse Calibration"))
		{
			ImGui::Text("Player %d  /  Mouse and Raw Input",frame.settings.secondCabinet ? 2 : 1);
			ImGui::TextWrapped("Positive values move shots right or down. Offsets scale with the game image.");
			ImGui::Spacing();
			ImGui::PushItemWidth(width);
			constexpr int limit = vpn3::maxMouseAimOffset;
			ImGui::SliderInt("Horizontal offset", &frame.settings.mouseAimOffsetX, -limit, limit, "%d px",
				ImGuiSliderFlags_AlwaysClamp);
			ImGui::SliderInt("Vertical offset", &frame.settings.mouseAimOffsetY, -limit, limit, "%d px",
				ImGuiSliderFlags_AlwaysClamp);
			ImGui::PopItemWidth();
			if (ImGui::Button("Reset calibration"))
			{
				frame.settings.mouseAimOffsetX = 0;
				frame.settings.mouseAimOffsetY = 0;
			}
			ImGui::EndTabItem();
		}
		ImGui::EndTabBar();
	}

	void DrawGamepadBindings(PauseFrame& frame, float width)
	{
		ImGui::PushItemWidth(width);
        auto& buttons=frame.menu.editSecond ? frame.settings.p2Buttons : frame.settings.p1Buttons;
        if(frame.menu.editSecond && !std::getenv("TC4_LINK_ID"))
            ImGui::TextDisabled("Saved for local co-op.");
        else if(const char* mode=std::getenv("TC4_LINK_INPUT")) {
            if(*mode=='r' || *mode=='s' || *mode=='d' || (*mode=='m' && !frame.menu.editSecond) ||
               (*mode=='k' && !frame.menu.editSecond && frame.settings.localProfiles))
                ImGui::TextDisabled("Controller inactive in this input mode.");
        } else if(frame.settings.playerMode!=0 && frame.settings.playerMode!=3)
            ImGui::TextDisabled("Controller inactive in this input mode.");
        ImGui::Spacing();
		for (int action = 0; action < vpn3::PadActionCount; ++action)
		{
			const auto& binding = vpn3::padBindings[action];
			const int current = buttons[action];
			std::string preview = current ? vpn3::padButtonNames[current] : binding.defaultLabel;
            if (!current) {
                unsigned available=vpn3::padActionMask(buttons, static_cast<vpn3::PadAction>(action));
                if (!available) preview="Unassigned";
                else if (available!=binding.defaultButtons) {
                    for(int i=1;i<vpn3::padButtonCount;++i)
                        if(available & (1u<<i))preview=vpn3::padButtonNames[i];
                }
            }
            if (ImGui::BeginCombo(binding.label, preview.c_str()))
			{
				for (int button = 0; button < vpn3::padButtonCount; ++button)
				{
					if (button == 14) continue; // XInput reserves Guide.
                    if (ImGui::Selectable(button ? vpn3::padButtonNames[button] : binding.defaultLabel, button == current))
					{
						if (button)
							for (int& assigned : buttons)
								if (assigned == button)
									assigned = 0;
						buttons[action] = button;
					}
					if (button == current)
						ImGui::SetItemDefaultFocus();
				}
				ImGui::EndCombo();
			}
		}
		ImGui::PopItemWidth();
		ImGui::TextWrapped("Assigned buttons override defaults. Both sticks aim. Unassigned D-pad directions also aim.");
        if (ImGui::Button("Reset controller")) buttons.fill(0);
	}

    void DrawInputTest(PauseFrame& frame)
    {
        const auto& d=*frame.input.test;
        const auto& settings=frame.settings;
        const auto size=ImGui::GetIO().DisplaySize;
        if(size.x<1 || size.y<1)return;
        auto* draw=ImGui::GetBackgroundDrawList();
        const auto border=vpn3::lightgunFrame(int(size.x),int(size.y),vpn3::lightgunBorderStrength());
        const float left=d.x*size.x,top=d.y*size.y,width=d.w*size.x,height=d.h*size.y;
        const float s=std::min(width/740.f,height/550.f);
        if(s<=0)return;
        const ImU32 white=IM_COL32(241,248,255,255), dim=IM_COL32(164,188,213,255),
            teal=IM_COL32(77,240,186,255), gold=IM_COL32(255,200,92,255),
            accent=settings.secondCabinet?IM_COL32(255,112,131,255):IM_COL32(85,203,255,255),
            panel=IM_COL32(19,31,49,255),edge=IM_COL32(57,78,101,255);
        auto at=[&](float x,float y){return ImVec2(left+x*s,top+y*s);};
        const float W=width/s,H=height/s;
        auto label=[&](float x,float y,float pt,ImU32 col,const char* text,float anchor=0.f,float maxWidth=0.f){
            ImFont* font=s_pause_font?s_pause_font:ImGui::GetFont();
            const auto ext=font->CalcTextSizeA(pt*s,1e6f,0,text);
            const float scale=maxWidth>0 && ext.x>maxWidth*s?maxWidth*s/ext.x:1.f;
            draw->AddText(font,pt*s*scale,at(x-anchor*ext.x*scale/s,y+pt*(1-scale)*.5f),col,text);
        };
        draw->AddRectFilled({0,0},size,IM_COL32(4,8,15,255));
        if(border.white)
            draw->AddRectFilled({left-border.white,top-border.white},
                {left+width+border.white,top+height+border.white},IM_COL32(255,255,255,255));
        draw->AddRectFilled(at(0,0),at(W,H),IM_COL32(10,19,32,255));
        if(d.waiting){
            label(W*.5f,H*.5f-17,28,white,"Paused by the other player",.5f);
            return;
        }
        draw->PushClipRect(at(0,0),at(W,H),true);
        // Keep the grid aligned to the full input viewport, including behind the cards.
        for(int i=1;i<20;++i){
            const auto c=i==10?IM_COL32(59,90,116,255):IM_COL32(25,43,61,255);
            draw->AddLine(at(W*i/20,0),at(W*i/20,H),c,std::max(1.f,s*.65f));
            draw->AddLine(at(0,H*i/20),at(W,H*i/20),c,std::max(1.f,s*.65f));
        }
        for(float u:{.12f,.5f,.88f})for(float v:{.22f,.5f,.68f}){
            const auto p=at(W*u,H*v);
            const auto c=u==.5f && v==.5f?white:IM_COL32(104,143,171,255);
            draw->AddCircle(p,14*s,c,40,1.4f*s);
            draw->AddCircleFilled(p,2.4f*s,c);
            for(float sign:{-1.f,1.f}){
                draw->AddLine({p.x+sign*9*s,p.y},{p.x+sign*21*s,p.y},c,1.2f*s);
                draw->AddLine({p.x,p.y+sign*9*s},{p.x,p.y+sign*21*s},c,1.2f*s);
            }
        }
        auto gyroCard=[&](int player,float x0,float x1){
            TC4Gyro g;
            tc4gyro(player,GyroRead,&g);
            const auto tint=player?IM_COL32(255,132,147,255):IM_COL32(85,203,255,255);
            const float m=(x0+x1)*.5f;
            const float y=H-200;
            draw->AddRectFilled(at(x0,y),at(x1,y+54),panel,6*s);
            draw->AddRectFilled(at(x0+3,y+8),at(x0+6,y+46),tint,2*s);
            char description[180];
            std::snprintf(description,sizeof(description),"P%d   GYRO  %s    /    %s",player+1,
                g.enabled?"ON":"OFF",*g.name?g.name:"No controller");
            label(x0+14,y+6,16,tint,description,0,x1-x0-25);
            char action[128];
            std::snprintf(action,sizeof(action),"%s  or  L3    Calibrate and enable",player?"F6":"F5");
            const char* message=action;
            ImU32 color=white;
            if(g.saveFailed){message="Save failed. Check folder permissions.";color=gold;}
            else if(!g.sensor){message="No motion sensor detected";color=dim;}
            else if(g.status==GyroWaiting){message="Put the controller down";color=gold;}
            else if(g.status==GyroSampling){
                message="Hold still…";color=gold;
                draw->AddRectFilled(at(m,y+34),at(m+(x1-m-15)*g.progress*.01f,y+39),teal,2*s);
            }else if(g.status==GyroMoving || g.status==GyroLost){
                message=g.status==GyroMoving?"Movement detected. Press L3 to retry.":"No samples. Press L3 to retry.";
                color=gold;
            }else if(g.status==GyroReady){
                std::snprintf(action,sizeof(action),"Calibrated    /    %s or L3 to repeat",player?"F6":"F5");
                color=teal;
            }
            label(x0+14,y+29,15,color,message,0,x1-x0-26);
        };
        if(frame.input.secondTest){
            const auto& p2=*frame.input.secondTest;
            const float half=W*.5f, bottom=H-136;
            const ImU32 colors[]={IM_COL32(85,203,255,255),IM_COL32(255,112,131,255)};
            draw->AddRectFilled(at(12,12),at(W-12,80),panel,8*s);
            label(half,24,20,white,"INPUT TEST",.5f);
            label(half,50,15,dim,"Esc   Back",.5f);
            const float progress=std::max(d.exitProgress,p2.exitProgress);
            if(progress>0)draw->AddRectFilled(at(half-52,69),at(half-52+104*progress,72),teal);
            const char* names[]={"Shoot","Pedal","Coin","Start","Pause","Fullscr.","Capture","Weapon"};
            for(int i=0;i<2;++i){
                const auto& p=i?p2:d;
                const auto color=colors[i];
                const float a=i?half+4:12, b=i?W-12:half-4;
                const float x=i?half+76:22;
                char buf[128];
                draw->AddRectFilled(at(x,23),at(x+42,68),color,6*s);
                label(x+21,34,21,panel,i?"P2":"P1",.5f);
                const float room=half-157;
                label(x+52,21,19,white,p.source,0,room);
                if(p.onScreen)std::snprintf(buf,sizeof(buf),"X %.1f%%     Y %.1f%%",100*p.aimX,100*p.aimY);
                label(x+52,48,16,p.onScreen?teal:gold,p.onScreen?buf:p.active?"OFF SCREEN":p.setup?"Not paired":p.status,0,room);
                draw->AddRectFilled(at(a,bottom),at(b,H-12),panel,8*s);
                draw->AddRectFilled(at(a+10,bottom+10),at(a+14,bottom+27),color,2*s);
                label(a+22,bottom+10,16,color,i?"PLAYER 2":"PLAYER 1");
                label(b-11,bottom+10,15,dim,p.showPad?"Hold Pause  1.2 s to exit":p.showMouse?"Mouse buttons":"",1);
                const float cell=(b-a-16)/8;
                for(int j=0;j<8;++j){
                    const bool held=p.held&(1u<<j),pulse=p.pulse&(1u<<j),seen=p.seen&(1u<<j);
                    const float x0=a+8+cell*j,mid=x0+cell*.5f;
                    draw->AddRectFilled(at(x0+2,bottom+34),at(x0+cell-2,bottom+81),
                        held?teal:pulse?color:IM_COL32(33,50,71,255),4*s);
                    label(mid,bottom+38,15,held||pulse?panel:white,names[j],.5f,cell-7);
                    std::snprintf(buf,sizeof(buf),"%s %u",held?"ON":seen?"OK":"--",p.count[j]);
                    label(mid,bottom+60,14,held||pulse?panel:seen?teal:dim,buf,.5f,cell-7);
                }
                constexpr const char* buttons[]={"U","R","D","L","Y","B","A","X","LB","LT","RB","RT","V","S","L3","R3"};
                constexpr const char* mice[]={"Left","Right","Mid","4","5"};
                constexpr const char* keys[]={"L","U","D","R"};
                const int count=(p.showMouse?5:p.showKeys?4:0)+(p.showPad?16:0);
                const float step=(b-a-16)/std::max(count,1);
                int slot=0;
                auto row=[&](const char*const* text,int n,unsigned mask){
                    for(int j=0;j<n;++j,++slot){
                        const float x0=a+8+step*slot;
                        const bool on=mask&(1u<<j);
                        draw->AddRectFilled(at(x0+1,bottom+89),at(x0+step-1,bottom+114),
                            on?color:edge,3*s);
                        label(x0+step*.5f,bottom+94,14,on?panel:white,text[j],.5f,step-4);
                    }
                };
                if(p.showMouse)row(mice,5,p.mouse);
                if(p.showKeys)row(keys,4,p.arrows);
                if(p.showPad)row(buttons,16,((p.pad>>1)&8191u)|((p.pad>>2)&0xe000u));
                if(p.shotX>=0){
                    auto hit=at(W*p.shotX,H*p.shotY);
                    draw->AddCircle(hit,19*s,panel,48,5*s);
                    draw->AddCircle(hit,19*s,color,48,2.4f*s);
                }
            }
            if(d.setup || p2.setup){
                draw->AddRectFilled(at(half-147,92),at(half+147,129),panel,6*s);
                label(half,100,20,gold,d.setup?d.status:p2.status,.5f);
            }
            if(d.showPad)gyroCard(0,12,half-4);
            if(p2.showPad)gyroCard(1,half+4,W-12);
            if(!d.showPad && !p2.showPad)label(half,bottom-24,15,dim,"Green dot   Aim       Colored ring   Last shot",.5f);
            draw->PopClipRect();
            DrawArcadeCrosshairs();
            auto* fg=ImGui::GetForegroundDrawList();
            for(int i=0;i<2;++i){
                const auto& p=i?p2:d;
                if(!p.onScreen)continue;
                const auto pos=at(W*p.aimX,H*p.aimY);
                fg->AddCircleFilled(pos,4.6f*s,panel);
                fg->AddCircleFilled(pos,3.1f*s,teal);
                const float badgeX=std::clamp(W*p.aimX+(i?27.f:-27.f),17.f,W-17.f);
                const float badgeY=std::clamp(H*p.aimY-21,12.f,H-12.f);
                fg->AddRectFilled(at(badgeX-14,badgeY-10),at(badgeX+14,badgeY+10),panel,4*s);
                fg->AddText(s_pause_font?s_pause_font:ImGui::GetFont(),14*s,at(badgeX-8,badgeY-7),colors[i],i?"P2":"P1");
            }
            return;
        }
        draw->AddRectFilled(at(12,12),at(W-12,79),panel,8*s);
        draw->AddRectFilled(at(23,23),at(70,68),accent,5*s);
        label(46,34,22,panel,settings.secondCabinet?"P2":"P1",.5f);
        label(84,20,23,white,"INPUT TEST");
        label(84,48,16,dim,d.source);
        label(W*.5f,22,18,d.onScreen && !d.setup?teal:gold,
            d.setup?d.status:d.onScreen?"ON SCREEN":d.active?"OFF SCREEN":d.status,.5f,W*.34f);
        char buf[128];
        if(d.onScreen)std::snprintf(buf,sizeof(buf),"X  %5.1f%%     Y  %5.1f%%",100*d.aimX,100*d.aimY);
        else std::snprintf(buf,sizeof(buf),"X  --      Y  --");
        label(W*.5f,48,16,white,buf,.5f);
        label(W-26,21,17,white,"Esc   Back to pause",1);
        label(W-26,48,15,dim,d.showPad?"or hold pad Pause  1.2 s":"Test only",1);
        if(d.exitProgress>0)draw->AddRectFilled(at(W-195,70),at(W-195+d.exitProgress*169,73),teal);
        if(d.showPad)gyroCard(settings.secondCabinet,W*.5f-182,W*.5f+182);
        const float bottom=H-140;
        draw->AddRectFilled(at(12,bottom),at(W-12,H-12),panel,8*s);
        constexpr const char* names[]={"Shoot","Pedal","Coin","Start","Pause","Fullscreen","Screenshot","Weapon"};
        const float cell=(W-40)/8;
        for(int i=0;i<8;++i){
            bool held=d.held&(1u<<i), pulse=d.pulse&(1u<<i), seen=d.seen&(1u<<i);
            const float x=20+i*cell,mid=x+cell*.5f;
            draw->AddRectFilled(at(x+3,bottom+9),at(x+cell-3,bottom+64),
                held?teal:pulse?accent:IM_COL32(33,50,71,255),5*s);
            label(mid,bottom+15,16,held||pulse?panel:white,names[i],.5f,cell-12);
            std::snprintf(buf,sizeof(buf),"%s  %u",held?"DOWN":seen?"OK":"--",d.count[i]);
            label(mid,bottom+39,15,held||pulse?panel:seen?teal:dim,buf,.5f);
        }
        auto strip=[&](float a,float b,const char* title,const char* const* names,int n,unsigned mask){
            label(a,bottom+77,14,dim,title);
            const float step=(b-a-58)/n;
            for(int i=0;i<n;++i){
                const bool on=mask&(1u<<i);
                const float x=a+58+step*i;
                draw->AddRectFilled(at(x+2,bottom+71),at(x+step-2,bottom+98),on?accent:edge,4*s);
                label(x+step*.5f,bottom+77,14,on?panel:white,names[i],.5f,step-7);
            }
        };
        constexpr const char* buttons[]={"U","R","D","L","Y","B","A","X","LB","LT","RB","RT","View","Start","L3","R3"};
        constexpr const char* mice[]={"L","R","M","4","5"};
        constexpr const char* keys[]={"L","U","D","R"};
        const bool extra=d.showMouse||d.showKeys;
        const float split=d.showPad?W*.285f:W*.45f;
        if(extra)strip(24,split,d.showMouse?"Mouse":"Aim",d.showMouse?mice:keys,d.showMouse?5:4,d.showMouse?d.mouse:d.arrows);
        if(d.showPad)strip(extra?split+8:24,W-22,"Pad",buttons,16,((d.pad>>1)&8191u)|((d.pad>>2)&0xe000u));
        else if(d.lastKey)label(W-25,bottom+76,16,white,("Key    "+BindingName(d.lastKey)).c_str(),1);
        label(24,H-34,14,dim,d.wide?"16:9   Arcade Safe 2":"4:3   Original");
        label(W*.5f,H-34,14,dim,"Green dot   Aim       Gold ring   Last shot",.5f);
        label(W-24,H-34,14,teal,"Game paused",1);
        if(d.shotX>=0){
            auto hit=at(W*d.shotX,H*d.shotY);
            draw->AddCircle(hit,19*s,IM_COL32(10,19,32,255),48,5*s);
            draw->AddCircle(hit,19*s,gold,48,2.4f*s);
        }
        draw->PopClipRect();
        DrawArcadeCrosshairs();
        if(d.onScreen){
            auto* fg=ImGui::GetForegroundDrawList();
            fg->AddCircleFilled(at(W*d.aimX,H*d.aimY),4.6f*s,panel);
            fg->AddCircleFilled(at(W*d.aimX,H*d.aimY),3.1f*s,teal);
        }
    }


	constexpr const char* chapterNames[] = {"Terminal", "Chase", "Airport", "Cave", "Forest", "Laboratory",
                                            "Convoy", "Hangar", "Silo", "Final Battle"};

    void DrawChapters(PauseFrame& frame, float scale)
    {
        auto& menu = frame.menu;
        const auto& names = chapterNames;
        if (!menu.chapterLinked) {
            ImGui::BeginDisabled(!menu.practiceReady && !menu.practiceLives);
            ImGui::Checkbox("Infinite Lives", &menu.practiceLives);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(!menu.practiceReady && !menu.practiceAmmo);
            ImGui::Checkbox("Infinite Ammo", &menu.practiceAmmo);
            ImGui::EndDisabled();
        }
        if (menu.chapterPeer)
            ImGui::TextDisabled("Player 1 selects the chapter for both players.");
        else if (!menu.chapterReady)
            ImGui::TextDisabled("Resume and wait for gameplay to begin before changing chapters.");
        else if (menu.currentChapter < 0)
            ImGui::Text("Playing   /   Stage 1   /   Prologue");
        else
            ImGui::Text("Playing   /   Stage %d   /   %s", std::min(3, (menu.currentChapter+2)/3),
                        names[menu.currentChapter-1]);
        ImGui::Spacing();
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const float width = (ImGui::GetContentRegionAvail().x-2*gap)/3;
        const float left = ImGui::GetCursorPosX();
        for (int col=0; col<3; ++col) {
            if (col) ImGui::SameLine(left+col*(width+gap));
            ImGui::TextColored(ImVec4(.322f,.855f,1,1), "STAGE %d", col+1);
        }
        ImGui::BeginDisabled(!menu.chapterReady);
        for (int row=0; row<3; ++row) {
            for (int col=0; col<3; ++col) {
                if (col) ImGui::SameLine();
                const int index = col*3+row+1;
                char title[36];
                std::snprintf(title, sizeof(title), (menu.practiceLives || menu.practiceAmmo) && row==2 && col!=2 ? "%d  %s *" : "%d    %s", row+1, names[index-1]);
                if (menu.selectedChapter != index) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
                const bool clicked = ImGui::Button(title, ImVec2(width,30*scale));
                if (menu.selectedChapter != index) ImGui::PopStyleColor();
                if (clicked) menu.selectedChapter = index;
            }
        }
        if (menu.selectedChapter != 10) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
        const bool finalBattle = ImGui::Button("Stage 3    /    Final Battle", ImVec2(-1,30*scale));
        if (menu.selectedChapter != 10) ImGui::PopStyleColor();
        if (finalBattle) menu.selectedChapter = 10;
        ImGui::Spacing();
        if (menu.practiceLives || menu.practiceAmmo)
            ImGui::TextDisabled("Boss areas: Airport, Laboratory and Final Battle.");
        else
            ImGui::TextDisabled("Loading replaces the current area for all players.");
        if (ImGui::Button(menu.selectedChapter == menu.currentChapter ? "Restart Chapter" :
                          (menu.practiceLives || menu.practiceAmmo) ? "Start Practice" : "Load Chapter", ImVec2(155*scale,33*scale)))
            frame.action = KzgsPauseAction::LoadChapter;
        if (frame.capture) RememberButton(frame.capture->retryX,frame.capture->retryY);
        ImGui::EndDisabled();
    }

    void DrawPauseMenu(PauseFrame& frame)
	{
		const ImVec2 viewport = ImGui::GetIO().DisplaySize;
		if (viewport.x <= 0 || viewport.y <= 0)
			return;
		const float scale = std::clamp(std::min(viewport.x / 550.0f, viewport.y / 540.0f), 0.55f, 3.2f);
		const ImGuiStyle saved_style = ImGui::GetStyle();
		ImGuiStyle& style = ImGui::GetStyle();
		style.WindowPadding = ImVec2(22, 16);
        style.FramePadding = ImVec2(8, 4);
        style.ItemSpacing = ImVec2(10, 5);
        style.WindowBorderSize = 1;
        style.WindowRounding = 10;
        style.FrameRounding = 6;
        style.TabRounding = 6;
        style.GrabRounding = 2;
        style.ScaleAllSizes(scale);
        const auto color = [&](ImGuiCol slot, int r, int g, int b, int a=255) {
            style.Colors[slot] = ImGui::ColorConvertU32ToFloat4(IM_COL32(r,g,b,a));
        };
        color(ImGuiCol_WindowBg, 6,19,34,250);
        color(ImGuiCol_PopupBg, 16,41,65);
        color(ImGuiCol_Border, 44,83,115);
        color(ImGuiCol_Separator, 36,68,94);
        color(ImGuiCol_Text, 254,253,250);
        color(ImGuiCol_TextDisabled, 157,188,213);
        color(ImGuiCol_FrameBg, 27,57,85);
        color(ImGuiCol_FrameBgHovered, 26,76,111);
        color(ImGuiCol_FrameBgActive, 18,77,112);
        color(ImGuiCol_SliderGrab, 82,218,255);
        color(ImGuiCol_SliderGrabActive, 171,240,255);
        color(ImGuiCol_CheckMark, 82,218,255);
        color(ImGuiCol_NavCursor, 82,218,255);
        color(ImGuiCol_Button, 27,57,85);
        color(ImGuiCol_ButtonHovered, 24,77,112);
        color(ImGuiCol_ButtonActive, 18,98,133);
        color(ImGuiCol_Tab, 16,41,65);
        color(ImGuiCol_TabSelected, 18,77,112);
        color(ImGuiCol_TabHovered, 23,66,103);
        color(ImGuiCol_TabSelectedOverline, 82,218,255);
        color(ImGuiCol_Header, 18,77,112);
        color(ImGuiCol_HeaderHovered, 25,90,125);
        color(ImGuiCol_HeaderActive, 24,106,144);
        color(ImGuiCol_ScrollbarGrab, 38,83,115);
        const auto view = vpn3::lightgunFrame(static_cast<int>(viewport.x), static_cast<int>(viewport.y),
			vpn3::lightgunBorderStrength());
		ImGui::GetBackgroundDrawList()->AddRectFilled(
			view.white ? ImVec2(static_cast<float>(view.x), static_cast<float>(view.y)) : ImVec2(0, 0),
			view.white ? ImVec2(static_cast<float>(view.x + view.width), static_cast<float>(view.y + view.height)) : viewport,
			IM_COL32(6, 6, 16, 128));
		ImGui::SetNextWindowPos(ImVec2(viewport.x * 0.5f, viewport.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
		ImGui::SetNextWindowSize(ImVec2(std::min(486 * scale, viewport.x - 12),
			std::min(473 * scale, viewport.y - 12)));
		ImGui::PushFont(s_pause_font, 16 * scale);
		if (ImGui::Begin("Paused##vpn3", nullptr,
				ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
				ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove))
		{
			auto* hud = ImGui::GetWindowDrawList();
            const auto corner = ImGui::GetWindowPos();
            const auto start = ImGui::GetCursorScreenPos();
            const ImU32 chevrons[] = {IM_COL32(0,118,237,255), IM_COL32(0,184,255,255), IM_COL32(82,218,255,255)};
            for (int j=0;j<3;j++) {
                const float x=start.x+j*8*scale, y=start.y+3*scale;
                auto point=[&](float dx,float dy){return ImVec2(x+dx*scale,y+dy*scale);};
                hud->AddQuadFilled(point(0,0),point(6,0),point(12,10),point(6,10),chevrons[j]);
                hud->AddQuadFilled(point(6,10),point(12,10),point(6,20),point(0,20),chevrons[j]);
            }
            ImGui::SetCursorPosX(ImGui::GetCursorPosX()+37*scale);
            ImGui::PushFont(s_pause_heading, 24 * scale);
			if (frame.menu.practiceLives || frame.menu.practiceAmmo)
                ImGui::TextUnformatted("Practice Mode");
            else if (frame.menu.practiceChapter)
                ImGui::Text("Chapter %d Practice", frame.menu.practiceChapter);
			else
				ImGui::TextUnformatted("PAUSED");
			ImGui::PopFont();
            if (!frame.menu.confirmQuit && !frame.menu.chooseTest && frame.menu.binding == vpn3::ControlCount) {
                ImGui::SameLine(ImGui::GetWindowWidth()-style.WindowPadding.x-116*scale);
                if (ImGui::Button("Input Test", ImVec2(116*scale,30*scale)))
                {
                    if (frame.menu.chapterLinked) frame.menu.inputTest=true;
                    else frame.menu.chooseTest=true;
                }
            }
			ImGui::Spacing();
			if(frame.menu.saveFailed) ImGui::TextWrapped("Could not save local controls. Check folder permissions.");
            const bool choosing = frame.menu.chooseTest;
            const bool confirming = frame.menu.confirmQuit;
            if (choosing)
            {
                ImGui::TextUnformatted("Input Test   /   Both players");
                ImGui::TextDisabled("Test local co-op controls without leaving Solo.");
                ImGui::Spacing();
                auto option=[&](int layout,const char* text) {
                    if(ImGui::Button(text, ImVec2(-1,34*scale))) {
                        frame.menu.testLayout=layout;
                        frame.menu.chooseTest=false;
                        frame.menu.inputTest=true;
                    }
                };
                option(1,"P1 mouse   +   P2 keyboard or gamepad");
                option(6,"Shared keyboard   /   Both players");
                option(2,"Two gamepads   /   Gyro calibration");
                option(3,"Two light guns   /   Raw Input");
                option(4,"Two mice   /   Raw Input");
                option(5,"Two Sinden light guns   /   Per-window borders");
                ImGui::Spacing();
                ImGui::TextDisabled("Single player");
                option(0,"P1 only   /   Current controls");
            }
            else if (confirming)
			{
				ImGui::TextUnformatted("Quit to desktop?");
				ImGui::TextWrapped("The current game will end. Your settings will be saved.");
				if (frame.input.cancel)
					frame.menu.confirmQuit = false;
			}
			else if (frame.menu.binding != vpn3::ControlCount)
			{
				CaptureBinding(frame);
				if (frame.menu.binding != vpn3::ControlCount)
				{
					ImGui::Text("Player %d  /  Bind %s", frame.menu.editSecond ? 2 : 1, vpn3::controlBindings[frame.menu.binding].label);
					ImGui::TextWrapped(frame.menu.keyboardMap() ? "Press a key. Esc cancels." : "Press a key or mouse button. Esc cancels.");
					if (frame.menu.conflict != vpn3::ControlCount)
						ImGui::TextWrapped("Already assigned to %s.", vpn3::controlBindings[frame.menu.conflict].label);
					else if (frame.menu.unsupportedBinding)
						ImGui::TextWrapped(frame.menu.keyboardMap() ? "Choose a keyboard key." : "Choose a letter, number, function key, navigation key or mouse button.");
				}
			}
			else if (ImGui::BeginTabBar("Pause settings", ImGuiTabBarFlags_DrawSelectedOverline))
			{
				const float itemWidth = 216 * scale;
				if (ImGui::BeginTabItem("Audio"))
				{
					DrawAudio(frame, scale);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Display", nullptr, frame.input.opening && std::getenv("TC4_TEST_DISPLAY_TAB") ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None))
				{
					const auto spacing = ImGui::GetStyle().ItemSpacing;
                    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(spacing.x, spacing.y * 0.6f));
                    DrawDisplay(frame.settings, itemWidth);
                    ImGui::PopStyleVar();
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Controls", nullptr, frame.menu.returnToKeys || (frame.input.opening && frame.menu.testPanel==1) ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None))
				{
					frame.menu.returnToKeys=false;
                    DrawPlayers(frame, itemWidth, false);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Gamepad", nullptr, frame.input.opening && frame.menu.testPanel==2 ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None))
				{
					DrawPlayers(frame, itemWidth, true);
					ImGui::EndTabItem();
				}
				if (ImGui::BeginTabItem("Chapters", nullptr, frame.input.opening && std::getenv("TC4_TEST_CHAPTER_TAB") ? ImGuiTabItemFlags_SetSelected : ImGuiTabItemFlags_None))
                {
                    DrawChapters(frame, scale);
                    ImGui::EndTabItem();
                }
                ImGui::EndTabBar();
			}
			ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), ImGui::GetWindowHeight() - 69 * scale));
			ImGui::Separator();
			if (choosing) {
                if (ImGui::Button("Back", ImVec2(145 * scale, 33 * scale)) || frame.input.cancel)
                    frame.menu.chooseTest=false;
                ImGui::SameLine();
                ImGui::TextDisabled("Esc  Back");
            }
            else if (confirming && frame.menu.confirmQuit)
			{
				if (ImGui::Button("Cancel", ImVec2(145 * scale, 33 * scale)))
					frame.menu.confirmQuit = false;
				ImGui::SameLine();
				if (ImGui::Button("Quit Game##confirm", ImVec2(145 * scale, 33 * scale)))
					frame.action = KzgsPauseAction::Quit;
				if (frame.capture)
					RememberButton(frame.capture->quitX, frame.capture->quitY);
			}
			else if (!confirming && frame.menu.binding == vpn3::ControlCount)
			{
				ImGui::PushStyleColor(ImGuiCol_Button,IM_COL32(82,218,255,255));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered,IM_COL32(164,239,255,255));
                ImGui::PushStyleColor(ImGuiCol_ButtonActive,IM_COL32(0,182,237,255));
                ImGui::PushStyleColor(ImGuiCol_Text,IM_COL32(6,19,34,255));
                if (ImGui::Button("Resume Game", ImVec2(155 * scale, 33 * scale)))
					frame.action = KzgsPauseAction::Resume;
                ImGui::PopStyleColor(4);
				if (frame.capture)
					RememberButton(frame.capture->resumeX, frame.capture->resumeY);
				ImGui::SameLine();
				if (frame.menu.practiceChapter)
				{
					if (ImGui::Button("Retry", ImVec2(84 * scale, 33 * scale)))
						frame.action = KzgsPauseAction::RetryPractice;
					if (frame.capture)
						RememberButton(frame.capture->retryX, frame.capture->retryY);
					ImGui::SameLine();
				}
				ImGui::PushStyleColor(ImGuiCol_Button,IM_COL32(121,36,58,255));
                ImGui::PushStyleColor(ImGuiCol_ButtonHovered,IM_COL32(192,47,63,255));
                if (ImGui::Button("Quit Game", ImVec2(126 * scale, 33 * scale)))
					frame.menu.confirmQuit = true;
                ImGui::PopStyleColor(2);
				if (frame.capture)
					RememberButton(frame.capture->quitX, frame.capture->quitY);
				if (!frame.menu.practiceChapter)
				{
					ImGui::SameLine();
					ImGui::AlignTextToFramePadding();
					ImGui::TextDisabled("Esc  Resume");
				}
			}
		}
		ImGui::End();
		ImGui::PopFont();
		style = saved_style;
	}
}

static void UpdateDisplaySize()
{
	ImGuiIO& io = ImGui::GetIO();
	io.DisplaySize = ImVec2(g_gs_device ? static_cast<float>(g_gs_device->GetWindowWidth()) : 0.0f,
		g_gs_device ? static_cast<float>(g_gs_device->GetWindowHeight()) : 0.0f);
}

bool ImGuiManager::Initialize()
{
	ImGui::CreateContext();
	ImGuiIO& io = ImGui::GetIO();
	io.IniFilename = nullptr;
	io.LogFilename = nullptr;
	io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
	io.DisplayFramebufferScale = ImVec2(1, 1);
	UpdateDisplaySize();
	for (int seat = 0; seat < static_cast<int>(s_custom_sights.size()); ++seat)
		LoadCustomSight(seat);
	io.Fonts->AddFontDefault();
	s_pause_font = io.Fonts->AddFontDefaultVector();
	s_pause_heading = s_pause_font;
#ifdef _WIN32
	if (const char* windows = std::getenv("WINDIR"))
	{
		const auto fonts = std::filesystem::path(windows) / "Fonts";
		const auto local_font = [&](const char* filename, ImFont* fallback) {
			const auto path = fonts / filename;
			std::error_code error;
			return std::filesystem::is_regular_file(path, error) ? io.Fonts->AddFontFromFileTTF(path.string().c_str()) : fallback;
		};
		s_pause_font = local_font("ARIALN.TTF", s_pause_font);
		s_pause_heading = local_font("arialbi.ttf", s_pause_font);
	}
#endif
	s_last_render_time.Reset();
	NewFrame();
	return true;
}

bool ImGuiManager::InitializeFullscreenUI()
{
	return false;
}

void ImGuiManager::Shutdown(bool clear_state)
{
	for (auto& texture : s_custom_sights)
		texture.reset();
	if (g_gs_device)
		g_gs_device->DestroyImGuiTextures();
	if (ImGui::GetCurrentContext())
		ImGui::DestroyContext();
	s_pause_font = nullptr;
	s_pause_heading = nullptr;
}

void ImGuiManager::WindowResized()
{
	if (ImGui::GetCurrentContext())
		UpdateDisplaySize();
}

void ImGuiManager::RequestScaleUpdate() {}
void ImGuiManager::ReloadFonts() {}

void ImGuiManager::NewFrame()
{
	ImGuiIO& io = ImGui::GetIO();
	io.DeltaTime = std::max(static_cast<float>(s_last_render_time.GetTimeSecondsAndReset()), 1.0f / 1000.0f);
	ImGui::NewFrame();
}

void ImGuiManager::SkipFrame()
{
	ImGui::EndFrame();
	NewFrame();
}

// kzgsSetShowFps: frame-rate counter. RenderOSD runs once per present (GSRenderer::PresentCurrentFrame), so counting its
// calls gives the presented frame rate.
std::atomic<bool> g_kzgs_show_fps{false};

KzgsPauseAction kzgsPresentPauseMenu(KzgsPauseSettings& settings, KzgsPauseMenuState& menu, const KzgsPauseInput& input,
	KzgsPauseCapture* capture)
{
	PauseFrame frame{settings, menu, input, capture};
	kzgs::RunOnGSThread([&] {
		if (!ImGui::GetCurrentContext())
			return;
		ImGuiIO& io = ImGui::GetIO();
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
		io.AddMousePosEvent(input.x, input.y);
		io.AddMouseButtonEvent(0, input.click);
		if (input.wheel)
			io.AddMouseWheelEvent(0, input.wheel);
		constexpr ImGuiKey keys[] = {ImGuiKey_Tab, ImGuiKey_LeftArrow, ImGuiKey_RightArrow, ImGuiKey_UpArrow,
			ImGuiKey_DownArrow, ImGuiKey_Enter, ImGuiKey_Space, ImGuiMod_Shift};
		for (size_t i = 0; i < input.keys.size(); ++i)
			io.AddKeyEvent(keys[i], input.keys[i]);
		io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
		if (input.gamepad)
			io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
		else
			io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
		constexpr ImGuiKey pad[] = {ImGuiKey_GamepadDpadLeft, ImGuiKey_GamepadDpadRight, ImGuiKey_GamepadDpadUp,
			ImGuiKey_GamepadDpadDown, ImGuiKey_GamepadFaceDown, ImGuiKey_GamepadFaceRight,
			ImGuiKey_GamepadL1, ImGuiKey_GamepadR1};
		for (size_t i = 0; i < input.pad.size(); ++i)
			io.AddKeyEvent(pad[i], input.pad[i]);
		// EndPresentFrame starts the next ImGui frame and consumes queued events.
		// Keep every menu frame consecutive so drags and button releases retain their active widget.
		if (input.opening)
			ImGui::SetNextWindowFocus();
		s_pause_frame = &frame;
		if (capture && kzgs::PresentCapture(&CapturePauseFrame))
			s_pause_capture = capture;
		GSPresentCurrentFrame();
		if (s_pause_capture)
		{
			kzgs::PresentCapture(nullptr);
			s_pause_capture = nullptr;
		}
		s_pause_frame = nullptr;
	});
	return frame.action;
}

void kzgsSetArcadeCrosshair(int seat, int style, float x, float y, int size, int thickness)
{
	const uint64_t value = (style < 0 || style == vpn3::HiddenSight) ? 0u : (static_cast<uint64_t>(style + 1) << 32) |
		(static_cast<uint64_t>(size) << 40) | (static_cast<uint64_t>(thickness) << 49) |
		(static_cast<uint64_t>(std::clamp(x, 0.0f, 1.0f) * 65535.0f) << 16) |
		static_cast<uint64_t>(std::clamp(y, 0.0f, 1.0f) * 65535.0f);
	s_crosshairs[seat].store(value, std::memory_order_relaxed);
}

void kzgsSetLightGunSetup(int player)
{
	s_lightgun_setup.store(player, std::memory_order_relaxed);
}

void kzgsDismissPauseMenu()
{
	kzgs::RunOnGSThread([] {
		if (!ImGui::GetCurrentContext())
			return;
		ImGuiIO& io = ImGui::GetIO();
		io.ClearEventsQueue();
		io.ClearInputKeys();
		io.ClearInputMouse();
		io.ConfigFlags &= ~(ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad);
		io.BackendFlags &= ~ImGuiBackendFlags_HasGamepad;
	});
}

// The launcher handles the network check. Look for its per-launch marker
// briefly during startup, including when Play is pressed before the reply.
static void DrawUpdateNotice()
{
    static const char* marker = std::getenv("TC4_UPDATE_NOTICE");
    if (!marker) return;
    const double now = ImGui::GetTime();
    static const double started = now;
    static double next = 0, until = 0;
    if (!until) {
        if (now - started > 24 || now < next) return;
        next = now + 0.75;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(marker, ec)) return;
        until = now + 6.0;
    }
    if (now >= until) return;
    const auto screen = ImGui::GetIO().DisplaySize;
    const float h = std::min(screen.x / 34.f, screen.y / 35.f);
    if (h < 1.f) return;
    const char* text = "Update available in the launcher";
    const float w = ImGui::GetFont()->CalcTextSizeA(h, 100000.f, 0.f, text).x;
    const float x = (screen.x-w)*.5f, y = screen.y*.18f;
    auto* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled({x-h,y-h*.5f},{x+w+h,y+h*1.5f},IM_COL32(7,18,35,234),h*.3f);
    dl->AddText(ImGui::GetFont(), h, {x,y}, IM_COL32(95,222,255,255), text);
}

// The guest supplies the formatted text, coordinates and highlight colors.
// Publish entire fields so the render thread never sees a partial list.
namespace {
struct ServiceLine { int x, y; unsigned color; std::string text; };
std::vector<ServiceLine> pendingLines, serviceLines;
std::mutex serviceLock;
}

void tc4CabinetText(int x, int y, unsigned color, const char* text, size_t length)
{
    if (pendingLines.size() < 128 && length && x >= -640 && x < 640 && y >= 0 && y < 448)
        pendingLines.push_back({x, y, color, std::string(text, length)});
}

void tc4CabinetTextPresent()
{
    std::lock_guard guard(serviceLock);
    static int gap = 0;
    if (pendingLines.empty() && ++gap < 4) return;
    gap = 0;
    static const bool trace = std::getenv("TC4_TEST_CAMPAIGN") != nullptr;
    static unsigned fields = 0;
    if (trace && fields++ % 60 == 0)
        for (auto& line : pendingLines)
            std::fprintf(stderr,"[TC4 menu] %d %d %08x %s\n",line.x,line.y,line.color,line.text.c_str());
    serviceLines.swap(pendingLines);
    pendingLines.clear();
}

static void DrawCabinetText()
{
    const auto screen = ImGui::GetIO().DisplaySize;
    const float h = std::min(screen.y, screen.x * .75f);
    const float w = h * 4.f / 3.f;
    if (h < 1.f) return;
    auto* dl = ImGui::GetForegroundDrawList();
    const float size = h * 17.f / 448.f;
    ImFont* font = ImGui::GetFont();
    std::lock_guard guard(serviceLock);
    for (const auto& line : serviceLines) {
        const unsigned c = line.color;
        const auto color = IM_COL32((c >> 16) & 255, (c >> 8) & 255, c & 255, 255);
        float x = (screen.x - w) * .5f + w * line.x / 640.f;
        const float y = (screen.y - h) * .5f + h * line.y / 448.f;
        const float cell = w * 12.f / 640.f;
        for (char ch : line.text) {
            if (ch > ' ' && ch <= '~') {
                const float advance = font->CalcTextSizeA(size, 100000.f, 0.f, &ch, &ch + 1).x;
                dl->AddText(font, size, {x + (cell - advance) * .5f, y}, color, &ch, &ch + 1);
            }
            x += cell;
        }
    }
}

extern int tc4LoadingChapter();

static void DrawChapterLoading(int chapter)
{
    auto* dl = ImGui::GetForegroundDrawList();
    const auto size = ImGui::GetIO().DisplaySize;
    const float unit = std::min(size.x / 1280.f, size.y / 720.f);
    const float x = size.x * .5f, y = size.y * .5f;
    dl->AddRectFilled({0, 0}, size, IM_COL32(6, 12, 23, 255));
    auto text = [&](const char* label, float offset, float height, ImU32 color) {
        auto* font = ImGui::GetFont();
        float width = font->CalcTextSizeA(height * unit, 100000.f, 0.f, label).x;
        dl->AddText(font, height * unit, {x - width * .5f, y + offset * unit}, color, label);
    };
    char stage[48];
    std::snprintf(stage, sizeof(stage), "STAGE  %02d    /    LOADING", std::min(3, (chapter + 2) / 3));
    text(stage, -62, 18, IM_COL32(82, 218, 255, 255));
    text(chapterNames[chapter - 1], -26, 46, IM_COL32(244, 249, 255, 255));
    // Indeterminate activity, not an estimate of progress.
    const float left = x - 116 * unit, top = y + 52 * unit;
    const float pos = left + 92 * unit * (1.f - std::cos(float(ImGui::GetTime()) * 4.f));
    dl->AddRectFilled({left, top}, {x + 116 * unit, top + 3 * unit}, IM_COL32(36, 68, 94, 255));
    dl->AddRectFilled({pos, top}, {pos + 48 * unit, top + 3 * unit}, IM_COL32(82, 218, 255, 255));
}

void ImGuiManager::RenderOSD()
{
    if (const int chapter = tc4LoadingChapter())
    {
        DrawChapterLoading(chapter);
        return;
    }
	if (s_pause_frame)
	{
		if(s_pause_frame->input.test)DrawInputTest(*s_pause_frame);
        else DrawPauseMenu(*s_pause_frame);
		return;
	}
    static const bool service = std::getenv("TC4_OPERATOR_TEST") != nullptr;
    if (service) DrawCabinetText();
    else DrawArcadeCrosshairs();
	DrawLightGunSetup();
	DrawUpdateNotice();
	if (!g_kzgs_show_fps.load(std::memory_order_relaxed))
		return;
	static Common::Timer s_timer;
	static int s_frames = 0;
	static float s_fps = 0.0f;
	++s_frames;
	const double t = s_timer.GetTimeSeconds();
	if (t >= 0.5)
	{
		s_fps = static_cast<float>(s_frames / t);
		s_frames = 0;
		s_timer.Reset();
	}
	const ImGuiIO& io = ImGui::GetIO();
	const float size = std::max(16.0f, io.DisplaySize.y / 36.0f);
	char text[32];
	std::snprintf(text, sizeof(text), "%.0f FPS", s_fps);
	ImDrawList* dl = ImGui::GetForegroundDrawList();
	const ImVec2 pos(size * 0.5f, size * 0.4f);
	const float shadow = std::max(1.0f, size / 16.0f);
	dl->AddText(ImGui::GetFont(), size, ImVec2(pos.x + shadow, pos.y + shadow), IM_COL32(0, 0, 0, 200), text);
	dl->AddText(ImGui::GetFont(), size, pos, IM_COL32(255, 230, 64, 255), text);
}

void FullscreenUI::Render() {}

// PCSX2's imconfig.h enables IMGUI_ENABLE_FREETYPE; kzgs_imconfig.h adds stb_truetype and this routes the default
// font loader to it, so imgui_freetype.cpp / FreeType are not linked.
const ImFontLoader* ImGuiFreeType::GetFontLoader()
{
	return ImFontAtlasGetFontLoaderForStbTruetype();
}

<div align="center">

# Time Crisis 4 Recomp

**Two linked arcade cabinets on one Windows PC.**

Play the System 256 campaign solo, bring a friend for local co-op, or link two PCs over LAN.<br>
Go wide with **16:9 Arcade Safe 2**, turn up the **4K** rendering preset, or dial in the glow of the **46-inch Deluxe cabinet**.

**[Download for Windows](https://github.com/davidptrssvea/Time-Crisis-4-Recomp/releases/latest/download/Time-Crisis-4-Windows-Setup.exe)** · [Installation](#installation) · [Under the hood](#under-the-hood) · [All releases](https://github.com/davidptrssvea/Time-Crisis-4-Recomp/releases/latest) · [Build from source](BUILD.md)

</div>

[Downloads](DOWNLOAD.md) · [Code signing policy](CODE_SIGNING.md) · [Privacy and removal](PRIVACY.md)

This project is preparing an application to SignPath Foundation. Releases remain unsigned unless the release notes explicitly identify signed files. Setup and the launcher check GitHub for updates at startup. See the privacy notice for the manual-only option.

> **Bring your own arcade files.** This unofficial project recompiles the game on your PC. The installer includes the tools. You supply the [supported disk, memory card and BIOS](#installation).

## Verifying Windows downloads

Microsoft Defender SmartScreen may warn about a new or unsigned build. Download from [this project's Releases](https://github.com/davidptrssvea/Time-Crisis-4-Recomp/releases). In PowerShell, run `Get-FileHash .\YOUR-FILE -Algorithm SHA256` with the actual filename and compare it with the matching SHA-256 entry. If it differs, do not run the file.

For files with a GitHub build attestation, use `gh attestation verify .\YOUR-FILE -R davidptrssvea/Time-Crisis-4-Recomp` and check the reported workflow and revision. Older releases may have checksums only. Neither check is a Windows publisher signature or a guarantee of safety.

## v0.2.28 · Airport glare and custom crosshairs

- **Esc → Display → Bloom** now controls the separate glare that caused repeated skylight edges in the airport prologue. Choose **Off** to remove it or **Reduced** for a softer effect. **Original** remains the default. Reduced also preserves the color of tinted glow.
- Existing installations now have separate P1 and P2 PNG pickers under **Arcade settings**. Save the paths, then select **Custom PNG** under each player's in-game crosshair settings. Your existing selections are preserved.

## v0.2.27 · Local co-op gamepad fix

Two gamepads now use the same SDL device list in play and in Input Test. This fixes a case where one pedal could make both players peek. If a controller is missing, its slot stays inactive instead of reading the other player's inputs through XInput.

After updating, check the player order in **Esc → Input Test**. Use **Esc → Gamepad → Player 1 / Player 2 → Pedal** to choose a single button per player. Existing bindings and saves stay in place.

## v0.2.26 · MAME CHD support

Setup now detects compatible **TSF1-HA** disks even when the compression or block size differs. Put your standalone CHD v5 (usually `tsf1-ha.chd`) beside the A49 card. Setup checks the disk contents with the bundled reader and leaves your original untouched. No conversion or separate tools required. Existing installations can keep playing.

## v0.2.25 · High scores and local co-op

**Rankings.** Finish name entry and confirm **OK**. When the cabinet updates its rankings, the game saves them in `tc4-backup.bin` inside the current profile under `system256`. Solo uses `local-play`. Local co-op uses `link-local-1` and `link-local-2`. LAN uses `link-lan-1` or `link-lan-2`. Keep the matching file with each profile when moving a portable installation. Scores lost in older versions cannot be recovered. The original arcade files stay untouched.

**Local Low Latency.** Both players keep the late input sample. Local co-op now allows two queued frames to reduce stalls when both windows share a GPU. Solo and LAN keep the shorter queue. If you see slowdown, select **Report** while it happens. The report now shows the Low Latency setting and graphics queue wait times for each cabinet.

**Windows launch errors.** If Windows blocks `vpn3-guest.dll`, check the error in **Report** and look for event 3077 under **Event Viewer → Applications and Services Logs → Microsoft → Windows → CodeIntegrity → Operational**. The installer builds this DLL from your game on your PC. Keep it private. Share only the report and the policy name. See [Microsoft's Smart App Control FAQ](https://support.microsoft.com/en-gb/windows/security/threat-malware-protection/smart-app-control-frequently-asked-questions).

## v0.2.24 · Windowed launcher and settings artwork

The launcher and settings now share a centered, regular window. You can bring other apps in front of it. Your in-game display mode stays independent.

Use **Artwork** on the home screen to change the launcher background. You can also choose and reset a separate settings image. Restoring the default artwork keeps your gameplay settings.

The 21:9 Solo preview still supports 2560×1080 and 3440×1440.

Use the built-in updater or extract **Time-Crisis-4-Update.zip** into your game folder with the game and launcher closed. Use the Windows setup for a fresh installation.

Game files are not included.

## v0.2.23 · Launcher artwork and ultrawide gameplay

Choose **Artwork** on the launcher home screen to use your own background. You can restore the built-in image without changing your game settings.

### 21:9 ultrawide preview for Solo

Select **21:9 Solo (Preview)** and **2560×1080** or **3440×1440** in the launcher before starting. The camera shows more of the scene on both sides. HUD placement and aiming follow the wider view. Link play keeps its existing framing. Tested in gameplay with simulated input at both sizes. Other stages and physical light guns still need testing.

Use the built-in updater or extract **Time-Crisis-4-Update.zip** into the existing game folder with the game and launcher closed. Use the Windows Setup EXE for a fresh installation.

Game files are not included.

## Two players, two views

Pick **Local co-op** and the launcher starts two linked game windows. Each player gets their own viewpoint, controls, crosshair and cabinet profile. New local P2 profiles have audio enabled. If an older profile is muted, the launcher offers to turn it on once. Adjust each window separately under **Esc > Audio > Master volume**. Use **Arrange windows** to line them up.

**One screen, two players.** In **Local co-op → Window mode**, choose **Fullscreen Split-Screen (Fit)** for the original proportions with black bars or **Fullscreen Split-Screen (Fill)** to stretch each view across its half of the primary display. Both views keep their own sights and Sinden frames. Set the layout in the launcher before starting. F11 is disabled for this pair so the views stay together. Alt+Tab releases both windows.

**4K split-screen.** Both fullscreen layouts keep the desktop output size. Each cabinet uses a 3× internal raster by default at 4K. For the original 5× detail, open **Local co-op → Split-screen & guns...**, enable **Full 5x raster at 4K** and save. Solo, LAN and separate windows keep their own resolution settings. For 16:9 without stretching, use **Fit**.

**Cabinet background.** In **Local co-op**, choose **Fullscreen Split-Screen (Fit)** and click **Background...** to pick a local PNG, JPEG or BMP. One image spans both halves of the screen. It is centered and cropped to fit, with only the areas above and below the game visible. Use an image that matches your monitor's resolution and keep the important details near the top and bottom. Sinden borders keep a black margin. The launcher remembers the file location. If the file is unavailable, the bars stay black. Click **Remove** to clear the selection without deleting the image.

**Arcade cabinets.** The launcher has a compact layout for 640×480 desktops. Under **Arcade settings → Startup**, choose **Solo** or **Local co-op** to start directly with saved controls. Hold **Shift** while opening the game to get back to the launcher. Select **Launcher** to restore normal startup.

**Two PCs.** Choose **Host LAN** and **Join LAN** and share the host's local IPv4 address and connection code.

| What you have | How to play |
| --- | --- |
| Two light guns | Choose **Two light guns (Raw Input)**. Pair P1 first, then P2. Calibrate each window separately in absolute mouse mode. |
| Two mice | Raw Input keeps each mouse paired with its own player. |
| Two gamepads | Use either stick to aim. RT or A fires, LT or B controls the pedal. |
| Shared keyboard | P1 uses WASD, left Ctrl, left Shift, 5 and Enter. P2 uses the arrow keys, right Ctrl, right Shift, 6 and 2. |
| One mouse | P1 takes the mouse. P2 can use a controller or the keyboard. |

**Solo as P2** — Select **Solo → Play as P2** for the right cabinet perspective. Your usual Solo controls and settings stay active. The launcher remembers the side for direct startup.

**Solo keyboard** — Choose **Solo → Controls → Keyboard (P1)** in the launcher. Solo uses the same P1 keyboard bindings as local co-op. Remap them in **Esc → Controls → Player 1 → Bindings → Keyboard**. Start Solo once to save your choice for direct startup.

**Shared keyboard** — Select this under **Local co-op → Controls**. Open **Esc → Controls**, choose the player, then select **Keyboard** under **Bindings**. You can remap all four aiming directions, shoot, pedal, coin, start and next weapon. Choose different keys for each player. Both maps can be configured from Solo and checked under **Input Test → Shared keyboard**.

**Playing with light guns?** Choose **Light gun (Raw Input)** in Solo or **Two light guns (Raw Input)** for local co-op. During Raw Input play the Windows pointer stays inside the focused game window, so a mouse-button pedal is less likely to click the desktop when you aim past the edge. Pause or switch windows to release the pointer. To hide the cursor and both crosshairs every time you play, open **Arcade settings**, check **Hide cursor and crosshairs during play (both players)** and choose **Save settings**. Uncheck it to restore your saved styles. To hide just one aiming overlay, choose **Esc → Controls → Player 1 or Player 2 → Crosshair → Off**.

**Two guns on one screen.** Open **Local co-op → Split-screen & guns... → Use recommended Sinden setup** for Raw Input, 4:3 and Fill with the in-game borders off. Start local co-op to save. Use your desktop tracking border and calibrate for each half of the screen.

**Low Latency.** Check **Low Latency** in the launcher and start the game to save it. Hold Shift at startup if you use Direct Start. This optional setting samples aim, trigger and pedal together later in each gameplay tick and shortens the rendering queue in Solo and LAN. Both local players use late sampling with the standard graphics queue. VSync stays as configured. In a 60 Hz Stage 1 test, simulated pistol shots registered in two ticks instead of four. Actual trigger-to-screen latency also depends on your controller and display. Turn this off if you notice uneven frame pacing or prefer the original aim smoothing.

**Steam Deck and lower-powered PCs.** Choose **Performance (Original)** in the launcher resolution menu. It saves the original render resolution, disables sharpening, FXAA, anisotropic filtering and CRT effects, and turns on the FPS counter. Your aspect ratio stays selectable. Try **4:3 Original** if the game still slows down. Adjust individual settings in the pause menu afterwards.

In Solo, **Light gun (Raw Input)** uses the saved P1 device even when **Play as P2** is checked. That option changes the character. If both pairings exist, Solo follows the last saved Local co-op gun mode. Without a pairing, the first trigger selects the gun for that session. To save a pair from Solo, open **Esc → Input Test** and select the matching two-gun layout.

On first use, click P1 then P2. The launcher remembers each pair locally using device fingerprints. Click each device to join again in either order. Raw Input and per-window Sinden profiles have separate pairings. Select the corresponding controls before opening **Split-screen & guns...** to swap players or forget the pair after a hardware change. For each player you can swap X/Y, then invert either axis. Save these settings before starting. Check both players in **Esc → Input Test**.

**Two Sindens (experimental)** — In Local co-op, select **Two Sinden light guns (per-window borders)**. Aim inside the first white frame and click with P1, then repeat with P2. Each gun must report a separate absolute mouse position. This preset maps each device to its own game view and adds the borders automatically. Try **Esc → Display → Light gun border → Thin** to reclaim screen space. Switch back to Normal or Thick if tracking suffers. For a desktop-wide calibration, use the regular Raw Input option. You can check both devices in Solo under **Esc → Input Test → Two Sinden light guns**.

**Mouse sensitivity** — Under **Esc → Controls**, each player can set a gain from 10% to 300%. The default is 100%. This scales ordinary and relative Raw Input mouse movement. Absolute Raw Input coordinates keep their calibration.

**Next weapon** — Bind this optional action under **Controls** or **Gamepad** for either player. Press once to cycle available weapons in regular combat, even out of cover. Leave it unassigned for the original controls. Scripted equipment stays under game control.

**Cabinet outputs** — Tick **MAME / HOTR** in the launcher before starting, or use **Esc → Controls → Cabinet outputs (MAME / HOTR)** and resume. This is off by default. Local co-op uses the P1 server for both players. Select the MAME network client in your middleware and connect to `127.0.0.1:8000`. Reopen Controls to check whether the server is listening, connected or unable to bind. Close other servers using that port if necessary. The launcher’s **Report** also shows connection and shot counts.

The server announces `mame_start = timecrs4` and sends the current state on connection. For each of `P1_` and `P2_`, it publishes `LmpStart`, `GunRecoil`, `Ammo` (current slot), `Life` (remaining lives), `Weapon` (1–4, zero when inactive), `Damaged` (life lost), `Reload` (standard pistol refilled) and `Death` (last life lost). The last three are 100 ms pulses. A pickup or slot change does not count as a pistol reload.

**Gamepad pedals.** Select **Local co-op → Two gamepads (stick / gyro)**. Under **Esc → Gamepad**, choose **Player 1** or **Player 2** and set **Pedal** to one button if you only want that button to peek. The default accepts both LT and B. Check each controller separately under **Esc → Input Test**. Local overrides are stored in `system256/local-bindings.ini` as `p1.pad.reload` and `p2.pad.reload`. Those entries only appear after you save custom bindings.

**Pedal direction** — In **Esc → Controls**, turn on **Press pedal to hide / reload** to reverse the pedal during play. The title screen and Free Play start prompt retain the arcade behavior. Each local cabinet saves its own choice.

**Custom crosshairs.** In **Arcade settings**, choose a PNG for P1 or P2 (up to 512 × 512 pixels), then **Save settings**. Keep the image at that location. Start the game and select **Esc → Controls → Player 1 or Player 2 → Crosshair → Custom PNG** in that player's window. Solo uses P1 controls even with **Play as P2**. Each LAN computer uses its own files. To switch back, select a built-in style or **Off**. **Clear** removes the saved path without deleting the image. Existing styles and the global hide setting stay in effect until you change them.

Press **Esc → Input Test** to check both players' aim and buttons, even in Solo. Remap controls, adjust crosshair size and thickness, and choose a normal or thick tracking border for compatible light guns.

**At the mode select screen**, choose Link Play on the **right for P1** and on the **left for P2**. On LAN, both PCs need the same build and the host picks the starting chapter.

## Gyro aim for both players

Use the stick to sweep across the screen and tilt the controller for small adjustments. Gyro starts off. You can set up both players from Solo before a co-op session.

1. Choose **Gamepad (stick / gyro)** in the launcher, or **Two gamepads (stick / gyro)** for local co-op.
2. Press **Esc → Input Test**. In Solo, choose **Two gamepads / Gyro calibration**. Check the controller name on each side.
3. Put the pad on a steady surface. Press **F5** for P1 or **F6** for P2. You can also click **L3** on the pad you want to calibrate. Leave it still until **Calibrated** appears. This enables gyro and saves the measured drift for that player. If the pad moves, retry. Your previous calibration stays intact.
4. Hold the pad in your usual playing position and click **R3** to recenter. Under **Esc → Gamepad → Gyro aim**, adjust sensitivity, change the grip for one-handed play, remap recenter or switch gyro off. In a linked game, use each player's own window.

Gyro is relative. Recenter whenever your comfortable position changes. If you see **No motion sensor detected**, check that Windows exposes the original controller to the game. An XInput-only device or a controller presented as a virtual Xbox pad cannot supply gyro data. Try connecting directly and closing remapping software. If you switch controllers or their order, check the names and recalibrate. The two profiles live in `system256/gyro-p1.ini` and `system256/gyro-p2.ini`.

The game includes SDL3. No separate driver package or motion server is bundled or required by the game. This release was tested with two virtual motion controllers. Physical controller compatibility still needs confirmation.

## Go wide without giving away the ambush

A wider camera can reveal enemies waiting just outside the original picture. **16:9 Arcade Safe 2** widens the 3D view but holds back supported enemy models until they reach the original 4:3 boundary. Then the whole model appears, including the part still outside that boundary.

The camera and aiming math change together. Corner gauges move to the edges, prompts stay centered, and light effects get their own widescreen treatment. The final battle has widescreen support too. Switch back to **4:3 Original** from the pause menu whenever you like.

## Choose your window mode

**Borderless** fills the screen by default. Choose **Fullscreen** for monitor fullscreen or **Windowed** for a normal desktop window. Set **Window mode** in the launcher or under **Esc → Display** and resume. **F11** switches between a window and your current full-screen mode. Local co-op defaults to tiled borderless windows. It also offers Windowed and both Fullscreen Split-Screen layouts. The display shape and internal resolution are independent of window mode.

## Choose your cabinet

| Display | What to look for |
| --- | --- |
| **TC4 SD · 29-inch FST** | A sharper direct-view CRT look with a more visible raster. |
| **TC4 DX · 46-inch Projection** | Softer highlights and subtle scanlines inspired by the rear-projection Deluxe cabinet. |
| **Royale CRT** | An original Direct3D 11 shader inspired by CRT-Royale, with separate beam, phosphor mask, bloom and diffusion effects. |
| **Arcade, Soft, Sharp or Off** | Three more CRT looks, plus a clean view with the filter disabled. |

**Try the same scene twice.** Pause at the airport, switch between SD and DX, and watch the lettering against the sky. Both cabinet presets preserve the selected rendering resolution.

- **Original, 720p, 1080p, 4K and 6x** are available in the launcher and **Esc > Display**. The 6x preset renders at 3840 x 2688 before fitting the image to the selected aspect ratio and screen. It uses 44% more internal pixels than 5x (3200 x 2240). Selecting 6x in local split-screen runs both views at 6x regardless of the 4K checkbox.
- **Bloom** under **Esc → Display** controls the glow around bright scenery. **Original** keeps the arcade effect and is the default. **Reduced** halves the four glow layers and the separate glare around the airport skylights, preserving their tint. **Off** skips those effects. The CRT preset has its own effects. Resume to apply your choice.
- **Sharpness (CAS)** under **Esc > Display** adjusts contrast-adaptive sharpening from 0 (off, the default) to 100%. Start around 30% and reduce it if edges look harsh. This works independently of FXAA and the resolution. Resume to see the result. The Performance preset resets sharpness to zero.
- **Original arcade UI by default.** Enable **Esc → Display → HD UI** to upscale recognized HUD sheets locally from your own game files. Use **Dump HUD textures** for known sheets or **Dump all HUD textures** to include additional 2D textures such as the red P2 arrow. Enable it before loading a stage on the desired cabinet. Both options save original PNGs to `system256/hd-ui/dumps`. [Save edited PNGs](BUILD.md#dump-and-replace-hud-sheets) in `system256/hd-ui` to override the HUD. Existing RGBA files still work. No texture pack or portrait is bundled.
- **VSync, FXAA and 16× anisotropic filtering** enabled on fresh profiles. Saved settings are preserved.

## Hear the guide up close

The arcade cabinet put a dedicated voice speaker in front of the player. Enable **Guide speaker (close voice)** to bring those calls forward between your stereo speakers. The mixer gently lowers the background during speech and restores it as the voice fades. Separate sliders control music, voices, effects and master volume.

## Skip straight to the fight

Start from the opening sequence, jump into **any of the nine areas across three stages**, or go directly to the **final battle**. In Solo, you can select a chapter during the prologue. If the intro is still running, the game waits for the first safe point to switch. A loading screen covers the transition and game audio stays muted until the destination is ready. Open **Esc → Chapters** to change chapters without reopening the game. During Solo gameplay, including the playable prologue, toggle **Infinite Lives** and **Infinite Ammo** independently under **Esc → Chapters**. Both start off each session. Ammo is replenished for the four standard weapons. Scripted equipment keeps its normal rules. You can also repeat the boss encounters at the airport, in the laboratory or in the finale.

Choose **English, Japanese or Spanish** in the launcher. English is the default on either supported memory card. Spanish uses the arcade game's own text. Some HUD labels remain in English. The installer, launcher and PC pause menu stay in English.

### Arcade settings

Open **Arcade settings** beside the launcher title. Pick **Free Play** or coin play, difficulty **A–E** and **1–9 starting lives**, then choose **Save settings**. New installations start with coins, C (Medium) and three lives. Both local players share these choices. Match the settings on both PCs for LAN play.

With **Free Play** enabled, press the pedal on its own at the title screen, then select a mode. Holding the trigger and pedal together can open calibration.

**Open Test Menu** starts the original cabinet diagnostics in a separate Solo session. Use **↑ / ↓** to select and **Enter** to confirm. Press **Esc → Quit Game** to return to the launcher. Cabinet changes here are temporary. Use the launcher for saved settings. The original board checks may report a missing link or battery on PC. Physical cabinet diagnostics are not fully emulated.

## Support the project

Enjoying Time Crisis 4? If you'd like to help me keep testing dual-screen setups and fine-tuning light gun support, you can [buy me a coffee on Ko-fi](https://ko-fi.com/sveakungen). Contributions are optional. Thanks for playing and sharing your feedback!

## Portable installation

Run the Windows setup and select **Portable installation** to skip creating shortcuts. Choose a writable folder and move the entire folder with the game closed. The installer suggests a folder beside the setup executable. A custom destination is preserved.

## Arcade launcher

Choose **Game mode** to set up solo, local co-op or LAN. Open **Settings** for chapter selection, controls and display options. Use **Play** to return to the start screen.

The quick guide shows default bindings. During play, open the pause menu to check your controls and settings.

## Installation

Use **64-bit Windows**, a GPU with Direct3D 11 support and an empty local folder with at least **5 GB free**. You don't need a separate Python installation or compiler.

1. Put your **TSF1-HA HDD CHD v5** (for example `tsf1-ha.chd`) and one **A49 card** in the same folder. Use a supported TSF1001 or TSF1002 `.ps2` card, or extract **`tsf1002-na-a.ic002`** (World) or **`tsf1001-na-a.ic002`** (Japan) directly. Keep the original `.ic002` filename. No PowerShell conversion is needed. The World `_spr.ic002` file is optional and cannot be used on its own.
2. Add your System 256 BIOS (`r27v1602f.8g`) there or in a `bios` subfolder. Leave **System 256 BIOS** blank for automatic detection, or browse to or drop the BIOS file or a `sys256.zip` containing it into that field.
3. Run **Time-Crisis-4-Windows-Setup.exe**. Browse to your dump folder or drop it into **Game files**. Choose a different, empty folder under **Install location** and click **Install**. The first compilation can take several minutes.
4. Open **Time Crisis 4** from the Windows Start menu or run **Play Time Crisis 4.exe** in the installation folder. Setup adds the Start menu shortcut even if you skip the desktop shortcut. For a first run, choose **Solo** in the launcher and **Solo Play** in the game.

| Default controls | Coin | Start | Aim | Shoot | Pedal |
| --- | --- | --- | --- | --- | --- |
| P1 mouse | 5 | Enter | Mouse | Left click | Right click |
| P1 keyboard in Solo or local co-op | 5 | Enter | WASD | Left Ctrl | Left Shift |
| P2 keyboard in local co-op | 6 | 2 | Arrow keys | Right Ctrl | Right Shift |
| Gamepad | View | Start | Stick or gyro | RT / A | LT / B |

Setup leaves the input files untouched. Both 8,388,608-byte and 8,650,752-byte cards are supported. Setup verifies the A49 program and required files. It checks known boot and region data or an exact match to the [catalogued card image](https://github.com/mamedev/mame/blob/master/src/mame/namco/namcops2.cpp#L1140-L1159). The file size alone cannot identify the revision. The original disk image is still required.

If a card fails validation, use the latest full installer and select **Open log**. For a card error, share only the lines beginning with `Card` or `ERROR`. Keep the actual card, disk image and BIOS private.

## If the game freezes or closes unexpectedly

Leave the launcher open. If the picture freezes, **Alt+Tab** back to the launcher and choose **Report → Copy report** before ending the session. A game window that stops responding to Windows for a sustained period also triggers an automatic snapshot. A frozen picture can still respond to Windows, so use **Report** even if there is no warning.

An unexpected nonzero game exit opens the report automatically. Review it and include what was happening just before the problem. The launcher saves small text files under `system256/reports`. They include the version, Windows build, graphics adapter when available, launch options, process samples, frame and audio counters and any game exit code. The report excludes raw logs, memory dumps, screenshots, game files, local paths and LAN credentials. Nothing is sent automatically.

## Under the hood

**What gets recompiled?** Setup runs a modified [PS2Recomp toolchain](dependencies/BASELINES.md) on the program from your A49 card. It generates C++ and uses LLVM-MinGW to build a native Windows game library locally. The runtime provides the System 256 hardware services that the translated code expects. The installer removes its temporary compiler files once the build finishes.

| Engineering detail | How it works |
| --- | --- |
| [Two-cabinet Link Play](system256/tc4-link/linknet.py) | Local cabinets exchange data through a pair of shared ring buffers. Over LAN, each PC mirrors its side of the link. |
| [Camera](system256/arcade-safe-r13/tc4_camera.inl) and [visibility](system256/arcade-safe-r13/tc4_safe.inl) | The runtime adjusts the main projection and mesh visibility tests separately. It can hold early draw calls for an enemy and replay them together as the model enters view. |
| [HD interface](system256/royale/tc4_ui.cpp) | The renderer identifies HUD textures and binds high-resolution replacements at draw time. The game's graphics memory and original texture coordinates stay intact. |
| [Shader cache](tc4_shader_cache.py) | Each cabinet starts with a cache of **1,436 compiled shaders** gathered across the campaign, reducing the work needed when effects first appear. |
| [Audio timing](system256/tc4_tempo.h) and [guide speaker](system256/tc4_guide.h) | The audio producer adjusts tempo while preserving pitch to absorb frame-time spikes. The output callback reads 48 kHz stereo frames from a ring buffer. The guide has a separate mix path. |

Explore the [build guide](BUILD.md), [upstream projects and revisions](dependencies/BASELINES.md), [third-party notices](installer/notices-review) and [license](LICENSE). The **Time-Crisis-4-Source.zip** release asset includes the complete offline build dependencies.

## Updates and local data

Setup and the launcher check [GitHub Releases](https://github.com/davidptrssvea/Time-Crisis-4-Recomp/releases) in the background. You can install and play offline. The check requests public release information without sending game files, paths or settings.

- **Already installed?** End your session and select **Update available** in the launcher. Confirm the download. The launcher checks its SHA-256 digest, updates the program files and restarts. A green **Up to date / Check again** button confirms a successful check.
- **Older launcher?** Close the game and launcher. Extract **Time-Crisis-4-Update.zip** into the folder containing **Play Time Crisis 4.exe** and allow matching files to be replaced.
- **Installing from an older setup?** Select **Download** if offered, then close the old setup and run the verified download. **Install** installs the version shown in the current window.

The release is unsigned. Compare manual downloads with **SHA256SUMS.txt**. Settings, cabinet profiles and screenshots live under `system256` in the installation folder. Back up profiles before uninstalling. Keep your generated installation private.

**No arcade dump, BIOS or prebuilt game library is included in this repository or its releases.**

# Windows build from source

This archive contains the native host, local and LAN transport, rendering and audio code, the PS2Recomp tool sources used for the Windows build, the setup and launcher code and the local HUD scaler. The source is already integrated. No previous game project, working copy or external drive layout is needed.

## Git checkout or source archive

For an offline build, use **Time-Crisis-4-Source.zip** from the matching release assets. It contains all dependencies.

A Git checkout and GitHub's automatic source archives omit the large toolchain bundle. Copy only `dependencies/windows.zip` from the full source release into the same relative location before running `verify_source.py`. Keep that inner ZIP intact. Use the checksum in SOURCE-SHA256.txt to verify the bundle.

## Build tools

- Use an x64 Windows PC with Visual Studio 2022 Build Tools, MSVC v143, the Windows SDK and the .NET Framework 4.x C# compiler. Include the Desktop development with C++ workload.
- Use Python 3.12 or newer, CMake and Ninja. Put all three on PATH. The packaging scripts use only the standard library.
- Extract the archive to a short, writable folder such as C:\TC4-src. Use an x64 Native Tools Command Prompt. Keep all subdirectories intact.

The build checks and extracts the included [SDL 3.4.22 sources](https://github.com/libsdl-org/SDL/releases/tag/release-3.4.22) from `dependencies/SDL3-3.4.22.tar.gz`. The gamepad and sensor backend is linked statically into tc4link.dll. The SDL license is in `installer/notices-review/SDL3.txt`. Players do not need the development tools.

## Create the installer

Run these commands from the extracted root.

~~~bat
python -B verify_source.py
python -B system256\tc4-link\test_defaults.py
python -B build_native.py -j 3
python -B installer\package.py
python -B installer\verify_package.py
~~~

Run `python -B verify_source.py --archive` to create the distributable source ZIP in `out` from the verified manifest. Keep private artwork outside this manifest.

The native build creates out\tc4load-system256-r14.exe, out\tc4link.dll and out\ps2_recomp.exe. This step does not read a game image. The object cache is private to out. To retry an interrupted build with the same compiler and headers, use --resume. After changing any header or toolchain, run without --resume. Per-unit diagnostics and link response files are in out.

The packaged setup is installer\Time-Crisis-4-Windows-Setup.exe. Only run it with your own supported arcade files. Setup translates your A49 card and builds a guest library on your own PC. The setup process removes its temporary compiler directory. Keep the resulting installation private.

## Source layout

- native/jobs.json records relative source paths and compiler options for every native translation unit. build_native.py handles precompiled headers, compilation, libraries, the icon and the final link.
- system256/ps2xRuntime is the integrated runtime. Native rendering, vector processing, the I/O processor and third-party libraries are under native. The transport, launcher, input, and chapter logic are under system256/tc4-link.
- The active graphics integration is in the rendering and shim sources under native, with shared settings and shaders under system256/royale and system256/arcade-safe-r13.
- installer/Setup.cs implements setup. prepare.py handles revision checks, file import, translation, compilation and verification. make_guest.py and build_guest_audio_rpc.py are the local guest build steps.
- The developer dependency archive dependencies/windows.zip contains Windows DLLs, the private Python runtime, LLVM-MinGW and renderer resources. The six .lib files in native/deps/kzgs-deps/deps/lib are Windows SDK/import dependencies. They are included to allow an offline build. No compiled game host or translated guest is used as input.
- See dependencies/BASELINES.md for component ancestry and installer/notices-review for notices. The libchdr source snapshot accompanies its DLL. The archive includes binaries of third-party tools and libraries. It is not a bootstrap of every external compiler or library from source.

## Art and UI

The game starts with the original UI. When enabled in Display, HD UI scales recognized HUD sheets from the player's own runtime texture uploads in memory. Texture IDs, dimensions and sample checks in `system256/royale/tc4_ui_ids.inl` identify the sheets. The renderer preserves the original atlas coordinates. No separate image tools are needed.

### Dump and replace HUD sheets

1. Enable **Esc > Display > Dump HUD textures** and play through the menus or stages you want to edit. This option starts off, saves with your display settings and works independently of **HD UI**.
2. Open `system256/hd-ui/dumps` next to the game executable. Each recognized sheet encountered in the session is saved once at its original resolution, including sheets seen before you enabled dumping. Existing files are preserved. Disable dumping when finished.
3. Edit a copy in an image editor. Keep the eight-digit filename (for example `81ceb9b3.png`), sprite layout, aspect ratio and transparency. You can scale both dimensions together up to 4096 pixels per side. The original alpha bytes are preserved, so some graphics can look translucent in an editor.
4. Save the edited PNG directly in `system256/hd-ui`, enable **HD UI** and restart the game to reload the files. To undo an override, move it out of that folder and restart.

**Dump HUD textures** covers the 45 identified sheets in `system256/royale/tc4_ui_ids.inl`. Both local players can share the same dump folder. Shared sheets use the same filename.

**Dump all HUD textures** includes those sheets and discovers extra 2D textures, including P2 variants. Enable it under **Esc > Display** before entering a stage. Each cabinet saves its own setting. For P2, use **Solo > Play as P2** or enable the option in the second local window. Restart the session to capture textures already loaded before you enabled it. Turn both dump options off when finished.

Extra files use `hash-widthxheight.png`, for example `a8c08811-128x128.png` for the red P2 arrow. Keep the entire filename when placing your edited PNG in `system256/hd-ui`. Enable **HD UI** and restart. You can turn dumping off while using replacements.

Discovery looks for complete RGBA uploads with each dimension between 8 and 1024 pixels that are drawn with fixed texture coordinates and no palette. It can include subtitles or other 2D graphics and generate many files. Partial updates, indexed draws and the separate Solo portrait are outside its scope. The staging buffer is limited to 64 MiB per cabinet and can skip uploads when full.

For each sheet, the loader tries `<hash>.png`, then `<hash>.rgba` (tightly packed straight RGBA8 at five times both original dimensions), then local upscaling. The optional portrait accepts a square `solo.png` or the existing 1254 x 1254 `solo.rgba` in the same folder. The older `system256/arcade-safe-r12/solo.rgba` path still works. Keep local artwork and dumps out of source, installer and update archives.

## Language and display defaults

The English launcher saves game_language in system256/link-controls.ini. Both local cabinets share this value. The runtime selects the A49 game's language at the language getter, without changing the original card or disk. The launcher and PC menus stay in English. New profiles use VSync, FXAA and 16x AF. Values explicitly saved through the pause menu take precedence.

To test an A49 memory card locally without running the build, use `python -B installer/test_card.py "path-to-your-card.ps2"`. You can also pass the original tsf1002-na-a.ic002 or tsf1001-na-a.ic002 file. Mutation tests operate in memory. No game files are included in the repository.

Run test_defaults.py as shown above to check both players, the language choice, fresh profiles, older profiles and explicit overrides without using any arcade files.

## Virtual gyro test

After building the host, run the following in the same x64 tools prompt, from the source root. The test runs in a fresh temporary directory and creates two virtual SDL gamepads. It checks calibration, saving, movement rejection, button routing, recentering, loss of focus and disconnection without game files.

```bat
python -B system256/tc4-link/test_gyro.py
```

## Publishing a runtime update

The version in `installer/Updates.cs` (constant `Build`) drives the setup, helper and packaged version file. Increment it before each build. Use a fresh package build without `--reuse`. Run `python -B system256/tc4-link/test_updates.py` for offline validation and rollback tests.

Publish a stable GitHub release in `davidptrssvea/Time-Crisis-4-Recomp` with the matching tag, starting at `v0.1.0` and continuing with `v0.1.1` or higher. Attach both assets below before marking the release as latest. Keep the names exact. Include the matching source archive and SHA256SUMS.txt for manual verification.

- `Time-Crisis-4-Windows-Setup.exe` is the full offline installer.
- `Time-Crisis-4-Update.zip` contains the launcher and native runtime from the same package.

The clients compare three numeric version components and check asset size and SHA-256 against GitHub release metadata. Protect write access to the release repository. The digest does not replace publisher signing. Do not reuse a version tag. Test the patch on an existing installation before publishing.

The installed updater accepts only the members listed in `system256/tc4-link/updates.py` plus UPDATE.txt. Keep that contract for compatible updates. Changes to guest code, generated libraries, the bundled Python distribution, other dependencies or artwork outside this list require a separate installation or a migration release. Never attach a generated game folder, original arcade files or a private test archive.

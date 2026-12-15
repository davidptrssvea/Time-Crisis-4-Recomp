# Windows build from source

This archive contains the native host, local and LAN transport, rendering and audio code, the PS2Recomp tool sources used for the Windows build, the setup and launcher code, and the project's HD artwork. The source is already integrated. No previous game project, working copy or external drive layout is needed.

## Git checkout or source archive

For an offline build of v0.2.2, use [Time-Crisis-4-Source.zip](https://github.com/davidptrssvea/Time-Crisis-4-Recomp/releases/download/v0.2.2/Time-Crisis-4-Source.zip) from the release assets. It contains all dependencies.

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

The checked-in HD sheets are sufficient for normal builds. To change the vector shapes, edit system256/royale/tc4_ui_vectors.js. For this optional developer step, install Python Playwright and its Chromium browser, then run python build_tc4_ui.py. Keep the sheet IDs in tc4_ui_ids.inl consistent with the C++ renderer. The additional Solo portrait is a project-specific extension of the menu image, with its PNG and straight RGBA data under system256/arcade-safe-r12.

After intentionally changing the art, review the rendered output before refreshing installer/artwork.json with python refresh_artwork.py. Only the exact HUD IDs and Solo portrait are allowed. The installer uses a fixed manifest to reject missing or damaged graphics. Changed artwork will invalidate the original source checksums.

The multi-size icon is included as installer/TC4.ico. To regenerate it, change into installer, compile Icon.cs with the .NET Framework C# compiler, then run Icon.exe. The host resource is named GLFW_ICON.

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

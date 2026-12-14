# Time Crisis 4 Recomp for Windows

[Download the Windows installer](https://github.com/davidptrssvea/Time-Crisis-4-Recomp/releases/latest/download/Time-Crisis-4-Windows-Setup.exe) · [Releases and checksums](https://github.com/davidptrssvea/Time-Crisis-4-Recomp/releases/latest) · [Build from source](BUILD.md)

This unofficial Windows project builds the game locally from your own supported arcade files. No arcade dump, BIOS or translated game executable is distributed here.

Run **Time-Crisis-4-Windows-Setup.exe**. Use 64-bit Windows with Direct3D 11 and a new, empty folder on a local disk with at least 5 GB free. Setup builds a private copy and leaves the input files in place. The first build can take several minutes. No manual compiler or Python installation is needed.

## Files you supply

- An original TSF1-HA HDD CHD and either TSF1001 or TSF1002 version A49 .ps2 in one folder.
- Your System 256 BIOS, r27v1602f.8g. Put it in that folder, in a bios subfolder, or select it with **Choose BIOS**. A sys256.zip containing the same file also works.

The current build checks exact file revisions. A recompressed disk or modified memory card may fail validation. Setup does not download replacements. If installation fails, select **Open log** and check for personal folder names before sharing the log.

## Play

Open **Play Time Crisis 4.exe** or your desktop shortcut. Choose Solo, Local co-op, Host LAN or Join LAN. Use the same build on both computers for LAN. Each machine needs its own installation.

Select **Game language** in the launcher before starting. English is the default on either A49 card. Japanese is optional. The selection is saved when you launch and applies to both local players. The launcher, setup and PC pause menu stay in English.

Press **5** for a credit, then **Enter** to start. Press **Esc** for settings. Both players can configure controls and use **Input Test** from Solo. Use the **Display** tab for 4:3 or 16:9 Arcade Safe 2.

## Updates

Setup and the launcher check [GitHub Releases](https://github.com/davidptrssvea/Time-Crisis-4-Recomp/releases) in the background when opened. You can install and play offline. The check requests public release information. It does not send game files, paths or settings. A green **Up to date / Check again** button confirms a successful check. Select it to check again. If the check fails, use **Check for updates** to retry.

- **New installation** — If Setup offers a newer version, select **Download** and choose a new file name. Once verified, close the old setup and run the saved file. **Install** always installs the version shown in the current window.
- **Existing installation** — Open **Play Time Crisis 4.exe**. If an update is available, the launcher shows the version and the game displays a brief notice at startup. End your game session, select **Update available** and confirm. The launcher verifies the download, replaces the runtime files and restarts. Your data and settings stay in place.
- **Manual update or older launcher** — Close the game and launcher. Extract **Time-Crisis-4-Update.zip** into the folder containing **Play Time Crisis 4.exe** and allow matching files to be replaced. Update both PCs before playing over LAN.

## Local data

Settings, cabinet profiles and screenshots stay inside the install folder under system256. Back up profiles before removing your installation. Setup installs to an empty folder only. Keep your generated installation private, including the disk, BIOS modules and generated guest library.

## HD graphics

New profiles start with HD UI, VSync, FXAA and 16× anisotropic filtering enabled. Saved graphics preferences take priority. Press Esc and open Display to change HD UI. This preference is saved per profile. Setup includes 45 HD interface sheets and an extended Solo Play portrait. The rest of the imagery comes from your arcade files. Select the internal rendering resolution separately.

## Offline setup

The installer contains its own build tools. PS2Recomp translates the program on your card and LLVM-MinGW builds the local guest library. Setup removes the temporary compiler files when finished. No arcade dump, BIOS or prebuilt guest library is included in the release.

This release is unsigned. Compare the SHA-256 digest with the release manifest before installing. The companion source archive includes BUILD.md and separate checksums for its contents.

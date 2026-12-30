# Privacy policy and removal

This notice covers the project-maintained Time Crisis 4 setup, launcher and update helper. The original game, optional external front ends and linked websites have their own behavior and policies.

## Before installation

Select your own arcade disk, A49 card and compatible BIOS. Setup installs a runtime and builds a guest library locally, using temporary tools. It normally creates a Start menu shortcut and offers a desktop shortcut. Select Portable installation to skip both. Game profiles, control mappings, optional artwork, scores and logs are stored locally.

## Network use and choices

Opening setup or the launcher normally checks the latest public release on GitHub. To make checks manual, set the environment variable `SVEAKUNGEN_MANUAL_UPDATES` to `1` for the process before opening it. This option applies to builds containing this change. The update button remains available. Downloading an update requires your selection.

Update requests go to GitHub and its download infrastructure. They expose the client IP address, requested release path and normal HTTP headers. The update check does not send game files, profile contents, controller input, artwork or local logs. The project does not operate a separate analytics backend. Read [GitHub’s privacy statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement).

LAN play exchanges network addresses and gameplay data with the other cabinet. Use it only with trusted peers. Local linked play uses connections on the same PC. Following the optional support link in the project documentation takes you to [Ko-fi](https://more.ko-fi.com/privacy). Review logs for personal paths before posting an issue.

## Removing the software

Close setup, the launcher and the game. Back up profiles, saves and custom artwork. Confirm the exact dedicated installation folder before removing it. Keep your original arcade inputs and any unrelated files. Remove the Time Crisis 4 shortcuts you chose to create. A portable copy can be removed with its dedicated folder. You can also remove the downloaded setup package and its separate extraction folder.

Contact [the maintainer](https://github.com/davidptrssvea/Time-Crisis-4-Recomp/issues) about project behavior. Never include private information or game data in a public report.

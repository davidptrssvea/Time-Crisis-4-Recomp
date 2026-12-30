# Windows signing scope

The manual Verified build workflow checks the pinned toolchain and source manifest, compiles the host and C# programs, verifies the installer and update payloads, and stages two first-party Windows executables for review. No SignPath request, token or publisher certificate is configured.

To reproduce, follow [the build guide](../../BUILD.md), then run `./.github/signpath/prepare.ps1` from the repository root in PowerShell 7. Start with a clean output directory. Compare the resulting files to [launcher.xml](launcher.xml). The version parameter must be the four-part Windows product version, such as 0.2.28.0.

## Gates before signing

1. Confirm application acceptance, MFA, roles, project permissions, trusted GitHub connector and manual approval. Review the exact release commit, dependencies, licenses, metadata, open security reports and any external contributions.
2. Stage only Play Time Crisis 4.exe and TC4 Updates.exe from the source build for the initial request. Verify the signed results against the expected publisher and timestamps. Rebuild the payload, file digests and update ZIP using the signed bytes.
3. Review third-party redistribution terms and the complete embedded payload with SignPath before considering [setup.xml](setup.xml). It describes only the outer setup executable. Keep it separate from the initial request. Never sign third-party binaries, guest code, firmware, game data or a local installation. A No-Artwork rebuild changes the updater and installer and needs its own review.
4. Verify the final installer, update, user settings, signatures, ZIP checksums and a clean Internet-marked first launch. Generate GitHub attestations only for the final bytes intended for distribution.

[Code signing policy](../../CODE_SIGNING.md) · [SignPath GitHub connector](https://docs.signpath.io/trusted-build-systems/github)

# Code signing policy

**Status: preparing an application.** This project has no active SignPath Foundation certificate. A GitHub attestation and a SHA-256 checksum identify a build and its bytes. Neither is a Windows publisher signature. Check the release notes for the exact files covered by any future signing approval.

## Responsibilities

[Sveakungen (@davidptrssvea)](https://github.com/davidptrssvea) maintains the repository and is the proposed committer, external contribution reviewer and release approver. These roles currently belong to one maintainer. Outside contributors cannot approve signing. Require multifactor authentication on GitHub and SignPath for everyone with release access. Review outside changes, including build scripts and dependencies, before merging.

## Scope

The first proposed signing request covers Play Time Crisis 4.exe and TC4 Updates.exe built from our own C# sources. The setup wrapper is a separate proposal pending review of the embedded payload and third-party notices. Never request our signature on upstream binaries, compilers, the emulator components, the guest DLL generated on the player’s PC, or arcade data. Alternate editions need separate review before inclusion.

## Release procedure

1. Review the release commit, source licenses, version metadata, third-party notices and relevant security reports. Resolve unexplained detections before requesting a signature.
2. Build from the reviewed revision on a GitHub-hosted runner. Verify the input allowlist against the repository. Refuse files from local game folders, prebuilt executables substituted for a source build, and unexpected paths.
3. After provider approval, submit only the approved GitHub Actions artifact using the verified connector. The approver must check the exact revision, workflow, file list, product name and version and manually approve each request.
4. Verify Authenticode trust, publisher and timestamps. Rebuild dependent checksums after signing. Test first launch and updates on a clean Windows profile with Internet-marked downloads and security controls enabled. Publish checksums and attestations for the exact final assets.
5. Link this policy and list the signed files on the release page. Only after service activation, include the required attribution “Free code signing provided by [SignPath.io](https://signpath.io/), certificate by [SignPath Foundation](https://signpath.org/)”.

Please report suspicious files through [GitHub issues](https://github.com/davidptrssvea/Time-Crisis-4-Recomp/issues) with the release, filename, SHA-256 and detection name. Omit private paths and game data. Pause affected releases and cooperate with the provider if an incident is suspected.

[Privacy policy and removal](PRIVACY.md) · [SignPath conditions](https://signpath.org/terms)

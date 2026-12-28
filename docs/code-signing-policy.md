# Code Signing Policy

Free code signing provided by [SignPath.io](https://about.signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).

## Committers and Reviewers

- **Author / Maintainer / Approver:** [@sjhdeux0114](https://github.com/sjhdeux0114)
- All commits to `main` and all release tags (`v*`) are reviewed and approved by the maintainer before signing.

## Build and Signing Process

- All signed release artifacts (Windows executables, shell extension DLLs, installer, and the Windows 11 sparse identity package `EoriniZip.ContextMenu.msix`) are built exclusively on GitHub-hosted runners (`windows-latest`) from the public repository [`sjhdeux0114/EoriniZip`](https://github.com/sjhdeux0114/EoriniZip).
- Third-party components bundled with EoriniZip are documented in [THIRD_PARTY_NOTICES.txt](../THIRD_PARTY_NOTICES.txt) and include their respective licenses and source archives where required.

## Privacy Policy

This program will not transfer any information to other networked systems unless specifically requested by the user or the person installing or operating it.

- **Network activity:** The optional auto-updater contacts the public GitHub Releases API (`api.github.com` / `github.com`) solely to check for and download newer versions of EoriniZip when enabled by the user (controllable under **Preferences → Advanced** or via Help → **Check for updates...**). No telemetry, analytics, or personal data is collected or transmitted.

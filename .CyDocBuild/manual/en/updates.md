---
id: updates
title: Install, update and move a portable copy
description: Choose a package, retain your data and migrate from the older signed release.
section: Reference
order: 45
previous: mcp
next:
kind: guide
revision: 4
---

## Choose a distribution {#packages}

CyAudioLab 0.1.3 provides a Windows x64 setup and portable ZIP, plus Ubuntu 24.04 x86_64 `.run`, `.deb` and portable ZIP packages. Download from the [application release](https://github.com/MrMybal/CyAudioLAB/releases/tag/v0.1.3). Install the `.deb` with `sudo apt install ./CyAudioLab-0.1.3-linux-x64.deb`; make the `.run` executable and launch it directly. Keep the installed format for later updates. No publisher APT repository is added. Linux uses the system FFmpeg 6 libraries; portable packages do not install missing system prerequisites.

## Choose or change the installation folder {#location}

Windows setup defaults to `%LOCALAPPDATA%/Programs/CyAudioLab`; the Linux `.run` defaults to `$HOME/.local/opt/CyAudioLab`. The final folder is the real application name, without an installer suffix. Both assistants allow another destination chosen by you, subject to write permissions. There is no requirement to use Program Files. The `.deb` keeps its existing APT-managed location `/opt/mrmybal.cyaudiolab`; choose `.run` when you need the installer's directory selection.

Version 0.1.3 is a rebuilt application update with embedded Code Mode and on-demand documentation in its MCP server. It does not move an existing installation, including one in a custom or suffixed folder. Its shortcuts and uninstall entry keep referring to that installation. Save and back up cases and application data before changing location. Use the installed copy's standard uninstall while retaining configuration and data, then run the verified setup into an available destination; restore models and logs from backup if needed. Do not rename an installed program folder or edit its receipt or registry records. A fresh setup refuses an unrelated nonempty target: make the canonical destination available through the supported uninstall procedure rather than inventing a new suffix.

Portable copies retain their separate whole-folder move procedure below.

## GitHub mode and downloads {#trust}

This release explicitly uses CyInstaller **GitHub mode**: the configured repository, HTTPS and SHA-256 hashes protect transfer and file integrity. It has no Ed25519 release signature or signing key. A checksum is not an independent cryptographic publisher signature.

The release files are now public and readable without signing in. CyInstaller's online checks and downloads use unauthenticated requests to the configured repository; no GitHub token is stored in CyAudioLab. If access is restricted in the future, online updates will fail and you will need to obtain verified offline packages through an authorized session.

## Migrate an Ed25519 installation {#migration}

Version 0.1.0 was distributed with Ed25519 trust. A copy installed with that policy refuses a normal update to unsigned GitHub mode; replacing update.json or the engine does not authorize lowering its trust policy. The locally prepared 0.1.1 packages used the same older policy.

1. Save and close every case. Back up the case JSON, its assets, original recordings and application data outside the installation.
2. Use the old copy's standard uninstall and **retain configuration and data**. Do not choose clean removal or data deletion. Windows data remains under `%APPDATA%/CyLabs/CyAudioLab`; Linux data remains under `${XDG_DATA_HOME:-$HOME/.local/share}/CyLabs/CyAudioLab`.
3. Run the 0.1.3 offline installer as a fresh installation in the now-empty program directory. The application ID and data locations remain unchanged.
4. Restore local models and logs from your backup if needed: a standard uninstall preserves configuration and case data, but removes folders classified as cache or logs. Restore only application data, never the old `_cyinstall/` state. Reopen a saved case and verify it before removing your backup.

For an older portable copy, extract 0.1.3 into a separate empty folder. Copy only your `UserData/` and your case files as needed; do not copy the old `_cyinstall/`, receipt or executables. Keep the old copy and backup until the new one opens and verifies your cases. This is an explicit reinstall, not an automatic trust downgrade.

## Update this copy {#update}

**Help → Check for updates** opens the CyInstaller window from this copy's `_cyinstall/` directory. It handles checking, downloading, verifying and applying; the application remains usable if you select Later. Save your work and accept normal closure when applying. The new application handles `--cy-updated-from` and confirms successful startup after initialization. Failed checks are shown as errors, not as “up to date”.

Updates preserve the declared data folders and reject files with an incorrect SHA-256. CyInstaller retains one previous managed program version for rollback when available. Keep an external backup of evidence and cases regardless of program rollback.

## Move a portable copy {#portable}

Close it, then move the **entire extracted folder**. Its `_cyinstall/` engine and `UserData/` travel with it. Settings, local models, plugins and logs remain under `UserData/`; explicit `--data-dir` overrides take precedence. Symlinks sending the default portable data directory outside the copy are refused.

Two portable folders and an installed edition have separate updater state and local settings. Updating or rolling back one copy must not replace another. Original evidence referenced by a case is not embedded by moving the application: keep its source paths accessible. Reader bookmarks are browser data, separate from case annotations.

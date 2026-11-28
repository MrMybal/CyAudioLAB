---
id: updates
title: Install, update and move a portable copy
description: Choose a package, retain your data and migrate from the older signed release.
section: Reference
order: 45
previous: plugins
next:
kind: guide
revision: 2
---

## Choose a distribution {#packages}

CyAudioLab 0.1.2 provides a Windows x64 setup and portable ZIP, plus Ubuntu 24.04 x86_64 `.run`, `.deb` and portable ZIP packages. Download from the [application release](https://github.com/MrMybal/CyAudioLAB/releases/tag/v0.1.2). Install the `.deb` with `sudo apt install ./CyAudioLab-0.1.2-linux-x64.deb`; make the `.run` executable and launch it directly. Keep the installed format for later updates. No publisher APT repository is added. Linux uses the system FFmpeg 6 libraries; portable packages do not install missing system prerequisites.

## GitHub mode and private downloads {#trust}

This release explicitly uses CyInstaller **GitHub mode**: the configured repository, HTTPS and SHA-256 hashes protect transfer and file integrity. It has no Ed25519 release signature or signing key. A checksum is not an independent cryptographic publisher signature.

The distribution repository is private. Authorized users can sign in to download the offline packages. CyInstaller's online checks and downloads use unauthenticated requests, so they cannot retrieve private assets. No GitHub token is stored in CyAudioLab. Until the configured assets are readable anonymously, download each new offline package through your authorized GitHub session and install it manually.

## Migrate an Ed25519 installation {#migration}

Version 0.1.0 was distributed with Ed25519 trust. A copy installed with that policy refuses a normal update to unsigned GitHub mode; replacing update.json or the engine does not authorize lowering its trust policy. The locally prepared 0.1.1 packages used the same older policy.

1. Save and close every case. Back up the case JSON, its assets, original recordings and application data outside the installation.
2. Use the old copy's standard uninstall and **retain configuration and data**. Do not choose clean removal or data deletion. Windows data remains under `%APPDATA%/CyLabs/CyAudioLab`; Linux data remains under `${XDG_DATA_HOME:-$HOME/.local/share}/CyLabs/CyAudioLab`.
3. Run the 0.1.2 offline installer as a fresh installation in the now-empty program directory. The application ID and data locations remain unchanged.
4. Restore local models and logs from your backup if needed: a standard uninstall preserves configuration and case data, but removes folders classified as cache or logs. Restore only application data, never the old `_cyinstall/` state. Reopen a saved case and verify it before removing your backup.

For an older portable copy, extract 0.1.2 into a separate empty folder. Copy only your `UserData/` and your case files as needed; do not copy the old `_cyinstall/`, receipt or executables. Keep the old copy and backup until the new one opens and verifies your cases. This is an explicit reinstall, not an automatic trust downgrade.

## Update this copy {#update}

**Help → Check for updates** opens the CyInstaller window from this copy's `_cyinstall/` directory. It handles checking, downloading, verifying and applying; the application remains usable if you select Later. Save your work and accept normal closure when applying. The new application handles `--cy-updated-from` and confirms successful startup after initialization. Failed checks are shown as errors, not as “up to date”.

The private-repository limitation applies to the update window too. On an accessible feed, updates preserve the declared data folders and reject files with an incorrect SHA-256. CyInstaller retains one previous managed program version for rollback when available. Keep an external backup of evidence and cases regardless of program rollback.

## Move a portable copy {#portable}

Close it, then move the **entire extracted folder**. Its `_cyinstall/` engine and `UserData/` travel with it. Settings, local models, plugins and logs remain under `UserData/`; explicit `--data-dir` overrides take precedence. Symlinks sending the default portable data directory outside the copy are refused.

Two portable folders and an installed edition have separate updater state and local settings. Updating or rolling back one copy must not replace another. Original evidence referenced by a case is not embedded by moving the application: keep its source paths accessible. Reader bookmarks are browser data, separate from case annotations.

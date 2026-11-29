# Local release preparation — GitHub mode

Build and validate each native distribution with `scripts/package-windows.ps1` and `scripts/package-linux.sh`. The manifests explicitly require `signing.mode: github`, without a signing key or signature step. `toolchain.json` pins the official engine ZIP digests: verify them before extracting/executing. The platform manifests retain the established identity, data paths and shortcut targets. Both enable autonomous portable output with local `UserData/`; Linux also produces .run and .deb without a publisher APT source.

Before a Windows/Linux GitHub release, assemble one common metadata set, rather than uploading two files named `update.json` or `cyinstaller.json`:

```powershell
python scripts/prepare-release.py --windows build/dist/0.1.2/windows `
  --linux build/dist/0.1.2/linux --out build/dist/0.1.2/publish `
  --engine PATH_TO_VERIFIED_CYINSTALL
```

Replace the engine path. The output must be empty. The script checks identities, trust modes, versions, asset sizes and SHA-256 values, copies the native assets, then uses CyInstaller to generate common metadata. It never uploads anything or runs GitHub Actions. Do not pass the older Ed25519 update document as an ordinary GitHub-mode upgrade: the change requires the manual reinstall described in the bilingual manual. Public trust records from v0.1.0 are retained under `trust/`, with no private key.

`cyinstaller-release.json` is embedded by both packaging scripts and declares both platforms. Its exact content must match the published manifest: the Debian updater checks that identity after APT installs the package. The platform-specific manifests remain reference configurations. Its hidden, unmodifiable `native_platform` option derives from CyInstaller's `{os}` variable, selecting the matching prerequisites and shortcut without adding an installer question. Normal Windows paths stay unchanged; the Linux application's existing XDG data root is also tracked as an extra data directory. Portable paths match the native manifests on both platforms. Keep these fields consistent when editing the platform manifests.

Review and validate `publish/` before upload. It contains one `cyinstaller.json`, one `update.json` with both platform maps and SHA256SUMS.txt, alongside installers, portable archives, update payloads and engines. There is no update.json.sig in this explicit mode. The current release files are public and readable anonymously, as required by online checks/downloads. Publisher authentication stays outside application files. Inspect workflows before pushing/publishing; use [skip ci] and temporarily disable only the relevant workflows when needed, restoring their original states afterwards.

## Installation folders and packaging without compilation

All manifests keep the real product name `CyAudioLab` and explicitly set `install.allow_custom_dir: true`. They omit `install.default_dir` to preserve the existing engine defaults: `{programs}/{app.name}` for the allowed user scope. No suffix or new parent is introduced. Shortcuts retain `{app.name}` and targets based on `{install_dir}`; the engine manages uninstall display names and registration. Existing installations are never moved by changing defaults. Follow the bilingual manual for controlled uninstall/reinstall if relocation is required; do not rename program folders or fabricate receipts/registry records. The native Debian location remains managed by APT.

Use `-SkipBuild` for `package-windows.ps1`, or `--skip-build` before the positional arguments of `package-linux.sh`, to reuse a compiled, validated build. Both still stage the Desktop component and run CyInstaller. Compare the resulting application binaries with the previous published package before replacing assets of the same application version. Build the Linux packages under WSL and embed the exact shared manifest in the `.deb` as well.

These conventions follow CyInstaller main commit `d0d6ae28e4cbcf3139e97bcb7a42d1e33fa17e79` ([AGENTS.md](https://github.com/MrMybal/CyInstaller/blob/d0d6ae28e4cbcf3139e97bcb7a42d1e33fa17e79/AGENTS.md), [integration guide](https://github.com/MrMybal/CyInstaller/blob/d0d6ae28e4cbcf3139e97bcb7a42d1e33fa17e79/Documentation/DocData/guides/CYINSTALLER-INTEGRATION.fr.md)).

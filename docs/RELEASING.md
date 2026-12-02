# Releasing TileRack

How a TileRack release is built and published. Paths are relative to the repository root.

## Prerequisites

- Everything from "Building from source" in `README.md` (Visual Studio 2022 C++ tools, CMake, Ninja), and JUCE
  8.0.15 in `external/JUCE` (the source archive must contain it so it builds offline).
- Inno Setup 7, or Inno Setup 6.3 or later. `tools\release.ps1` finds `ISCC.exe` in `external\tools\innosetup`,
  `%LOCALAPPDATA%\Programs\Inno Setup 7` (or `6`), `Program Files\Inno Setup 7` (or `6`) or on `PATH`.
- Optional: pluginval in `external\tools\pluginval` (the release runs it at strictness 10 on the shipped bundles).
- Optional: git. In a git work tree the source archive holds the files git would commit
  (`git ls-files -co --exclude-standard`); without git (e.g. in an unpacked source archive) it holds the files on
  disk. Either way `docs/progress/`, `build/`, `dist/` and `external/` (apart from the JUCE parts) are left out.

## Steps

1. Set the version in `CMakeLists.txt` (`project(TileRack VERSION x.y.z ...)`, the single source of truth) and add
   the release to `CHANGELOG.md`. Never change the manufacturer code, the plugin codes or the installer's `AppId`:
   that would break saved projects and upgrades.
2. Make sure nobody (no editor, no other tool) changes the tree while the release runs. The script takes a snapshot
   of every source file (list + SHA-256) before it builds and refuses to write the source archive if a file changed
   afterwards, because the archive must correspond to the binaries.
3. Build the release:

   ```powershell
   powershell -ExecutionPolicy Bypass -File tools\release.ps1 -Clean [-SourceUrl <public repository URL>]
   ```

   It builds `build\Dist` (Release, `TILERACK_DEV_TOOLS=OFF`, `TILERACK_BUILD_TESTS=OFF`), runs the test suite and
   pluginval, scans what ships for the Windows user name, home path and git e-mail address, and writes to `dist\`:
   `TileRack-<ver>-Setup-x64.exe`, `TileRack-<ver>-VST3-x64.zip`, `TileRack-<ver>-src.zip` and `SHA256SUMS.txt`.
   `-SourceUrl` goes into the About text (it is compiled in, so use the same URL for every step of one release),
   the README, the installer's Add/Remove Programs links and `SOURCE_ARCHIVE.txt`.
4. Test the installer without admin rights (installs into `build\installer-test`, never into Program Files):

   ```powershell
   powershell -ExecutionPolicy Bypass -File tools\test-installer.ps1 -StageDir build\Dist\stage
   ```

5. Optionally prove that the source archive builds offline: add `-VerifySource` to step 3.
6. Publish all four files from `dist\` together. Do not publish a `dist\` that is older than the last change to the
   tree; re-run step 3 instead.

## Code signing (optional)

Without a certificate everything ships unsigned and SmartScreen warns about an unknown publisher. With one:

- Certificate in the store (recommended, no password involved):
  `tools\release.ps1 -CertThumbprint <SHA-1 thumbprint>` for `CurrentUser\My`, plus `-MachineStore` for
  `LocalMachine\My` (typical for HSM / EV token setups).
- A `.pfx` file: `tools\release.ps1 -PfxPath <file>.pfx`, with its password in the `TILERACK_PFX_PASSWORD`
  environment variable (or `-PfxPassword`, which is visible in the process list while the script runs). The password
  never appears in the script's or the Inno Setup compiler's output; signtool's own command line holds it while
  signtool runs.

`signtool.exe` comes from the Windows SDK. The script signs every shipped `.exe` and `.vst3`, then Setup and its
uninstaller, and verifies each signature. `-TimestampUrl` picks the RFC 3161 timestamp server.

## Silent installs

`TileRack-<ver>-Setup-x64.exe /VERYSILENT /NORESTART` installs everything. A silent install closes a DAW that has
TileRack loaded **without asking**; add `/NOCLOSEAPPLICATIONS` to leave it running (the locked files are then replaced
at the next restart). `/COMPONENTS=fx,instrument` leaves out the Standalone app.

## Publishing the repository

The source archive next to each release is the complete corresponding source; publishing the git repository is
optional. If you do publish it:

- Publish from a **fresh history** (a new repository, or an orphan branch with the release tree as its first commit)
  under an author identity and e-mail address you are happy to make public (a no-reply address, or one you list in
  `tools/public-emails.txt`). Do not push an existing development
  history: commits keep their authors' names and e-mail addresses, and old revisions can contain local paths that the
  current tree no longer has. `tools\release.ps1` warns when the history contains author or committer addresses that
  are neither no-reply addresses nor listed in `tools/public-emails.txt` (addresses the authors chose to publish).
- Leave out `docs/progress/` (internal working notes; the release archives never contain it), e.g. by adding it to
  `.gitignore` in the public repository.
- Then pass the repository URL as `-SourceUrl` to the next release.

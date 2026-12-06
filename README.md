# Zanphar's Setup

A self-contained Win32 installer for **Zanphar's Suite** — a bundle of small
Windows tools (ZanTV, Zanphar's WinSuite, Statigen, NVIDIA Broadcast, OSDMic,
ZanBar and friends). It is one `.exe` with the whole suite compressed inside it:
no runtime, no installer framework, no side files to keep together.

Everything is plain C++ built with MinGW-w64 against the Win32 API. The wizard,
the unpacking, the registry work and the uninstaller are all in this repository.

## What the installer does

- **Wizard.** An Inno Setup-style property sheet: sidebar with the app icon,
  name, slogan and version; then Welcome, License Agreement, Information,
  Select Destination Location, Installing and Finished. Documents from the
  payload (`LICENSE.MD`, `README.MD`, `CHANGES.MD`, `NOTICES.MD`) are rendered
  inside the wizard page, so the license and release notes are read in place
  rather than opening an external viewer. The Information page only appears
  when the payload actually carries those documents.
- **Embedded payload.** `pack.py` compresses `payload_stage/` into
  `payload.bin` as a `ZSP3` container: a file count, then per file its path, a
  compression method, a CRC-32 of the unpacked bytes, the original size, the
  stored size and the data. Compression is Windows' own (LZMS via
  `cabinet.dll`), which is why neither side links a compression library. The
  installer verifies each CRC before writing, so a damaged entry fails loudly
  instead of landing on disk as garbage.
- **Install.** Files are extracted to the chosen folder, an optional Start Menu
  group (named after `AppName`, one link per suite program) is created, and the
  app is registered in Programs and Features under
  `Software\Microsoft\Windows\CurrentVersion\Uninstall\ZanpharSetup`. An install
  manifest (`ZanpharSuite.files`) records exactly what was written.
- **Failed installs leave no trace.** Every path that did not exist before the
  install is journaled as it is created; if any later step fails (extraction,
  shortcut creation, registration) the journal is unwound and the files, the
  folders and the registry key are removed again. Pre-existing files are left
  alone, since an overwritten file cannot be restored.
- **Uninstaller.** `uninstaller.cpp` builds a small stub that is embedded in the
  installer and copied into the install folder. It deletes only the files listed
  in the manifest, never follows a path out of the install folder, and leaves
  anything the user put there untouched.
- **Elevation.** The installer requires administrator rights (`app.manifest`);
  the Setup.ini Builder does not, since it only edits a text file.

## Building

### Prerequisites

- **MinGW-w64** with `g++` and `windres` on `PATH`
- **Python 3** on `PATH`
- **Windows 10/11 SDK** for `mt.exe`, used to embed the UAC and
  common-controls manifests
- A **`payload_stage/`** folder containing the suite files to ship. It is not in
  the repository (see *Repository contents* below).

`reb.bat` hard-codes the `mt.exe` path (`C:\Program Files (x86)\Windows
Kits\10\bin\10.0.26100.0\x64\mt.exe`) and the output folder
(`C:\Users\Bored\Desktop\Projects`). Adjust those two lines if your SDK version
or layout differs.

### Running the build

```bat
reb.bat
```

It runs eleven steps in order and stops at the first failure:

| Step | What it does |
| --- | --- |
| 1 | `pack.py` — compress `payload_stage/` into `payload.bin` |
| 2 | `check_payload.py` — payload matches `payload_expected.txt`, unpacks byte-identically, rejects a damaged entry |
| 3 | `check_docs.py` — the wizard picks the right LICENSE/README/CHANGES/NOTICES |
| 4 | `check_uninstaller.py` — manifest-driven deletion, including escape attempts |
| 5 | `builder.bat` — compile `SetupIniBuilder.exe` |
| 6 | Compile the uninstaller stub and embed its manifest |
| 7 | `windres` — resources (icon, payload, Setup.ini, uninstaller stub) |
| 8 | `g++` — compile the installer |
| 9 | `mt.exe` — embed the `requireAdministrator` manifest |
| 10 | `check_branding.py` — the exe carries the current `Setup.ini` |
| 11 | Move the finished exe to the output folder |

If any step fails the build prints `Build failed - nothing was published.`,
exits non-zero and leaves the previously published exe in place, so a broken
tree can never replace a working installer.

The individual checks can be run on their own:

```bat
python check_payload.py            :: packs first; --no-pack to check payload.bin as-is
python check_docs.py --no-pack
python check_uninstaller.py
python check_branding.py "Zanphar's Setup.exe"
python check_payload.py --update   :: accept the current payload as the new baseline
```

The three C++ checks are harnesses that `#include` the real `installer.cpp` /
`uninstaller.cpp`, so they exercise the shipping code rather than a copy of the
rules.

### Continuous integration

`.github/workflows/build.yml` runs `reb.bat` on a `windows-latest` runner on
every push to `main` (and on demand) and uploads `Zanphar's Setup.exe` as the
`zanphars-setup` artifact, so the binaries come out of the committed code
instead of being checked in. A newer push cancels the run it supersedes, so the
artifact that survives is the one built from the newest commit. The workflow
installs MinGW-w64 and Python, locates the SDK's `mt.exe`, and hands `MT` and
`OUTDIR` to `reb.bat`; locally both keep the defaults above.

The suite's own files in `payload_stage/` are not sources of this repository, so
the workflow takes them from a `payload_stage.zip` asset (a zip of the
`payload_stage` folder) on a release; it uses the newest release that has that
asset. To ship a new payload, replace the asset. Without it the workflow stops
and says the asset is missing, and a checkout that already contains
`payload_stage/` is used as-is.

## Setup.ini branding

All user-visible wording and the default install folder live in **`Setup.ini`**
at the root of this repository. That file is the source of truth.

```ini
[Setup]
AppName=Zanphar's Setup          ; window caption and message box titles
ProductName=Zanphar's Suite      ; the product being installed
Slogan=Installer                 ; line under the name in the sidebar
AppVersion=1.0.0                 ; sidebar and Programs and Features
License=CharlieWARE SOFTWARE License
AppPublisher=Charles McDonald
DefaultDir=C:\Program Files\Zanstaller
```

How the values reach the installer:

1. **Compiled in.** `installer.rc` embeds `Setup.ini` as resource `RCDATA 102`,
   and `installer.cpp` reads it through `LoadSetupInfo()` /
   `ParseSetupIni()`. Because of this the values are baked into the exe — after
   editing `Setup.ini` you must **rebuild** for the change to appear. Step 10 of
   `reb.bat` exists to catch exactly that mistake: it compares the bytes inside
   the produced exe with `Setup.ini` on disk and fails when they differ, or when
   a key is misspelled or missing.
2. **Overridable at run time.** A `Setup.ini` placed next to the installer `.exe`
   takes precedence over the embedded copy, so branding can be changed on a
   shipped installer without rebuilding.
3. **Anything absent falls back** to the built-in defaults compiled into
   `installer.cpp`.

Keys are case-sensitive and are matched against `ApplySetupKey()`. `Version` and
`Publisher` are accepted as aliases for `AppVersion` and `AppPublisher`; any
other key name is ignored by the installer, which is why the branding check
rejects unrecognised keys.

### Setup.ini Builder

`SetupIniBuilder.exe` (built from `builder.cpp` by `builder.bat`, step 5 of
`reb.bat`) is a small form over those seven values. It edits `Setup.ini` in
place, preserving comments, key order and line endings, appends a key that is
missing and warns about unknown keys — so the file can be changed without
hand-editing text. It runs without elevation.

## Repository contents

| Path | Purpose |
| --- | --- |
| `installer.cpp` | The wizard, `Setup.ini` parsing, `ZSP3` unpacking, install journal and rollback, registry registration |
| `uninstaller.cpp` | The uninstaller stub embedded in the installer |
| `builder.cpp` | The Setup.ini Builder GUI |
| `pack.py` | Builds `payload.bin` from `payload_stage/`, with exclusion lists and document BOM checks |
| `payload_expected.txt` | Baseline of payload paths and sizes, checked by `check_payload.py` |
| `check_*.py` / `check_*.cpp` | The four build checks |
| `reb.bat` | The full build |
| `builder.bat` | Builds only the Setup.ini Builder |
| `Setup.ini` | Branding and install defaults (source of truth) |
| `*.rc`, `app.ico`, `*.manifest` | Resources and UAC/common-controls manifests |

Generated artifacts — `payload.bin`, `payload_stage/`, `*.res` and the built
`*.exe` files — are not tracked. `reb.bat` regenerates all of them.

## Licence

The wizard footer shows the licence named by `License=` in `Setup.ini` (currently
**CharlieWARE SOFTWARE License**), and the full agreement ships in the payload
as `LICENSE.MD`. The bundled applications keep their own licences, listed in
`NOTICES.MD` and under `ZanTV/licenses/`.

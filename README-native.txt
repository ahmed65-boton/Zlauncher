Zlauncher v1.0.0 (Windows x64)
================================================
Release source combines the menu/debug fix and access-violation-fixed native
installer. PowerShell is not needed at runtime. Render Regions is enabled
experimentally for Low only; benchmark on the target GPU.

FILES
  zl-install.c        Native installer implementation; exports zl_install.
  CMakeLists.txt      DLL build configuration (MSVC /MT and static dependencies).
  zlauncher_win.c     Updated Win32 bridge: loads zl-install.dll beside EXE.
  zlauncher.goose     Interactive launcher and profile management.
  vcpkg.json          Pinned static dependency manifest.
  WindowLock.java     Unchanged Java agent source.
  window-lock.jar     Unchanged prebuilt agent.
  MANIFEST.MF         Java agent manifest.

BUILD (x64 Developer PowerShell for Visual Studio 2022)

Install vcpkg if not already available. For example:
  git clone https://github.com/microsoft/vcpkg.git D:/Programs/vcpkg
  & D:/Programs/vcpkg/bootstrap-vcpkg.bat -disableMetrics
  $env:VCPKG_ROOT = 'D:/Programs/vcpkg'

From the ZLauncher folder containing these source files:
  & "$env:VCPKG_ROOT/vcpkg.exe" install --triplet x64-windows-static
  cmake -S . -B build-native -G "Visual Studio 17 2022" -A x64 "-DCMAKE_TOOLCHAIN_FILE=$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows-static
  cmake --build build-native --config Release
  Copy-Item .\build-native\Release\zl-install.dll . -Force

Rebuild the existing native launcher (one time, because the bridge changed):
  goose check zlauncher.goose
  goose --standalone -O2 -o launcher.c zlauncher.goose
  cl /nologo /O2 /MT /GL /Gy /Gw launcher.c zlauncher_win.c /Fe:zlauncher.exe bcrypt.lib /link /LTCG /OPT:REF /OPT:ICF /STACK:16777216
  Remove-Item launcher.c, launcher.obj, zlauncher_win.obj, zlauncher.exp, zlauncher.lib -ErrorAction SilentlyContinue

Verify:
  dumpbin /exports zl-install.dll
  dumpbin /dependents zl-install.dll
  zlauncher

RUNTIME FILES TO COPY TO THE THINKPAD
  zlauncher.exe
  zl-install.dll
  window-lock.jar
PowerShell, vcpkg, Goose, and the MSVC build tools are not needed on the
ThinkPad for launching the game. Old zlauncher_install.ps1 is not called.
Do not delete the old working executable/installer until the DLL is tested.

DETAILS
- Same zl_install(root, java, version) ABI, synchronous 1=success, 0=failure.
- WinHTTP HTTPS requests, Windows trust store, TLS 1.2; BCrypt SHA-1/SHA-256;
  cJSON and libzip/zlib statically linked. No embedded or launched PowerShell.
- Detects Java 8 x64 via managed JDK, JAVA_HOME, PATH, vendor folders and
  JavaSoft registry; installs a SHA-256-verified Temurin JDK if necessary.
- Installs official 1.8.8/1.8.9 metadata, client, libraries, assets, native DLLs,
  legacy logging mitigation, OptiFine I7/M5 and the existing window-lock agent.
- Graphics presets: Low (4 chunks, 40 FPS), Balanced (6 chunks, 120 FPS),
  Quality (8 chunks, 260 FPS). Render Regions: Low on, others off.
  Resolution independently selectable: 800x600 or 640x480.
  Selected presets still overwrite their own keys only.
- Skips valid cached files, uses unique temporary files and atomic replacement.
  Existing assets and extracted native DLLs retain size-only cache checks as
  in the PS1; newly downloaded hashed assets are checked.
- Official downloads without a published hash in the old script (including
  OptiFine and fallback Maven coordinates) still do not have pinned hashes.
- OS-version regular-expression rules are skipped rather than guessed; only
  the two supported legacy game versions and their listed OptiFine profiles
  are accepted. WinHTTP proxy handling may differ from PowerShell's.
- Automatic Mesa downloading remains disabled; the old Defender-quarantined
  archive is not restored. Existing manually installed Mesa is not removed.

VALIDATION
  Release packaging checked against the menu/debug fix and corrected C installer.
  Both metadata path formatting fixes retained. ZIP integrity checked.
  This release has not been compiled or run on Windows here. Fresh installation,
  actual game launch and Render Regions performance require testing.

Zlauncher v1.0.0 - portable packaging kit

This kit is NOT a runnable distribution. The compiled Windows EXE and DLL
were not supplied. Build v1.0.0 on Windows from the full source archive.
Extract this kit into that project folder, then run:

  powershell -NoProfile -File .\package-portable.ps1

The script creates Zlauncher-v1.0.0-portable.zip containing exactly:
  zlauncher.exe
  zl-install.dll
  window-lock.jar

No PowerShell script is included in the resulting runtime ZIP.
The script packages existing binaries; it does not compile or verify their version.
Test the binaries before distribution. Java and Minecraft files are installed
separately by the launcher when required.

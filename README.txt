Zlauncher v0.3.8 interactive source update (Windows x64)
Based on v0.3.7 source, latest available Java installer hotfix, debug C bridge, and packaged window-lock agent fix.

Back up your existing project. Copy these files into the existing ZLauncher source folder (do not copy the HP's Mesa-modified Java to the ThinkPad).
In x64 Developer PowerShell, run:
  goose check zlauncher.goose
  goose --standalone -O2 -o launcher.c zlauncher.goose
  cl /nologo /O2 /MT /GL /Gy /Gw launcher.c zlauncher_win.c /Fe:zlauncher.exe bcrypt.lib /link /LTCG /OPT:REF /OPT:ICF
Stop if any command fails. Keep zlauncher.exe, zlauncher_install.ps1, window-lock.jar together on the target PC.

Run zlauncher with no arguments. One profile is selected automatically; multiple profiles prompt for ID. A fresh installation asks for username and creates a password-protected 1.8.9 profile. Existing profiles keep their base version. OF y/n selects OptiFine or vanilla. Presets apply only on interactive launches; existing argument-based launches retain their earlier behavior (including 800x600). Password uses the existing native verification/create mechanism. The selected resolution is passed to installer and game. Window agent blocks resizing, not F11.

Presets: 1 low (4 chunks, 60 FPS), 2 balanced (6 chunks, unlimited), 3 quality (8 chunks, unlimited). Smooth FPS off for all. Unrelated options retained. Existing Mesa selection unchanged. On ThinkPad use clean Java with hardware graphics. No automatic Mesa download changes.

The source was edited and reviewed in Linux; Goose/MSVC and Windows PowerShell runtime tests were not available. Compile and test on Windows before deployment. The user's locally modified installer was not supplied; this uses the latest available prior hotfix, not that local copy.

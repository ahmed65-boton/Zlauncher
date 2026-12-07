Just put the fries in the bag, vro 🥀🥀🥀

Just do these simple-ahh commands line by line, or download the zip if you're lazy asf and ain't a dev, ig. Also, the CMake build is for compiling zl\_install.c into a DLL; could I add it to Goose standalone? Yes, but I want to have a DLL, so argue with the wall:



goose check zlauncher.goose



goose --standalone -O2 -o launcher.c zlauncher.goose



cl /nologo /O2 /MT /GL /Gy /Gw launcher.c zlauncher\_win.c /Fe:zlauncher.exe bcrypt.lib /link /LTCG /OPT:REF /OPT:ICF /STACK:16777216



Remove-Item launcher.c, launcher.obj, zlauncher\_win.obj, zlauncher.exp, zlauncher.lib -ErrorAction SilentlyContinue



cmake --build build-native --config Release


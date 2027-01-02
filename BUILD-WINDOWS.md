# Horizon FREEDV V8.0.8 - Windows x64 build

Horizon edition by HB9TIH Marco. The NORA and Mondrian CAT sideband change is
based on Rodger G4MQL's contribution. This archive contains the application source,
the Japanese catalog, the Windows installer script, the FreeDV backend and
RADE snapshots, and the integrated NBeeTV source and models.

## Source layout

- freedv-gui-3.0.0-dev1 contains the V8.0.8 application source corresponding to Windows build 8.0.8.
- freedv-gui-3.0.0-dev1/dependances/freedv-backend contains FreeDV Backend
  revision 833a74f5293e33f23fdda1850a131de10950402a with Horizon radio text, Reporter mode synchronization and PSK queue discard changes applied.
- freedv-gui-3.0.0-dev1/dependances/rade-c contains revision
  79e3374f1cebd8bbccf037243c7f6d83b1ebac14. The packaged backend uses this
  snapshot instead of fetching the moving main branch.
- NBeeTv-0.8.5 contains NBeeTV 0.8.5 with the Horizon radio-text callbacks and
  CMake registration already applied. Its models are in models/.
- NBeeTV-voice-dependencies contains the exact RADE and Opus source trees
  used to build the linked NBeeTV library, including the Opus model sources.
- Horizon-FREEDV-8.0.8-Windows-x64.nsi is the Windows setup recipe.
- Licences contains the license and attribution files from the Windows release.
- Bluetooth-PTT.txt describes Manfred DJ5BM’s Bluetooth PTT contribution.
- PACE V1 by Pieter Ibelings (N4IP) is under contrib/voice-modems/pace.
  Its C99 source, model weights, upstream revision and MIT notice are included.
- Escher by Pieter Ibelings (N4IP) is under contrib/voice-modems/escher.
  Its C99 source, model weights, upstream revision and MIT notice are included.
- The previous English and Japanese v5.0.9 manuals are included as references.

The historical 3.0.0-dev1 directory name is inherited from FreeDV. Horizon's
display version (V8.0.8) and update version (8.0.8) are defined in src/defines.h. The patches retained
in dependances/ are for reference. Applying them again is unnecessary.

## Compile

Open an MSYS2 CLANG64 shell with the x86_64 LLVM-MinGW toolchain first in PATH.
Use CMake, GNU Make, Git, gettext, patch and the normal FreeDV build
prerequisites and the Microsoft .NET 8 SDK for the Windows Bluetooth PTT helper. Some third-party components are fetched by CMake. The Windows
installer also requires Unicode NSIS with Modern UI 2.

Run from the folder containing this file.

    root="$(pwd)"
    src="$root/freedv-gui-3.0.0-dev1"
    toolchain="$src/cross-compile/freedv-mingw-llvm-x86_64.cmake"

    cmake -S "$root/NBeeTv-0.8.5" -B "$root/nbtv-build" \
      -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DCMAKE_BUILD_TYPE=Release \
      -DNBTV_VOICE=ON -DNBTV_BUILD_TESTS=OFF \
      -DFETCHCONTENT_SOURCE_DIR_RADE_C="$root/NBeeTV-voice-dependencies/rade_c" \
      -DFETCHCONTENT_SOURCE_DIR_NBTV_OPUS="$root/NBeeTV-voice-dependencies/opus"
    cmake --build "$root/nbtv-build" --target horizon-nbtv --parallel

    cmake -S "$src" -B "$root/horizon-build" \
      -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DCMAKE_BUILD_TYPE=Release \
      -DBUILD_TESTING=OFF -DBOOTSTRAP_WXWIDGETS=ON -DHORIZON_BUILD_BLE_PTT=ON \
      -DFREEDV_VERSION_TAG=horizon-v8.0.8 \
      -DFETCHCONTENT_SOURCE_DIR_FREEDV_BACKEND="$src/dependances/freedv-backend" \
      -DHORIZON_NBTV_IMPORT_LIBRARY="$root/nbtv-build/horizon-nbtv/libhorizon-nbtv.dll.a"
    cmake --build "$root/horizon-build" --target freedv freedv_translations --parallel

For native Windows CMake tools, convert paths passed via -D to Windows-style
absolute paths with cygpath -am if your shell does not translate them.

## Stage the Windows installer

Use CMake install with a staging prefix named Horizon-FREEDV-8.0.8-stage
next to the NSIS script. Confirm that the following files are present.

- Include the self-contained bin/HorizonBlePtt.exe built by the horizon_ble_ptt target.
- Rename the installed bin/freedv.exe to bin/Horizon FREEDV.exe.
- Keep the runtime DLLs alongside it. The Windows release uses libc++.dll,
  libunwind.dll, libwinpthread-1.dll, libhamlib-4.dll, librade.dll,
  liblpcnetfreedv.dll and WebView2Loader.dll from the build and its dependencies.
- Copy libhorizon-nbtv.dll from nbtv-build/horizon-nbtv into bin. Put all 38 official
  NBeeTV model files from NBeeTv-0.8.5/models/ in bin/nbtv-models.
- Put the files from src/gui/dialogs/map-web in bin/horizon-map. Keep
  contrib/horizon-paypal.png in bin as horizon-paypal.png.
- Copy share/locale from the build tree into stage/share/locale. Include the
  Japanese freedv.mo and wxstd.mo in ja/LC_MESSAGES.
- Keep bin/voice-models/pace.bin and Licences/pace-MIT.txt.
- Copy COPYING, LICENSE-NOTICE.txt, NBeeTV.txt and Licences into the stage.
  Keep the remaining component notices from the archive under Licences.

The NSIS script expects the source folder and the staging folder to be
siblings. Run makensis on Horizon-FREEDV-8.0.8-Windows-x64.nsi. Its OutFile
points to ../outputs. Create that directory or change OutFile to your intended
destination. Setup writes bin/horizon-language.txt using the selected language.

## Changes in 8.0.8

V8.0.8 - Reporter station double-click tuning contributed by Manfred DJ5BM. Double-click selects frequency and supported modem in RX, with connected CAT and frequency control enabled. An unknown station mode retains the selected modem.
Escher RX and TX require CAT-confirmed FM at or above 25 MHz. The configured reporting frequency alone does not enable Escher.

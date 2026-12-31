#!/usr/bin/env bash
# Horizon FREEDV 8.0.4 + ESCHER: cross build for Windows x64 on Ubuntu 24.04 / WSL.
# Needs the llvm-mingw "bin" directory in PATH.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
work="${1:-$HOME/horizon-8.0.4}"
zip=Horizon-FREEDV-8.0.4-Sources.zip
for t in x86_64-w64-mingw32-clang cmake git patch unzip curl makensis msgfmt makeinfo; do
    command -v "$t" >/dev/null || { echo "Missing tool: $t"; exit 1; }
done

mkdir -p "$work/outputs"
cd "$work"
if [ ! -d Horizon-FREEDV-8.0.4-Sources ]; then
    curl -fL -C - -o "$zip" "https://github.com/hb9tih/Horizon-FREEDV/releases/download/v8.0.4/$zip"
    unzip -q "$zip"
fi
root="$work/Horizon-FREEDV-8.0.4-Sources"
src="$root/freedv-gui-3.0.0-dev1"
toolchain="$src/cross-compile/freedv-mingw-llvm-x86_64.cmake"

if [ ! -f "$src/src/EscherModem.cpp" ]; then
    # own temporary repository, so git apply works on a plain directory
    git -C "$src" init -q
    git -C "$src" apply --whitespace=nowarn "$here/escher-8.0.4.patch"
fi

cmake -S "$root/NBeeTv-0.8.5" -B "$root/nbtv-build" \
    -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DCMAKE_BUILD_TYPE=Release \
    -DNBTV_VOICE=ON -DNBTV_BUILD_TESTS=OFF \
    -DFETCHCONTENT_SOURCE_DIR_RADE_C="$root/NBeeTV-voice-dependencies/rade_c" \
    -DFETCHCONTENT_SOURCE_DIR_NBTV_OPUS="$root/NBeeTV-voice-dependencies/opus"
cmake --build "$root/nbtv-build" --target horizon-nbtv --parallel "$(nproc)"

cmake -S "$src" -B "$root/horizon-build" \
    -DCMAKE_TOOLCHAIN_FILE="$toolchain" -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_TESTING=OFF -DBOOTSTRAP_WXWIDGETS=ON -DHORIZON_BUILD_BLE_PTT=OFF \
    -DFREEDV_VERSION_TAG=horizon-v8.0.4 \
    -DFETCHCONTENT_SOURCE_DIR_FREEDV_BACKEND="$src/dependances/freedv-backend" \
    -DHORIZON_NBTV_IMPORT_LIBRARY="$root/nbtv-build/horizon-nbtv/libhorizon-nbtv.dll.a"
cmake --build "$root/horizon-build" --parallel "$(nproc)"

# Staging folder, as described in BUILD-WINDOWS.md
stage="$root/Horizon-FREEDV-8.0.4-stage"
# the DLL dependency scan has to find the NBeeTV library
mkdir -p "$root/horizon-build/external/dist/bin"
cp "$root/nbtv-build/horizon-nbtv/libhorizon-nbtv.dll" "$root/horizon-build/external/dist/bin/"
rm -rf "$stage"
cmake --install "$root/horizon-build" --prefix "$stage"
bin="$stage/bin"
mv "$bin/freedv.exe" "$bin/Horizon FREEDV.exe"
cp "$root/nbtv-build/horizon-nbtv/libhorizon-nbtv.dll" "$bin/"
mkdir -p "$bin/nbtv-models" "$bin/horizon-map" "$stage/Licences"
cp -r "$root/NBeeTv-0.8.5/models/." "$bin/nbtv-models/"
cp -r "$src/src/gui/dialogs/map-web/." "$bin/horizon-map/"
cp "$src/contrib/horizon-paypal.png" "$bin/"
loader="$(find "$root/horizon-build" -name WebView2Loader.dll -path '*x64*' | head -1)"
[ -n "$loader" ] || loader="$(find "$root/horizon-build" -name WebView2Loader.dll | head -1)"
cp "$loader" "$bin/"
for mo in freedv wxstd; do
    f="$(find "$root/horizon-build" -name "$mo*.mo" -path '*ja*' | head -1)"
    if [ -n "$f" ]; then
        mkdir -p "$stage/share/locale/ja/LC_MESSAGES"
        cp "$f" "$stage/share/locale/ja/LC_MESSAGES/$mo.mo"
    fi
done
cp "$root/COPYING" "$root/LICENSE-NOTICE.txt" "$root/NBeeTV.txt" "$stage/"
cp -r "$root/Licences/." "$stage/Licences/"
cp "$here/../third_party/escher/escher.bin" "$bin/"
cp "$here/../third_party/escher/LICENSE" "$stage/Licences/escher-MIT.txt"
nsh="$root/Horizon-FREEDV-8.0.4-uninstall.nsh"
grep -q "escher.bin" "$nsh" || sed -i '0,/RMDir/s//Delete "$INSTDIR\\bin\\escher.bin"\r\nRMDir/' "$nsh"

for f in "Horizon FREEDV.exe" escher.bin libhorizon-nbtv.dll libhamlib-4.dll librade.dll \
         liblpcnetfreedv.dll WebView2Loader.dll nbtv-models voice-models horizon-map horizon-dxcc; do
    [ -e "$bin/$f" ] || { echo "Missing in installer: bin/$f"; exit 1; }
done

mkdir -p "$root/../outputs"
(cd "$root" && makensis -V2 Horizon-FREEDV-8.0.4-Windows-x64.nsi)
ls -lh "$root/../outputs/"*.exe

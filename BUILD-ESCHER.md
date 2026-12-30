# Horizon FREEDV with the ESCHER mode

> **This page builds the old Horizon 1.0.** For the current version 8.0.4 with
> ESCHER use [horizon-8.0.4/](horizon-8.0.4/README.md).

## Cross build for Windows x64 on Ubuntu 24.04 (also WSL)

```sh
sudo apt update
sudo apt install build-essential cmake git nsis gettext autoconf automake libtool \
    pkg-config texinfo wget curl unzip xz-utils

cd ~
V=llvm-mingw-20261202-ucrt-ubuntu-22.04-x86_64
wget https://github.com/mstorsjo/llvm-mingw/releases/download/20261202/$V.tar.xz
tar xf $V.tar.xz
export PATH="$HOME/$V/bin:$PATH"

git clone -b escher https://github.com/fnordism/Horizon-FREEDV
cd Horizon-FREEDV
cmake -S . -B build_windows -DCMAKE_BUILD_TYPE=Release \
    -DFREEDV_VERSION_TAG=horizon-v1.0 \
    -DCMAKE_TOOLCHAIN_FILE="$PWD/cross-compile/freedv-mingw-llvm-x86_64.cmake"
cmake --build build_windows --parallel $(nproc)
cmake --build build_windows --target package
```

The installer is `build_windows/FreeDV-*-windows-x86_64.exe`.

## ESCHER

Neural digital voice for **FM on VHF/UHF**, about 6 kHz wide; not for SSB.
It is [Escher v1.0](https://github.com/ibelinp/escher-vocoder) by Pieter
Ibelings (N4IP) and Claude, MIT license (`third_party/escher/LICENSE`).

- Select it with the **MODEM** button while the modem is stopped.
- Transmit through the flat data port of the radio (9600 baud input), not the
  microphone input. Set about 3.5 kHz peak deviation.
- Receive with squelch open, noise reduction and tone controls off.
- `escher.bin` has to be next to `freedv.exe` (the installer does this).

Status: builds; not yet verified on the air. The received callsign is not shown,
and the decoder runs on the audio thread.

## Changes needed to make the build work

- Codec2 is copied into the build tree (CMake 3.28 stopped on the source tree).
- `freedv-backend` and RADE are pinned to the revisions in `REVISIONS-DU-BUILD.md`.
- Hamlib 4.7.2: Windows timer fix in `cmake/hamlib-windows.patch`.
- OmniRig: log format strings.
- Packaging: find the LPCNet DLL and prefer the DLLs from this build.

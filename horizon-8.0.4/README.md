# Horizon FREEDV 8.0.4 with ESCHER

The git history of Horizon FREEDV only contains version 1.0. Newer versions are
published as a source archive on the releases page, so this folder holds a patch
and a build script for that archive (about 800 MB, downloaded by the script).

Ubuntu 24.04 or WSL:

```sh
sudo apt install build-essential cmake git patch nsis gettext autoconf automake \
    libtool pkg-config texinfo wget curl unzip xz-utils
export PATH="$HOME/llvm-mingw-20261202-ucrt-ubuntu-22.04-x86_64/bin:$PATH"
./build.sh
```

Installer: `~/horizon-8.0.4/outputs/`. The Bluetooth PTT helper is not built
(it needs the .NET 8 SDK). ESCHER is an FM mode for VHF/UHF, see
`../BUILD-ESCHER.md` for radio settings. Not yet tested on the air.

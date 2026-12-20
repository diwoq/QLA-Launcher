# QLA Launcher

[Download for Windows x64](https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-win64.zip)

[Linux x64](https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-linux-x64.tar.gz) · [Linux ARM64](https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-linux-arm64.tar.gz)

On Windows extract the ZIP and run **qla-launcher.exe**. On Linux extract the archive for your CPU and run **./qla-launcher** as your regular user. For x64 use

```sh
tar -xzf qla-launcher-linux-x64.tar.gz
./qla-launcher
```

Linux builds target Ubuntu 24.04 or compatible systems with libcurl, OpenSSL 3 and a graphical desktop.

Select the game folder containing the original game data. The launcher checks signed QLA releases and installs changed components.

## Build and test

Clone with submodules. Install CMake 3.22+, Python 3, a C++17 compiler and the SDL3 build dependencies. Linux also needs libcurl and OpenSSL development packages.

```bash
git submodule update --init --recursive
python -m pip install 'cryptography>=44'
cmake -S code/launcher -B build/launcher -DCMAKE_BUILD_TYPE=Release -DQLA_PUBLIC_KEY="$(cat game-public.hex)"
cmake --build build/launcher --config Release --parallel
python -B code/launcher/test_updates.py build/launcher/launcher-tests
```

On Visual Studio use build/launcher/Release/launcher-tests.exe for the last step.

## Updates

Version 1.0.0 is the bootstrap download. Its serial is 1. Legacy QLA clients receive a bridge through the signed game manifest. New clients keep their running binary unless a signed launcher release has a higher serial. A missing launcher feed leaves game updates available.

For subsequent releases increment launcherSerial in main.cpp and the displayed version in ui.cpp. Build each supported target. Sign the release on the trusted signing machine with the QLA offline key. Publish the contents of the output directory together under the matching v-prefixed tag. Keep the signing key out of the repository.
Place qla-launcher-windows-x64.exe and optional windows-arm64, linux-x64 and linux-arm64 equivalents in inputs. Run `python code/launcher/release.py inputs release 1.0.1 2` with the intended version and serial.

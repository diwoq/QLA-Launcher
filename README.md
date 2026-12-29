<h1 align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/launcher-logo.png"><img src="docs/launcher-logo-dark.png" width="44" align="absmiddle" alt=""></picture> QLA Launcher</h1>

<p align="center">
  Install QLA and keep your game files up to date.
</p>

<p align="center">
  <a href="https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-win64.zip"><img src="docs/release/launcher-windows-split-en.svg" width="187" alt="Launcher · Windows x64"></a><a href="https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-linux-x64.tar.gz"><img src="docs/release/launcher-linux-split-en.svg" width="187" alt="Launcher · Linux x64"></a><br>
  <sub>ARM64　<a href="https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-win-arm64.zip">Windows</a>　·　<a href="https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-linux-arm64.tar.gz">Linux</a></sub>
</p>

## First launch

1. Extract the archive and run `qla-launcher.exe` on Windows or `./qla-launcher` on Linux as your regular user.
2. Select the game folder and click **Install**. The launcher is copied into that folder. Vulkan is selected by default.
3. If QLA is missing, the same window downloads and installs it. If the nine Quake III Arena packs are missing, import them or choose Skip.
4. The server browser then opens in that session. Later launches open the browser directly. The launcher checks signed releases and downloads only changed components. Autoupdate installs those updates by itself and leaves Play manual.

The launcher recognizes both `baseqz/pak00.pk3` and the original `baseq3/pak00.pk3`. QLA and Quake Zero share SDL3. QLA installs its own packages in `baseqz/qla/` and uses renderer libraries with the `qla-` prefix.

If an older launcher reports an update check failure after the switch to `baseqz`, close QLA and the launcher. Download the [latest launcher](https://github.com/diwoq/QLA-Launcher/releases/latest) for your platform, replace only `qla-launcher.exe` (Windows) or `qla-launcher` (Linux) in the game folder, and start it again. Keep `launcher.json` and your game files.

Linux builds target Ubuntu 24.04 or compatible systems with libcurl, OpenSSL 3 and a graphical desktop.

## Build and test

Clone with submodules. Install CMake 3.22+, Python 3, a C++17 compiler and the SDL3 build dependencies. Linux also needs libcurl and OpenSSL development packages.

```bash
git submodule update --init --recursive
python -m pip install 'cryptography>=44'
cmake -S code/launcher -B build/launcher -DCMAKE_BUILD_TYPE=Release -DQLA_PUBLIC_KEY="$(cat game-public.hex)"
cmake --build build/launcher --config Release --parallel
ctest --test-dir build/launcher -C Release -R "^launcher-network$" --output-on-failure --no-tests=error
python -B code/launcher/test_updates.py build/launcher/launcher-tests
```

On Visual Studio use build/launcher/Release/launcher-tests.exe for the last step.
The network test uses local UDP fixtures for both master and game servers. It requires no game installation or public network access.

## Server queries and launch options

For an installed game the resizable browser opens on Home. The last played server appears there as a card, with Last played on the map image. Settings can hide that card. The Theme dropdown switches White, Graphite, Coal, Rose or Teal. Open Servers, select a row, then use Favorite and Pin to Home on the server card. The context menu has the same actions. Drag card headings to reorder them. The bell watches activity or a free slot while the browser is running. Set the player threshold in Settings. Game and launcher updates download in that same window: a full-width progress bar sits along the bottom with speed, size, remaining time, Pause and Cancel. Changelog shows the short QLA player notes from WHATSNEW.md and the launcher notes from this build. The public server list loads only on Servers. Stop ends that scan. Favorites and History refresh only the servers on those pages. On Favorites, enter an IPv4 address or IPv4:port and click Add. The launcher detects Q3A or QL from the server reply. A missing port uses 27960. First installation uses the compact window for the game folder, the QLA download and the optional Q3A import, then opens the browser. Explicit command-line launches still use the compact window.

By default, starting `qla` or `qla-vulkan` opens the launcher first. Settings → **Start game through launcher** can turn that off, so the game starts directly and updates stay in `qla-launcher`. Autoupdate installs a signed game or launcher update without pressing Update. It does not start the game.

By default, the launcher minimizes to the taskbar when you play or connect and restores the server browser when the game exits. This also applies to existing installations. In **Settings → Launch → On game start**, choose **Keep open** or **Close launcher** to change this behavior. Turn off **Restore on game exit** to leave the launcher minimized. Closing the launcher manually leaves the game running.

Opening the launcher again brings the existing window forward. A newer downloaded launcher still offers to upgrade the installed copy. Accepting the upgrade closes the old launcher before replacement. Finish the game and any pending updates before upgrading manually.

On Quit, compatible clients notify the launcher as soon as the game window closes. Play, Connect and updates wait for the process to finish. Older clients and crashes use process-exit detection.

After an upgrade, dots mark new settings. A setting counts as seen after two seconds in view or as soon as you use it. Its dot stays until you leave the page. Fresh installations start without dots.

While minimized, the browser pauses rendering and regular server scans. Servers with active alerts still use the configured refresh interval. Updates wait until the game exits and the launcher is visible.

Use F5 or the refresh icon in the top bar to refresh the current page. On Servers that reloads the public directory. In Servers, Q3A addresses sharing a cleaned name, mode and map appear as one row. Click the xN badge to open a list of the copies under the click and pick an endpoint. Favorites and History keep individual addresses. Servers reporting Players_Red and Players_Blue in Q3A status replies show two team columns.

Right-click a server row or card to connect, manage favorites and pins, set an alert, copy the game address or hide servers. Hide can match a single game and query endpoint, an IP across all ports, or an exact name without Quake colors. Rules only affect Servers. Remove individual rules under Settings → Ignore list.

For offline UI screenshots run `launcher-tests --browser-preview <game-folder>` from a writable output directory with SDL_VIDEO_DRIVER=dummy and SDL_RENDER_DRIVER=software. This renders six PNG files using sample server data and local map previews without launching the game.

Direct Connect and `qla-launcher --connect host[:port]` accept an IPv4 address or a domain such as `arena.example.org` or `arena.example.org:27961`. The launcher uses the first IPv4 address and defaults to query port 27960. It checks the protocol and passes the game port to the client. Use `qla-launcher --reconnect` to repeat the last connection. Place an optional `--renderer vulkan` before the connection option. The last 100 launch requests and the browser settings are stored in launcher.json. A launch does not confirm that the server accepted the player.

The separate build tool `server-check q3a` or `server-check ql` counts public endpoints without polling every server. Q3A combines id Software and ioquake3 results for protocols 68 and 71. Both games have independent query queues. Use `server-check browser` to test the first visible QL result with up to eight addresses per catalog. No game files are required for these checks.

On x86-64, QL requests the internet server list through the installed Steam client (AppID 282440). If Steam is unavailable or returns no usable addresses, the launcher requests the QL directory from [QuakeHub](https://quakehub.net). No Web API key is required. Each launcher process waits at least 90 seconds between QuakeHub requests, even after errors or repeated F5 presses. Live player counts and ping come directly from the game servers over UDP.

Use `server-check q3a IPv4:port` or `server-check ql IPv4:port` to inspect one endpoint. A value of -1 means the field is unavailable. Use `server-check auto IPv4:port` to test game detection without starting the client. The network library uses [libbzip2](https://sourceware.org/bzip2/) by Julian Seward for compressed A2S packets.

## Updates

Version 1.0.0 is the bootstrap download. Its serial is 1. Version 1.0.1 uses serial 2. Version 1.0.2 uses serial 3. Version 1.0.3 uses serial 4. Version 1.0.4 uses serial 5. Version 1.0.5 uses serial 6. Version 1.0.6 uses serial 7. Legacy QLA clients receive a bridge through the signed game manifest. New clients keep their running binary unless a signed launcher release has a higher serial. A missing launcher feed leaves game updates available.

For a later release increment launcherSerial in main.cpp, the displayed version in ui.cpp and browser_ui.inl, and the matching CHANGELOG.md heading, then push main. CI builds the four platforms, signs `manifest.json` with the repository Actions secrets and publishes `v`-prefixed Latest. Keep the signing key out of the repository. Add `QLA_SIGNING_KEY` and `QLA_SIGNING_PASSWORD` once under Settings → Secrets and variables → Actions. `QLA_SIGNING_KEY` is `private.qla.enc` in base64. The public key can stay in `game-public.hex`.

# QLA Launcher changelog

## 1.0.8 (2026-12-30)

- Fixed a second automatic update that could show "Update failed" after a successful installation.
- Removed a duplicate update check after setup.
- Fixed a race that could overwrite settings or the installed version in launcher.json during an update.

## 1.0.7 (2026-12-29)

- Added Quake Zero folder detection and support for QLA packages in baseqz/qla. Updates keep Quake Zero renderers and game packages intact.

## 1.0.6 (2026-12-29)

- Fixed GPU usage while minimized. The launcher now stops rendering during setup, downloads, updates and server connections while background tasks continue.

## 1.0.5 (2026-12-29)

- Dots on Settings and new options highlight changes after an upgrade. The launcher remembers which options have been seen.
- Opening the launcher again brings its window forward. Newer downloaded builds can still upgrade the installed launcher.
- Compatible clients notify the launcher on Quit so it can restore before the game process finishes.
- The launcher now minimizes to the taskbar on Play or Connect and restores the server browser when the game exits. Settings can disable automatic restoration, keep the launcher open or close it on launch.
- Minimized launchers pause rendering and regular server scans while keeping server alerts active.
- Scrolling through Settings no longer draws controls over the navigation bar.

## 1.0.4 (2026-12-26)

- The QL browser now gets its server list from Steam on x64. If Steam is unavailable or returns no usable addresses, the browser uses QuakeHub and shows a source link.
- Repeated refreshes reuse the QuakeHub list for 90 seconds while the launcher checks live server details directly.
- Direct Connect and `--connect` now accept domain names and IPv4 addresses with or without a port. The default port is 27960.

## 1.0.3 (2026-12-25)

- Connect reuses a running game when the client can accept the server address.
- Retry stays in the browser after a failed update.
- About shows the launcher and game versions with GitHub links.
- The launcher closes without restoring the compact window.

## 1.0.2 (2026-12-23)

- Changelog cards keep their full rounded background at the top of the list.

## 1.0.1 (2026-12-23)

The launcher is now a server browser for Quake Live and Quake III Arena.

- After installation, Home shows pinned servers and the last match.
- Servers lists public games. Search, filters, favorites and history stay in the same window.
- Open a server to see the map, players and ping, then connect.
- First launch installs the launcher into the game folder, downloads QLA when needed, and can import Quake III Arena packs.
- Game and launcher updates download in the browser. Starting the game stays a separate step.
- Settings cover the theme, activity alerts, hidden servers and whether the game starts through the launcher.

## 1.0.0 (2026-12-20)

- First public launcher release.

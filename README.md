<p align="center">
  <a href="README.ru.md">Русский</a> / <strong>English</strong>
</p>

<h1 align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/launcher-logo.png"><img src="docs/launcher-logo-dark.png" width="44" align="absmiddle" alt=""></picture> QLA Launcher</h1>

<p align="center">
  Install, update and launch <a href="https://github.com/diwoq/Quake-Live-Arena"><strong>Quake Live Arena</strong></a>.<br>
  Browse Quake III Arena and Quake Live servers in one place.
</p>

<p align="center">
  <a href="https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-win64.zip"><img src="docs/release/launcher-windows-split-en.svg" width="187" alt="Launcher · Windows x64"></a><a href="https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-linux-x64.tar.gz"><img src="docs/release/launcher-linux-split-en.svg" width="187" alt="Launcher · Linux x64"></a><br>
  <sub>ARM64　<a href="https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-win-arm64.zip">Windows</a>　·　<a href="https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-linux-arm64.tar.gz">Linux</a></sub>
</p>

<div align="center">
<details>
<summary>Screenshots</summary>

![QLA Launcher · Home](docs/screenshots/home.png)

![QLA Launcher · Servers](docs/screenshots/servers.png)

</details>
</div>

## What is QLA?

[Quake Live Arena](https://github.com/diwoq/Quake-Live-Arena) lets you play on Quake III Arena servers from Quake Live with the familiar interface and settings.

## First launch

Quake Live and Quake III Arena are required to play.

1. Extract the archive and run `qla-launcher.exe` on Windows or `./qla-launcher` on Linux.
2. Confirm the Quake Live folder and click **Install**.
3. If prompted, click **Import Q3A packs** and select your Quake III Arena folder.
4. Click **Play** or join a server.

Explore **Settings** to choose a theme or turn on automatic updates for the game and launcher.

## Config Center

Open **Configs** to compare Classic, Diwoc's and Mirage's across five scenes. Switching profiles keeps the current scene. Click the image to enlarge it and use the arrow keys to browse. Screenshots show the full preset.

Previews load from GitHub on demand and stay in `config-center/cache` next to the launcher. Starter settings and previously loaded images work offline. Only a successful GitHub catalog refresh clears previews for removed profiles. Downloaded CFGs and backups are preserved.

**Submit a config** by sending the maintainer a sanitized CFG, display name, short description and any Workshop HUD link. Specify whether to publish binds and sensitivity. Remove passwords, private messages and server details. You can also [prepare a pull request](tools/config-center/README.md) using the same scenes as the other profiles.

**Download** saves a copy without switching. **Use profile** opens a category picker. Grey categories are unavailable. Confirm to use your selection for **Play** and server connections. **Edit selection** reopens the picker. Cancel or press Esc to discard changes. Close the game to switch profiles. Select **My config** next to **Play** to return to your own settings.

The launcher rebuilds a separate profile directory on every preset launch. Changes made in the game stay separate from your personal settings. **My backups** offers manual backups and restore, and keeps the last ten automatic backups. Restoring first saves your current files.

---

<p align="center">
  <a href="https://github.com/diwoq/Quake-Live-Arena">Quake Live Arena</a> · <a href="https://github.com/diwoq/Quake-Live-Arena/blob/main/docs/Documentation.md">Documentation</a> · <a href="https://github.com/diwoq/QLA-Launcher/releases">All releases</a> · <a href="https://github.com/diwoq/QLA-Launcher/issues">Report a bug</a><br>
  <a href="docs/Development.md">Development</a> · <a href="CHANGELOG.md">Changelog</a> · <a href="COPYING.txt">GPL-2.0</a>
</p>

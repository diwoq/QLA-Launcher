<p align="center">
  <strong>Русский</strong> / <a href="README.md">English</a>
</p>

<h1 align="center"><picture><source media="(prefers-color-scheme: dark)" srcset="docs/launcher-logo.png"><img src="docs/launcher-logo-dark.png" width="44" align="absmiddle" alt=""></picture> QLA Launcher</h1>

<p align="center">
  Устанавливайте, обновляйте и запускайте <a href="https://github.com/diwoq/Quake-Live-Arena"><strong>Quake Live Arena</strong></a>.<br>
  Находите серверы Quake III Arena и Quake Live в одном окне.
</p>

<p align="center">
  <a href="https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-win64.zip"><img src="docs/release/launcher-windows-split-en.svg" width="187" alt="Launcher · Windows x64"></a><a href="https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-linux-x64.tar.gz"><img src="docs/release/launcher-linux-split-en.svg" width="187" alt="Launcher · Linux x64"></a><br>
  <sub>ARM64　<a href="https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-win-arm64.zip">Windows</a>　·　<a href="https://github.com/diwoq/QLA-Launcher/releases/latest/download/qla-launcher-linux-arm64.tar.gz">Linux</a></sub>
</p>

<div align="center">
<details>
<summary>Скриншоты</summary>

![QLA Launcher · Главная](docs/screenshots/home.png)

![QLA Launcher · Серверы](docs/screenshots/servers.png)

</details>
</div>

## Что такое QLA?

[Quake Live Arena](https://github.com/diwoq/Quake-Live-Arena) позволяет играть на серверах Quake III Arena из Quake Live с привычным интерфейсом и настройками.

## Первый запуск

Для игры нужны Quake Live и Quake III Arena.

1. Распакуйте архив и запустите `qla-launcher.exe` в Windows или `./qla-launcher` в Linux.
2. Подтвердите папку Quake Live и нажмите **Install**.
3. При необходимости нажмите **Import Q3A packs** и выберите папку Quake III Arena.
4. Нажмите **Play** или подключитесь к серверу.

Загляните в **Settings** — там можно выбрать тему оформления или включить автообновление игры и лаунчера.

## Config Center

Откройте **Configs**, выберите Classic, Diwoc's или Mirage's и сравните пять сцен. При смене профиля кадр сохраняется. Нажмите на картинку, чтобы увеличить её. Стрелки влево и вправо переключают сцены. На скриншотах показан полный конфиг.

Кадры загружаются с GitHub при просмотре и сохраняются в `config-center/cache` рядом с лаунчером. Без сети доступны три стартовых конфига и уже загруженные кадры. Лаунчер удаляет превью исчезнувших из каталога профилей только после успешного обновления каталога с GitHub. Скачанные CFG и резервные копии сохраняются.

**Как предложить свой конфиг.** Пришлите автору лаунчера в личку очищенный CFG, имя для карточки, короткое описание и ссылку на HUD, если он из Workshop. Укажите, можно ли опубликовать бинды и чувствительность. Удалите пароли, личные сообщения и данные серверов. Можно [подготовить PR](tools/config-center/README.md) самостоятельно. Для всех профилей используются одинаковые сцены.

**Download** сохраняет CFG без смены профиля. Нажмите **Use profile**, отметьте нужные категории и подтвердите выбор для **Play** и подключения к серверу. Недоступные категории выделены серым. **Edit selection** открывает выбор повторно. **Cancel** или Esc отменяет изменения. Чтобы вернуться к личным настройкам, выберите **My config** рядом с **Play**. Для смены профиля закройте игру.

Лаунчер готовит отдельную папку профиля при каждом запуске. Изменения в игре не переносятся в личный конфиг. В **My backups** доступны ручное сохранение и восстановление, а также последние десять автоматических копий. Перед восстановлением лаунчер сохраняет текущие файлы.

---

<p align="center">
  <a href="https://github.com/diwoq/Quake-Live-Arena">Quake Live Arena</a> · <a href="https://github.com/diwoq/Quake-Live-Arena/blob/main/docs/Documentation.ru.md">Документация</a> · <a href="https://github.com/diwoq/QLA-Launcher/releases">Все релизы</a> · <a href="https://github.com/diwoq/QLA-Launcher/issues">Сообщить об ошибке</a><br>
  <a href="docs/Development.md">Разработка</a> · <a href="CHANGELOG.md">История изменений</a> · <a href="COPYING.txt">GPL-2.0</a>
</p>

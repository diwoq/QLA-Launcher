# Добавление конфига

Игрок может прислать CFG в личку или открыть PR с подготовленным профилем. Попросите имя карточки, описание на английском, ссылку на нестандартный HUD и согласие на публикацию настроек, включая мышь и бинды. Перед передачей файла нужно убрать пароли, личные сообщения и адреса серверов. Сырые CFG храните вне репозитория или под `build/`. Не запускайте файлы игроков через `exec`.

## Подготовка

Выполняйте команды из корня QLA-Launcher. Нужны Python 3.10+, Pillow, собранный `launcher-tests` и QLA Vulkan с командой `configPreview` и игровыми ресурсами. Для Windows скрипт по умолчанию использует `build/launcher/Release/launcher-tests.exe` и соседний `../Quake-Live-Arena/build/config-preview-test/qla-vulkan.exe`.

```powershell
python -m pip install Pillow
cmake -S code/launcher -B build/launcher -DQLA_PUBLIC_KEY="$((Get-Content game-public.hex -Raw).Trim())"
cmake --build build/launcher --config Release --target launcher-tests
```

Для другого пути к тестовой утилите укажите `--validator PATH` перед подкомандой. Для другого клиента добавьте `--engine PATH` после аргументов `draft`. Используйте свою проверенную сборку клиента и фильтра.

## Съёмка

```powershell
python tools/config-center/gallery.py draft example build/inbox/example.cfg
```

Можно передать несколько CFG подряд, например `qlaconfig.cfg` и `qlarepconfig.cfg`. Если игрок не публикует бинды или мышь, удалите их из рабочей копии до съёмки. ID содержит до 32 строчных латинских букв, цифр, дефисов и подчёркиваний.

Скрипт передаёт исходник фильтру лаунчера. QLA получает только разрешённые параметры и бинды в отдельной временной папке. Проверьте число пропущенных строк и содержимое `build/config-drafts/example/player.cfg`. Убедитесь, что сохранились нужные параметры, особенно HUD и прицел. Неподдерживаемые команды, включая произвольные скрипты, пропускаются. Для Trix 2 No Bars нужен локальный Workshop 543326437. Путь к библиотеке можно указать через `--steamapps PATH`.

Две эталонные демки лежат в `demos/`, отметки для пяти кадров в `five.cfg`. Скрипт проверяет позицию демки и серверное время, сохраняет JPEG 1920×1080 и скрывает счётчик FPS на время съёмки. Просмотрите все пять кадров. Обложка — `03_lightning.jpg`. Для повторной съёмки переименуйте старую папку черновика.

## Добавление и PR

```powershell
python tools/config-center/gallery.py add example --name "Example's" --description "Green enemies and a red dot."
python tools/config-center/gallery.py check
```

`add` добавляет шесть файлов в `config-center/example/` и запись с хешами кадров в `config-center/index.json`. Существующие профили защищены от перезаписи. Проверьте изменения и включите в PR только эту папку и индекс. Скрипт не выполняет commit или push. После слияния в `main` профиль появится через **Configs → Refresh**. Новая версия лаунчера нужна при расширении списка поддерживаемых настроек.

Для локальной проверки до публикации команда ниже копирует JPEG в кеш. Она не добавляет новые записи в каталог работающего лаунчера.

```powershell
python tools/config-center/gallery.py seed "C:\Program Files (x86)\Steam\steamapps\common\Quake Live"
```

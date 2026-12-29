<p align="center">
  <img src="assets/banner.webp" alt="AnixHB — смотри аниме прямо на Nintendo Switch" width="100%">
</p>

<p align="center">
  <a href="https://github.com/SodaArmoCode/AnixHB/stargazers"><img src="https://img.shields.io/github/stars/SodaArmoCode/AnixHB?style=flat-square&label=stars&color=e05d44" alt="stars"></a>
  <a href="https://github.com/SodaArmoCode/AnixHB/blob/main/LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-blue?style=flat-square" alt="license"></a>
  <a href="https://github.com/SodaArmoCode/AnixHB/releases"><img src="https://img.shields.io/github/v/release/SodaArmoCode/AnixHB?style=flat-square&label=version&color=orange" alt="version"></a>
</p>

> [!WARNING]
> Проект находится в стадии бета-тестирования: возможны ошибки и нестабильная работа отдельных функций. Если вы нашли проблему вы можете указать ее в [Issues](https://github.com/SodaArmoCode/AnixHB/issues)

<p align="center">
  <a href="https://github.com/SodaArmoCode/AnixHB/releases/download/v1.0.1/anime-player.nro"><img src="https://img.shields.io/badge/%D0%A1%D0%BA%D0%B0%D1%87%D0%B0%D1%82%D1%8C-anime--player.nro%20v1.0.1-2ea043?style=for-the-badge&logo=nintendoswitch&logoColor=white" alt="Скачать anime-player.nro v1.0.1"></a>
  <a href="https://sodaarmocode.github.io/AnixHB/"><img src="https://img.shields.io/badge/%D0%A1%D0%B0%D0%B9%D1%82-AnixHB-f27935?style=for-the-badge&logo=githubpages&logoColor=white" alt="Сайт AnixHB"></a>
</p>

<h1 align="center">AnixHB — Аниме плеер для Nintendo Switch</h1>

AnixHB (техническое имя `anime-player`) — homebrew-приложение для Nintendo Switch
(Atmosphère + Homebrew Menu). Оно даёт доступ к каталогу аниме через
Anixart-совместимый API, поиск, карточку тайтла, профиль и просмотр серий
через встроенный плеер на **mpv + FFmpeg**.

- Автор: Sodacode
- Версия: 1.0.1
- Лицензия: GPL-3.0 (полный текст — в файле `LICENSE`)
- Интерфейс: [borealis](https://github.com/natinusala/borealis) (изменённая
  локальная копия в `vendor/borealis`)

## Возможности

- **Каталог** с фильтрами: сортировка, статус, тип, год.
- **Поиск** по названию через системную клавиатуру Switch.
- **Страница тайтла**: описание, жанры, рейтинг, связанные релизы.
- **Профиль Anixart**: вход, списки «Смотрю», «В планах», «Просмотрено»,
  «Отложено», «Брошено», отметка просмотра и история.
  Для списков «Смотрю», «В планах» и других нужен аккаунт Anixart —
  его можно создать в официальном приложении Anixart установить его можно на [anixart-app.com](https://anixart-app.com/).
- **Выбор серии**: озвучка → источник → серия.
- **Плеер** на mpv: HLS и MP4, кэш, перемотка, пауза, скорость, громкость,
  OSD с прогрессом и буфером.
- **Пропуск опенинга и эндинга** по тайм-кодам AniSkip v2.
  Режимы для опенинга и эндинга: `off`, `manual`, `auto`.
  В ручном режиме показывается подсказка «A — пропустить опенинг/эндинг».
  MAL ID определяется по названию через Jikan; результаты кэшируются.
- Поддержка портативного режима (1280×720) и док-режима (1920×1080).

## Установка на Switch

1. Установите Atmosphère и Homebrew Menu.
2. Скопируйте на SD-карту:

   ```
   sdmc:/switch/anime-player/anime-player.nro
   sdmc:/switch/anime-player/icon.png
   ```

3. Запустите через Homebrew Menu. Для полной памяти удерживайте **R** при
   запуске игры.

## Управление

| Кнопка | Списки | Плеер |
|--------|--------|-------|
| A | Выбрать / играть | Пауза; в сегменте опенинга/эндинга — пропустить |
| B | Назад | Выход из плеера |
| X | Обновить | Скорость (1×, 1.25×, 1.5×, 2×) |
| Y | — | Закрепить OSD |
| + | — | Выйти из плеера (с подтверждением) |
| L / R | — | −60 / +60 с |
| D-pad | Навигация | ◀▶ ±10 с, ▲▼ громкость ±5% |
| Тач | Тап по карточке | — |

На экране ошибки плеера: A — повторить, B — выход.

## Файлы на SD-карте

Папка: `sdmc:/switch/anime-player/`.

| Файл | Содержимое |
|---|---|
| `anime-player.nro` | приложение |
| `anime-player.log` | текстовый лог (перезаписывается при запуске) |
| `session.txt` | id профиля, логин и токен Anixart |
| `settings.json` | `language`, `startup_tab`, `skip_op_mode`, `skip_ed_mode` |
| `skip_cache.txt` | кэш тайм-кодов AniSkip (TTL 30 дней) |
| `mal_cache.txt` | кэш соответствия «название|год|MAL ID» |

Режимы пропуска (`skip_op_mode`, `skip_ed_mode`) принимают значения
`off`, `manual`, `auto`. По умолчанию — `manual`. Неверное значение
заменяется на `manual`.

## Сборка

Требуется Docker Desktop (backend WSL2) с образом `devkitpro/devkita64`.
Все зависимости для сборки лежат в `vendor/`.

```bash
./build.sh                # полная сборка (первый раз — долго: строятся FFmpeg + mpv)
./build.sh --app-only     # пересборка только приложения
./build.sh --clean        # удалить каталог сборки
```

Результат: `cmake-build-switch/anime-player.nro`.

Подробное описание архитектуры и принципа работы — в `DESCRIPTION.md`.

## Данные и конфиденциальность

- Данные каталога берутся со стороннего неофициального API
  (`https://api-s.anixsekai.com`).
- Тайм-коды опенингов и эндингов берутся с AniSkip v2
  (`https://api.aniskip.com`), MAL ID — через Jikan (`https://api.jikan.moe`).
- Токен профиля хранится только на SD-карте в `session.txt`.
- HTTPS-соединения идут без проверки сертификатов: на Switch нет хранилища
  корневых сертификатов.

## Ограничения

- Приложение зависит от структуры стороннего API и парсеров хостингов
  (Kodik, OK, Rutube, Sibnet, VK, AniLibria). При их изменении код нужно
  обновлять.
- Видео декодируется программно (`hwdec=no`), тяжёлые потоки могут
  подтормаживать.
- Автоматических тестов нет; проверка идёт вручную на консоли.

## Лицензия и сторонний код

Проект распространяется под лицензией **GNU General Public License v3.0**
(см. `LICENSE`).

Проект вырос из наработок `anixhblegacy`; каталог зависимостей `vendor/`
взят из открытого шаблона `ytb-player`. Лицензии этих компонентов сохранены.

Сторонние компоненты в `vendor/` сохраняют свои лицензии:

- **borealis** — Apache License 2.0 (`vendor/borealis/LICENSE`)
- **quickjs** — MIT (`vendor/quickjs/LICENSE`)
- **lunasvg / plutovg** — MIT (`vendor/lunasvg/LICENSE`)
- **SDL** — zlib (`vendor/borealis/library/lib/extern/SDL/LICENSE.txt`)
- Также используется mpv (GPL/LGPL) и FFmpeg, собираемые скриптами из
  `vendor/switch-portlibs`.

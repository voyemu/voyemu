# Voyemu

[English](README.md) | Русский | [История изменений](CHANGELOG.ru.md)

Voyemu запускает штатную мультимедиа Voyah на Android. В профилях с поддержкой приборки она работает на QNX. Прошивка в Voyemu не входит. Для подготовки машины нужны оригиналы с автомобиля или из архива обновления (OTA).

Voyemu эмулирует нажатия кнопок руля и ввод параметров автомобиля. Через Voyemu API скрипты получают снимки экрана и дерево элементов интерфейса, передают ввод и читают сообщения CAN.

Профиль прошивки описывает оригиналы и их адаптацию; подготовленная машина содержит гостевые образы, ресурсы и записываемые диски.

Voyemu работает на macOS 15+ с Apple Silicon, на Windows x64 и на Linux x64 с glibc 2.34+, пакетом сертификатов CA и OpenSSL 3. Статус каждого профиля указан в таблице ниже.

[Установка](#установка) · [Быстрый старт](#быстрый-старт) · [Документация](#документация)

## Профили

| Профиль | Прошивка | Страна | Android | Мультимедиа | Приборка |
| --- | --- | --- | --- | --- | --- |
| `free-09-chinese-20221230-nxp-rc45` | Free NXP RC45 | Китай | 9 | поддержана | нет |
| `free-09-chinese-20260106-6.0.3` | Free 6.0.3 | Китай | 9 | поддержана | поддержана |
| `free-11-chinese-20250710-6.11.1` | Free 6.11.1 | Китай | 11 | поддержана | поддержана |
| `free-11-chinese-20260731-7.3.1` | Free 7.3.1 | Китай | 11 | поддержана | поддержана |
| `free-11-russian-20250510-rc7.1` | Free Sport+ RC7.1 | Россия | 11 | экспериментальная | пока не готовится |
| `free-11-russian-20251113-rc13.1` | Free Sport+ RC13.1 | Россия | 11 | экспериментальная | пока не готовится |
| `free-11-russian-20260318-rc1` | Free Sport+ RC1 | Россия | 11 | экспериментальная | пока не готовится |
| `passion-11-russian-20260403-2.1.4.80` | Passion 2.1.4.80 | Россия | 11 | поддержана | экспериментальная |

Команда `./voyemu list` показывает профили установки. На [странице профиля](https://github.com/voyemu/voyemu/blob/main/docs/profiles/index.ru.md) указаны нужные оригиналы и архитектура гостя Android. Она должна совпадать с архитектурой процессора хоста.

## Установка

[Voyemu 1.0.0-beta7](https://github.com/voyemu/voyemu/releases/tag/v1.0.0-beta7) — предварительный релиз с архивами для macOS arm64 и Linux x64 (`.tar.xz`), а также Windows x64 (`.zip`).

Сверить SHA-256 архива с `SHA256SUMS` того же релиза. Распаковать весь архив в доступный для записи каталог и перейти в папку с лаунчером и `profiles/`. В PowerShell вместо `./voyemu` использовать `.\voyemu.exe`.

Другой способ на macOS и Linux — [Homebrew](https://github.com/voyemu/voyemu/blob/main/docs/dev/release.ru.md#homebrew): `brew install voyemu/tap/voyemu`, затем `cd "$(brew --prefix)/var/voyemu"`.

## Быстрый старт

Сначала проверить `./voyemu --version` и `./voyemu help`. Пример ниже подходит для версий, где `build` принимает `--source`. В beta7 порядок другой: см. [быстрый старт для beta7](https://github.com/voyemu/voyemu/blob/v1.0.0-beta7/README.ru.md#быстрый-старт).

Для примера нужен архив `update.zip` китайской прошивки Free 6.11.1. Заменить `path/to/update.zip` путём к этому файлу. На хосте x64 нужны аппаратное ускорение виртуализации и доступ к графическому процессору.

`deps` загружает и устанавливает инструменты. `build` импортирует прошивку, подготавливает новую машину и проверяет запуск гостей. Только после успешной подготовки открыть окно командой `start`.

```sh
./voyemu deps free-11-chinese-20250710-6.11.1
./voyemu build free-11-chinese-20250710-6.11.1 machines/free-demo --source="path/to/update.zip"
./voyemu start machines/free-demo
```

Для повторного запуска остановленной машины нужна только последняя команда. `start` принимает путь к каталогу с `runtime.json`, а не идентификатор профиля. `./voyemu status machines/free-demo` показывает состояние сеанса, `./voyemu stop machines/free-demo` останавливает его.

## Документация

- [Запуск и сеансы](https://github.com/voyemu/voyemu/blob/main/docs/how/launch.ru.md): команды жизненного цикла, подсистемы, параметры запуска и кадры QNX по gRPC.
- [Подготовка](https://github.com/voyemu/voyemu/blob/main/docs/how/preparation.ru.md): `deps`, `build --source` и `export`, а также способ импорта каждого [профиля](https://github.com/voyemu/voyemu/blob/main/docs/profiles/index.ru.md).
- [Профили и машины](https://github.com/voyemu/voyemu/blob/main/docs/how/profiles-machines.ru.md) и [корни `.local`](https://github.com/voyemu/voyemu/blob/main/docs/how/local-roots.ru.md): где что хранится, постоянные данные гостей и копирование машины.
- [Voyemu API](https://github.com/voyemu/voyemu/blob/main/docs/how/api.ru.md): запросы, владение, квитанции и справочник всех операций.
- [Сборка](https://github.com/voyemu/voyemu/blob/main/docs/dev/build.ru.md), [тесты](https://github.com/voyemu/voyemu/blob/main/docs/dev/tests.ru.md) и [CI](https://github.com/voyemu/voyemu/blob/main/docs/dev/ci.ru.md): сборка и проверка Voyemu из исходников.
- [Вся документация](https://github.com/voyemu/voyemu/blob/main/docs/index.ru.md).

Код Voyemu распространяется по [MIT](LICENSE). Сторонние код и инструменты сохраняют собственные лицензии; см. [уведомления о сторонних лицензиях](https://github.com/voyemu/voyemu/blob/main/src/licenses/README.md).

Штатные файлы прошивки и производные образы автомобиля исключены из публичных исходников. Рецепты с `guard` и проверяемые бинарные смещения описывают адаптацию; штатная графика извлекается в подготовленную машину. Лицензия проекта не даёт права распространять материалы OEM. Voyemu не связан с производителем автомобиля.

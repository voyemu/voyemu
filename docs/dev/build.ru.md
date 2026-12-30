# Сборка

Voyemu собирается CMake и Ninja из `src/app/`, всегда в Release и всегда закреплённым компилятором Zig. Одно дерево исходников собирается для macOS, Windows и Linux; причины — в записях [набор инструментов Zig](../why/zig-toolchain.ru.md), [только Ninja](../why/ninja-only.ru.md) и [только Release](../why/release-only.ru.md). Хост написан на C++20, а код гостя QNX — на C11; выбор объясняет запись [C++ для хоста](../why/cpp.ru.md). Исходники разложены так: `src/app/` — хост на C++, `src/prepare/` — подготовка на Java и её тесты, `src/guest/` — гостевой код Android и QNX, `src/dev/` — инструменты разработчика (среди них диагностика QNX в `src/dev/qnx/`), `src/licenses/` — уведомления сторонних лицензий.

## Инструменты

Версии Zig 0.15.2, CMake 3.31.10, Ninja 1.13.1 и JDK 25.0.5+8 закреплены в `src/app/toolchain.json` по хостам сборки: `developerTools.macosBuild`, `developerTools.windowsBuild` и `developerTools.linuxBuild`. Обёртки из `src/dev/toolchains/` запускают закреплённый Zig вместо системного компилятора. По умолчанию проверки компилятора в CMake, Ninja и вложенный тест зависимостей HTTP используют один кеш `<build>/zig-cache/` в каждом дереве сборки. Чтобы сменить каталог, задать абсолютный путь в `ZIG_GLOBAL_CACHE_DIR` перед настройкой, сборкой и тестами. По умолчанию `ZIG_LOCAL_CACHE_DIR` указывает туда же.

Из корня проекта запустить `cmake -P src/dev/toolchains/install.cmake` с CMake 3.19 или новее. Скрипт проверяет SHA-256 скачанных архивов и устанавливает инструменты в `.local/toolchains/`. По умолчанию он также устанавливает инструменты для [проверок](checks.ru.md), а на Linux — KornShell для [тестов](tests.ru.md) и 7-Zip для [упаковки ZIP](ci.ru.md#упаковка-архивов-zip). Для работы с APK отдельно запустить `cmake -DTOOLS=profile -P src/dev/toolchains/install.cmake` (apktool, smali и baksmali).

Перед настройкой добавить в начало `PATH` каталог `.local/toolchains/ninja-1.13.1` и каталог CMake: на macOS — `.local/toolchains/cmake-3.31.10/CMake.app/Contents/bin`, на Linux и Windows — `.local/toolchains/cmake-3.31.10/bin`.

На macOS сборке нужен ещё SDK из Command Line Tools, которые устанавливает `xcode-select --install`; Xcode не требуется. Файл набора инструментов macOS берёт SDK из `xcrun --sdk macosx --show-sdk-path`, а `-DVOYEMU_MACOS_SDK=<path>` выбирает другой `MacOSX.sdk`. По умолчанию подготовка машин работает в среде Java, которую устанавливает `deps`.

## Настройка и сборка

Из корня проекта выполнить одну команду настройки для нужного хоста. Чтобы использовать закреплённые инструменты в другом рабочем дереве Git, указать в `CMAKE_TOOLCHAIN_FILE` соответствующий файл из дерева с инструментами, а в `VOYEMU_JDK` — его домашний каталог JDK. Для каждого дерева выбрать отдельный каталог сборки. Для отдельного запуска тестов подготовки, хуков Git и скриптов упаковки экспортировать в `VOYEMU_WORK_DIR` канонический абсолютный путь к существующему частному каталогу. Они используют его `tmp/`, даже когда `TMPDIR` не задана. CTest сам экспортирует выбранный каталог. Без него скрипты Bash создают уникальные каталоги в `TMPDIR` или системном временном каталоге, а самостоятельные проверки подготовки используют `.local/work/tmp` рабочего дерева.

macOS (arm64):

```sh
cmake -S src/app -B .local/work/example/build -G Ninja -DCMAKE_TOOLCHAIN_FILE="$PWD/src/dev/toolchains/zig-macos-arm64.cmake" -DBUILD_TESTING=ON
```

Linux (x86-64):

```sh
cmake -S src/app -B .local/work/example/build -G Ninja -DCMAKE_TOOLCHAIN_FILE="$PWD/src/dev/toolchains/zig-linux-x64.cmake" -DBUILD_TESTING=ON
```

Windows (x64, PowerShell):

```powershell
cmake -S src/app -B .local/work/example/build -G Ninja "-DCMAKE_TOOLCHAIN_FILE=$PWD/src/dev/toolchains/zig-windows-x64.cmake" -DBUILD_TESTING=ON
```

Затем собрать проект и запустить [тесты хоста](tests.ru.md):

```sh
cmake --build .local/work/example/build
ctest --test-dir .local/work/example/build --label-exclude 'oem|deps' --output-on-failure --no-tests=error --parallel 1
```

`-DBUILD_TESTING=OFF` отключает сборку тестов. Каждая настройка передаёт `-G Ninja` и файл набора инструментов Zig. Другой генератор CMake отклоняет, поэтому дереву, настроенному другим генератором, нужен новый каталог сборки. Тип сборки всегда Release. Для каждой параллельной сборки укажите отдельный каталог `-B`, в том числе в разных рабочих деревьях Git. По умолчанию в нём остаются лаунчер и временные файлы тестов (`tmp/`). Чтобы разместить временные файлы рядом с деревом сборки, передайте `-B "$WORK/build" -DVOYEMU_WORK_DIR="$WORK"`, где `WORK` — абсолютный путь к отдельному каталогу. Чтобы поместить лаунчер в корень проекта, передайте `-DVOYEMU_EXECUTABLE_OUTPUT_DIRECTORY="$PWD"` только одной сборке.

| Файл набора инструментов | Цель |
| --- | --- |
| `zig-macos-arm64.cmake` | macOS на Apple Silicon с SDK из Command Line Tools |
| `zig-windows-x64.cmake` | Windows x64 с MinGW-w64, на Windows или кросс-сборкой на Linux |
| `zig-linux-x64.cmake` | Linux x86-64 с базой glibc 2.34 |

База glibc 2.34 — самая старая glibc среди поддержанных дистрибутивов Linux: в RHEL 9 версия 2.34, в Ubuntu 22.04 — 2.35, в Debian 12 — 2.36. Каждый из них поставляет пакет сертификатов CA, которому доверяют загрузки лаунчера по HTTPS, и OpenSSL 3, который лаунчер загружает при запуске для подписи APK; см. [deps](../how/preparation.ru.md#deps). Закреплённые curl, nghttp2 и Mbed TLS лаунчер на всех хостах связывает статически.

Файлы набора инструментов отключают отладочную информацию и файлы PDB. Диагностика идёт по [логам](../how/logs.ru.md), а не в отладчике.

### Кеш компилятора

`install.cmake` ставит и ccache 4.14.4, закреплённый в тех же разделах `developerTools`. Настроить сборку с `-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache`, на macOS ещё с `-DCMAKE_OBJC_COMPILER_LAUNCHER=ccache -DCMAKE_OBJCXX_COMPILER_LAUNCHER=ccache`, добавить каталог ccache в `PATH` и задать `CCACHE_CONFIGPATH` равным `config/config-ccache.conf`. Этот файл сообщает ccache, что обёртки Zig запускают clang, и велит хешировать содержимое обёртки, где назван каталог закреплённого Zig, а не время её изменения. ccache строит ключ объектного файла из компилятора, его аргументов и исходника после препроцессора, поэтому повторно использует объект только для тех же входов. `CCACHE_DIR` выбирает один кеш для нескольких деревьев сборки. `CCACHE_BASEDIR` не задавать: он делает пути исходников у компилятора относительными, и тесты, которые находят дерево исходников через `__FILE__`, завершаются ошибкой; поэтому checkout по другому пути компилирует свои записи. Эти настройки использует [CI](ci.ru.md#кеши-инструментов).

## Оптимизация

Release компилирует каждую цель с `-Os`, включая закреплённые сторонние исходники; флаги задаёт `src/app/CMakeLists.txt`. Каждая функция и каждый объект данных получают свою секцию (`-ffunction-sections -fdata-sections`), поэтому компоновщики отбрасывают всё, на что нет ссылок: ld.lld — по `--gc-sections`, который Zig передаёт всегда, lld-link — по своему умолчанию `/OPT:REF`, компоновщик Mach-O из Zig — по отдельным символам. lld-link по умолчанию ещё и сливает одинаковые функции (`/OPT:ICF`). На Linux и macOS исходники на C — это только закреплённые SDL3, curl, nghttp2, Mbed TLS, miniz и zstd — компилируются без таблиц раскрутки (`-fno-asynchronous-unwind-tables -fno-unwind-tables`): через них не должно проходить ни одно исключение, поэтому каждый их обратный вызов в код на C++ объявлен `noexcept` или перехватывает свои исключения.

C++ и Objective-C++ компилируются без RTTI (`-fno-rtti`), включая закреплённые сторонние исходники: ни один исходник не использует `dynamic_cast` и `typeid`, а вид исключения различает перехвативший его блок `catch`, потому что выбрасываемые и перехватываемые типы сохраняют сведения о типе и без RTTI.

Исходники, которые обрабатывают каждый пиксель или байт кадра, компилируются с `-O2`. `voyemu_frame_path_sources` перечисляет преобразование кадров QNX, графический обработчик, поток кадров Android, декодер PNG окна, загрузочную анимацию и стартовые ролики; за ними следуют исходники SDL3 с stb_image, поверхностями, форматами пикселей и блиттерами. Каждый исходник с покадрового пути окна входит в этот список. Сборка, настроенная с `-DBUILD_TESTING=OFF`, — так релиз собирает лаунчер — компилируется и компонуется с полной оптимизацией при компоновке (`-flto=full`) на Linux и Windows; сборки с тестами и macOS компонуются без неё, см. [Release с оптимизацией размера](../why/size-optimized-release.ru.md).

Встроенные в лаунчер данные — каталог профилей, файлы проекта из `src/app/project_files.cmake` и изображения окна — хранятся как потоки deflate без заголовка, которые пишет `src/app/embedded_deflate.cmake` средствами CMake; лаунчер распаковывает каждый из них через miniz при первом обращении.

## Параметры

| Параметр | По умолчанию | Действие |
| --- | --- | --- |
| `BUILD_TESTING` | `ON` | Собирает тесты и регистрирует их в CTest |
| `VOYEMU_BUILD_CLUSTER` | `ON` | Собирает окно на SDL3 |
| `VOYEMU_BUILD_GRAPHICS` | `ON` | Собирает графический обработчик QNX с ANGLE |
| `VOYEMU_EXECUTABLE_OUTPUT_DIRECTORY` | См. выше | Куда записывается лаунчер |
| `VOYEMU_JDK` | Закреплённый JDK хоста | Каталог JDK для тестов и проверок Java |

## Исходники зависимостей

Сторонние исходники скачиваются при настройке в кеш сборки и никогда не попадают в дерево исходников. Dear ImGui, nlohmann/json, miniz, lzokay и zstd закреплены в `src/app/dependencies.lock.json`, SDL3 — в `src/app/platform/component.json`. На Linux тот же файл закрепляет в `window_linux` исходники X11, Wayland, xkbcommon и libdecor: с их заголовками компилируются драйверы X11 и Wayland в SDL3. Там же закреплён expat для `wayland-scanner`, который настройка собирает из исходников Wayland. Сами библиотеки SDL3 загружает из системы при открытии окна, поэтому сборка ничего не берёт с хоста сборки. CMake сверяет каждый файл с пином до сборки; см. [пины](pins.ru.md).

Сборка Voyemu не компилирует ядра гостей. Ядра разработки — ресурсы релизов, собранные в CI; `build` и `export` скачивают их по пинам на любом хосте, см. [рабочий процесс kernels](ci.ru.md#рабочий-процесс-kernels).

Движок QNX, помощники e2fsprogs, гостевые двоичные файлы QNX и нативные компоненты Android — тоже ресурсы релизов, собранные в CI. `deps` скачивает движок по пину `qnxEngines` и никогда его не собирает; подготовка скачивает помощников по пинам `e2fsprogs.helpers`, гостевые двоичные файлы — по пинам `qnxGuestModules`, а нативные компоненты — по пинам `androidNativeComponents` из `src/app/toolchain.json`. См. [рабочий процесс qnx-host](ci.ru.md#рабочий-процесс-qnx-host), [рабочий процесс e2fs-helpers](ci.ru.md#рабочий-процесс-e2fs-helpers), [рабочий процесс qnx-guest](ci.ru.md#рабочий-процесс-qnx-guest) и [рабочий процесс android-native](ci.ru.md#рабочий-процесс-android-native).

## Сборка для Windows на Linux

`zig-windows-x64.cmake` собирает `voyemu.exe` на Linux теми же командами с инструментами `developerTools.linuxBuild`, например в `.local/work/windows`. CI запускает выбранные тесты этой сборки на Linux под Wine, а также тесты в отдельном задании на Windows; Wine не заменяет нативную приёмку Windows, см. [CI](ci.ru.md).

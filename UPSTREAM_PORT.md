# Порт upstream The Powder Toy v100.1.400 на PS Vita — план

Выбранный пользователем путь: **собирать сам upstream C++/SDL**,
источник — стабильный тег **v100.1.400** (не master). Текущий скелет
(`main.c/sim.c/render.c`, упрощённый автомат на 6 материалов) — только
временная проверка цепочки сборки VPK (этап 1, `BUILD_WINDOWS.md`),
не финальная игра. Сборка — в WSL2 (см. `BUILD_WSL2.md`).

Факты ниже получены из клона тега `v100.1.400` (meson.build, meson_options.txt, src/).

## Что upstream требует на сборке

- Meson `>=0.64.0`, C++20, `cpp_rtti=false`, `b_ndebug=true`.
- Обязательные зависимости (non-emscripten ветка meson.build):
  `sdl2`, `libpng16`, `bzip2`, `jsoncpp`, `fftw3f`, `threads`.
- Опционально: `libcurl` (опция `http`, по умолчанию **включена**),
  Lua (`lua=auto` → lua5.2/luajit).
- Опция `static`: `none` (по умолчанию) / `system` / `prebuilt`.
  Prebuilt `tpt-libs` есть только под x86/aarch64 desktop и android —
  варианта под Vita **нет**, meson на нём упадёт. Значит: `-Dstatic=none`,
  все либы берём из vdpm-портов VitaSDK.
- Рендер upstream — **SDL_Renderer + streaming texture** ARGB8888
  (`src/PowderToySDL.cpp`), не прямой OpenGL. SDL2-порт VitaSDK это умеет
  (через vitaGL/PVR), производительность — не знаю, мерить на железе.
- Потоки: `std::thread` detach (`src/tasks/Task.cpp`) — поддержка
  `std::thread` в libstdc++ VitaSDK не знаю, проверяется пробной компиляцией.

## Платформенные места, которые придётся править

1. **Cross-file Meson** (нового, в upstream есть только mingw/android/mac):
   `binaries: cpp/c = arm-vita-eabi-g++/-gcc`, `strip = arm-vita-eabi-strip`,
   pkg-config из VitaSDK; `[host_machine] system='vita'`, `cpu_family='arm'`,
   `cpu='armv7-a'`, `endian='little'`. В meson.build неизвестная система
   веткой else «притворяется linux/gnu» — это надо осознанно принять или
   добавить ветку `vita`.
2. **pkg-config пути**: после `vdpm install sdl2 ...` проверить
   `arm-vita-eabi/lib/pkgconfig` и `.../share/pkgconfig`
   (`PKG_CONFIG_PATH`), имена `.pc` могут отличаться от desktop
   (`libpng16.pc` vs `libpng.pc`, `fftw3f` — есть ли порт вообще: не знаю).
3. **Пути данных**: upstream делает `chdir` в data dir (`src/PowderToy.cpp`),
   на Vita данные лежат в `app0:` (VPK), сейвы/префы — `ux0:data/...`.
   Опции `shared_data_folder`, `can_install` на первом заходе выключить.
   Что возвращают `SDL_GetBasePath/SDL_GetPrefPath` в SDL2-Vita — не знаю,
   проверять по SDL2-порту на месте.
4. **Ввод**: upstream ждёт мышь/клавиатуру. На Vita: передний тач —
   SDL touch/mouse, стики/D-Pad — выбор инструмента и эмуляция мыши,
   L/R — масштаб кисти и т.п. Раскладку уточнять после первого запуска.
5. **Препроцессор**: веток `__vita__` в upstream нет. Места с
   `_WIN32/__linux__/ANDROID/__EMSCRIPTEN__` (платформенный код в
   `src/PowderToySDL*`, `src/Misc.*`) — аудит grep'ом перед сборкой.

## Порядок работ

- **U1. Зависимости**: `vdpm install sdl2 libpng bzip2 jsoncpp zlib` (+ fftw —
  если найдётся пакет; если нет — отдельный вопрос, чем заменить/отключить).
- **U2. Configure**: meson setup с cross-file +
  `-Dstatic=none -Dhttp=false -Dlua=none -Dignore_updates=true -Dcan_install=no
  -Dshared_data_folder=false`
  (http выключен: нет онлайн-сейвов/браузера, это осознанный первый этап;
  Lua выключен: нет скриптов/модов, включается следующим этапом пакетом lua).
- **U3. Компиляция**: чинить ошибки по одной, начиная с платформенного слоя.
  Цель — ELF; упаковка в VPK теми же `vita-elf-create`/`vita-make-fself`/
  `vita-pack-vpk`, что и у скелета (TITLEID PWDR00001, icon0.png),
  ресурсы из `resources/` — в VPK как `app0:`-данные.
- **U4. Первый запуск**: окно SDL, рендер, реакция на ввод. Дальше —
  раскладка управления под тач+D-Pad, пути сейвов, производительность.
- **U5. Lua и сеть** — отдельными этапами и только если U2–U4 завелись.

## Чего не знаю (проверяется только на машине с SDK)

- Точные имена vdpm-пакетов под `libpng16/jsoncpp/fftw3f/bzip2` и их `.pc`.
- Поддерживает ли SDL2-Vita `SDL_CreateRenderer` со streaming texture
  без тормозов и с какой частотой.
- `std::thread`, `std::filesystem` и прочие C++20 места в newlib VitaSDK.
- Заведётся ли upstream'овский `chdir`/преф-путь без правок вообще.

Ни один из этих пунктов не выдумывается в коде заранее — каждый
закрывается пробной сборкой и логом (`build_log.txt`).

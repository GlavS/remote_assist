# Remote Assist

Лёгкая система удалённой поддержки на C++20: `ra_agent` подключается к `ra_relay` по TLS 1.2+ на порту `7443`, получает одноразовый код доступа `XXX-XXX-XXX` прямо в ответном `HandshakeMessage` и показывает его крупным шрифтом в отдельном окне, а оператор подключается через `ra_viewer`.

## Архитектура

```text
ra_agent (Windows / Linux mock) ──TLS:7443──► ra_relay RelayServer ◄──TLS:7443── ra_viewer (SDL2)
                                                     │
                                             SessionRegistry (TTL 180s)
```

- **`core` (`ra::core`)** — интерфейсы `IScreenCapturer` и `IInputInjector`, объединение грязных регионов и сдвигов (`DirtyRegionAccumulator`, `ShadowFramebuffer`, `MoveRect`), сжатие `BGRA` через `libjpeg-turbo` (`CompressionCodec::Jpeg`, `TJSAMP_420`, качество по умолчанию `60`) с автоматическим откатом на LZ4 (`CompressionCodec::Lz4`) и `None`.
- **`proto` (`ra::proto`)** — бинарный протокол с 8-байтным big-endian заголовком (`kFrameMagic = 0x5241`, версия `1`, лимит payload `16 MiB`, включая `MessageType::FrameMove = 7` с лимитом `kMaxMoveRects = 64`) и потоковым декодером `tryDecodeFrame`.
- **`relay` (`ra::relay_lib`, `ra_relay`)** — асинхронный релей на Boost.Asio (`strand`), одноразовые токены `XXX-XXX-XXX`, выдача кода по пустому `HandshakeMessage` от `Agent`, `RateLimiter` по IP и страховочный лимит исходящей очереди `maxPendingWriteFrames = 256U` (пересылает сырые фреймы без перекодирования).
- **`agent` (`ra::agent_config`, `ra_agent`)** — парсер аргументов запуска, окно показа кода доступа (`WS_EX_TOPMOST`), интервал опроса захвата `16 ms`, прикладное окно backpressure `W = 6` неподтверждённых кадров (`PingMessage` / `PongMessage`), на Windows — DXGI Desktop Duplication (`GetFrameMoveRects` + `CopySubresourceRegion` по `dirtyRect`) и WinAPI `SendInput` (US OEM-клавиши, numpad и кириллица через `KEYEVENTF_UNICODE`), на Linux — динамический mock (`640x360`).
- **`viewer` (`ra::viewer_viewport`, `ra_viewer`)** — клиент оператора на SDL2 с режимами `Fit` и `1:1`, упорядоченной очередью входящих событий (`FrameMove` и `FrameUpdate` без отбрасывания инкрементальных патчей), парой render-target текстур (`canvas` + `scratch`) для сдвига областей, пересчётом координат мыши и распаковкой `CompressionCodec::Jpeg` и `CompressionCodec::Lz4`.

## Зависимости на Ubuntu / Debian

```bash
sudo apt update && sudo apt install -y \
  cmake g++ pkg-config \
  libboost-dev liblz4-dev libturbojpeg0-dev libssl-dev libsdl2-dev
```

Для сборки только `ra_relay` на VPS без `libsdl2-dev` пакет `libsdl2-dev` можно пропустить (`-DRA_BUILD_VIEWER=OFF`). Для кросс-сборки Windows-агента (`MinGW-w64`) скрипт `scripts/prepare_mingw_sysroot.sh` собирает `libturbojpeg.a` статически (`-DENABLE_STATIC=ON -DENABLE_SHARED=OFF`), поэтому состав DLL в `build-win64/dist/` не меняется.

## Сборка и тесты на Linux

```bash
cmake -S . -B build-release -DCMAKE_BUILD_TYPE=Release -DRA_ENABLE_TLS=ON -DBUILD_TESTING=ON
cmake --build build-release -j
ctest --test-dir build-release --output-on-failure
```

Сборка только `ra_relay` на VPS без `libsdl2-dev`:

```bash
cmake -S . -B build-relay -DCMAKE_BUILD_TYPE=Release -DRA_ENABLE_TLS=ON -DRA_BUILD_VIEWER=OFF -DBUILD_TESTING=OFF
cmake --build build-relay --target ra_relay -j
```

## Локальный запуск (без TLS)

1. Запустите релей:

```bash
./build-release/relay/ra_relay --bind 127.0.0.1 --port 7443 --insecure-plain
```

2. Запустите агент без `--token` — он получит и выведет одноразовый код:

```bash
./build-release/agent/ra_agent --host 127.0.0.1 --port 7443 --insecure-plain
```

3. Подключите `ra_viewer` с полученным кодом:

```bash
./build-release/viewer/ra_viewer --host 127.0.0.1 --port 7443 --insecure-plain --token 123-456-789
```

Для TLS передайте `--tls-cert` и `--tls-key` в `ra_relay`, а в `ra_agent` и `ra_viewer` — `--tls-ca ca.pem` вместо `--insecure-plain` (на Windows `ca.pem` рядом с `ra_agent.exe` подхватывается автоматически).

## Управление в `ra_viewer`

- **`Ctrl+Alt+1`** — переключение режима масштабирования `Fit` / `1:1` (текущий режим отображается в заголовке окна).
- **`Alt+Shift+Стрелки`** — прокрутка удалённого экрана в режиме `1:1` (заменяет `Ctrl+Alt+Стрелки`, который перехватывается в GNOME/Ubuntu, и не мешает `Ctrl+Shift+Стрелки` в Windows).
- **Edge panning** — плавная прокрутка при уводе курсора в полосу `28 px` у края окна в режиме `1:1`.

## Бенчмарк графического bandwidth и замер трафика на VPS

Сборка и сравнение `Lz4` против `Jpeg` (`1920x1080`, сценарии `calm_desktop` и `two_corners`; бинарник не входит в быстрый `ctest`):

```bash
cmake --build build-release --target ra_bandwidth_bench -j
./build-release/relay/ra_bandwidth_bench --host 127.0.0.1 --port 0 --codec lz4 --frames 30
./build-release/relay/ra_bandwidth_bench --host 127.0.0.1 --port 0 --codec jpeg --quality 60 --frames 30
```

Прогон против внешнего `ra_relay` в локальной сети (TLS):

```bash
./build-release/relay/ra_bandwidth_bench \
  --host 192.168.0.158 --port 7443 \
  --tls-ca lan-tls/relay-cert.pem \
  --codec jpeg --quality 60 --frames 30
```

Замер дельты `RX / TX` (в байтах) на сетевом интерфейсе VPS за 10 секунд и просмотр активных TCP-сессий на порту `7443`:

```bash
IFACE=$(ip route show default | awk '{print $5; exit}')
awk -v dev="$IFACE:" '$1 == dev {print $2, $10}' /proc/net/dev
sleep 10
awk -v dev="$IFACE:" '$1 == dev {print $2, $10}' /proc/net/dev

sudo ss -tin sport = :7443
```

# Remote Assist

Лёгкая система удалённой поддержки на C++20: `ra_agent` подключается к `ra_relay` по TLS 1.2+ на порту `7443`, получает одноразовый код доступа `XXX-XXX-XXX` прямо в ответном `HandshakeMessage` и показывает его крупным шрифтом в отдельном окне, а оператор подключается через `ra_viewer`.

## Архитектура

```text
ra_agent (Windows / Linux mock) ──TLS:7443──► ra_relay RelayServer ◄──TLS:7443── ra_viewer (SDL2)
                                                     │
                                             SessionRegistry (TTL 180s)
```

- **`core` (`ra::core`)** — интерфейсы `IScreenCapturer` и `IInputInjector`, объединение грязных регионов (`DirtyRegionAccumulator`, `ShadowFramebuffer`) и сжатие `BGRA` через LZ4 с автоматическим откатом на `None`.
- **`proto` (`ra::proto`)** — бинарный протокол с 8-байтным big-endian заголовком (`kFrameMagic = 0x5241`, версия `1`, лимит payload `16 MiB`) и потоковым декодером `tryDecodeFrame`.
- **`relay` (`ra::relay_lib`, `ra_relay`)** — асинхронный релей на Boost.Asio (`strand`), одноразовые токены `XXX-XXX-XXX`, выдача кода по пустому `HandshakeMessage` от `Agent` и `RateLimiter` по IP.
- **`agent` (`ra::agent_config`, `ra_agent`)** — парсер аргументов запуска, окно показа кода доступа (`WS_EX_TOPMOST`), на Windows — DXGI Desktop Duplication и WinAPI `SendInput`, на Linux — динамический mock (`640x360`).
- **`viewer` (`ra::viewer_viewport`, `ra_viewer`)** — клиент оператора на SDL2 с режимами `Fit` и `1:1` (`Ctrl+Alt+1`), пересчётом координат мыши и распаковкой `CompressionCodec::Lz4`.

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

# Remote Assist

Лёгкая система удалённой поддержки на C++20: одноразовый код доступа выдаётся по HTTPS, браузер запускает агент по схеме `remotehelper://start?token=...`, а `ra_relay` связывает хост-агент и клиент оператора по TLS 1.2+.

## Архитектура

```text
Браузер пользователя ──HTTPS──► Nginx (443) ──HTTP──► ra_relay TokenHttpServer (127.0.0.1:8080)
         │                                                       │
  remotehelper://start?token=XXX-XXX-XXX                         ▼
         │                                               SessionRegistry (TTL 180s)
         ▼                                                       ▲
   ra_agent (Windows / Linux mock) ──TLS:7443──► ra_relay RelayServer ◄──TLS:7443── ra_viewer (SDL2)
```

- **`core` (`ra::core`)** — интерфейсы `IScreenCapturer` и `IInputInjector`, объединение грязных регионов (`DirtyRegionAccumulator`, `ShadowFramebuffer`) и сжатие `BGRA` через LZ4 с автоматическим откатом на `None`.
- **`proto` (`ra::proto`)** — бинарный протокол с 8-байтным big-endian заголовком (`kFrameMagic = 0x5241`, версия `1`, лимит payload `16 MiB`) и потоковым декодером `tryDecodeFrame`.
- **`relay` (`ra::relay_lib`, `ra_relay`)** — асинхронный релей на Boost.Asio (`strand`), одноразовые токены `XXX-XXX-XXX`, `RateLimiter` по IP и HTTP-эндпоинты `POST /api/token` и `GET /`.
- **`agent` (`ra::agent_config`, `ra_agent`)** — парсер CLI и URI `remotehelper://start?...`, на Windows — DXGI Desktop Duplication и WinAPI `SendInput`, на Linux — динамический mock (`640x360`).
- **`viewer` (`ra::viewer_viewport`, `ra_viewer`)** — клиент оператора на SDL2 с сохранением пропорций (letterbox), пересчётом координат мыши и распаковкой `CompressionCodec::Lz4`.

## Зависимости на Ubuntu

```bash
sudo apt update
sudo apt install -y \
  cmake g++ pkg-config \
  libboost-dev liblz4-dev libsdl2-dev libssl-dev
```

## Сборка и тесты на Linux

Release-сборка:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DRA_ENABLE_TLS=ON -DBUILD_TESTING=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Сборка с санитайзерами:

```bash
cmake -S . -B build-asan -DRA_ENABLE_ASAN=ON -DRA_ENABLE_TLS=ON -DBUILD_TESTING=ON
cmake --build build-asan -j
ctest --test-dir build-asan --output-on-failure

cmake -S . -B build-tsan -DRA_ENABLE_TSAN=ON -DRA_ENABLE_TLS=ON -DBUILD_TESTING=ON
cmake --build build-tsan -j
ctest --test-dir build-tsan --output-on-failure
```

## Локальный запуск (без TLS)

1. Запустите релей в первом терминале:

```bash
./build/relay/ra_relay \
  --bind 127.0.0.1 --port 7443 \
  --http-bind 127.0.0.1 --http-port 8080 \
  --insecure-plain
```

2. Получите одноразовый код:

```bash
curl -sS -X POST http://127.0.0.1:8080/api/token
# {"token":"123-456-789"}
```

3. Запустите агент и клиент оператора с полученным кодом:

```bash
./build/agent/ra_agent --host 127.0.0.1 --port 7443 --insecure-plain --token 123-456-789
./build/viewer/ra_viewer --host 127.0.0.1 --port 7443 --insecure-plain --token 123-456-789
```

Для локальной проверки с TLS передайте `--tls-cert` и `--tls-key` в `ra_relay`, а в `ra_agent` и `ra_viewer` — `--tls-ca ca.pem` вместо `--insecure-plain`.

## Кросс-компиляция агента под Windows (MinGW-w64)

При наличии установленных в `/usr/x86_64-w64-mingw32` заголовков и библиотек Boost, LZ4 и OpenSSL:

```bash
cmake -S . -B build-win64 \
  -DCMAKE_TOOLCHAIN_FILE=cmake/toolchains/mingw-w64-x86_64.cmake \
  -DCMAKE_BUILD_TYPE=Release \
  -DRA_ENABLE_TLS=ON \
  -DBUILD_TESTING=OFF
cmake --build build-win64 --target ra_agent -j
```

Установщик собирается в Windows через Inno Setup по скрипту `packaging/windows/remote_assist.iss` (кладёт `ra_agent.exe` и DLL из `build-win64\dist\` в `{autopf}\RemoteAssist` и регистрирует `HKCR\remotehelper`). Обычный пользовательский процесс не может вводить события поверх окон UAC (`Secure Desktop`) — для этого нужна отдельная служба Windows под `SYSTEM`.

## Развёртывание `ra_relay` на VPS

1. Создайте системного пользователя и каталоги:

```bash
sudo useradd --system --no-create-home --shell /usr/sbin/nologin remoteassist
sudo mkdir -p /opt/remote-assist/bin
sudo cp build/relay/ra_relay /opt/remote-assist/bin/ra_relay
sudo chmod 755 /opt/remote-assist/bin/ra_relay
```

2. Выпустите TLS-сертификат для домена (например, через Certbot) и проверьте, что пользователь `remoteassist` имеет право чтения на `fullchain.pem` и `privkey.pem`.
3. Подставьте свой домен в `deploy/ra-relay.service` и `deploy/nginx-remote-assist.conf`, установите их и включите сервисы:

```bash
sudo cp deploy/ra-relay.service /etc/systemd/system/ra-relay.service
sudo systemctl daemon-reload
sudo systemctl enable --now ra-relay

sudo cp deploy/nginx-remote-assist.conf /etc/nginx/sites-available/remote-assist
sudo ln -sf /etc/nginx/sites-available/remote-assist /etc/nginx/sites-enabled/remote-assist
sudo nginx -t && sudo systemctl reload nginx
```

4. Откройте в фаерволе только `443/tcp` (HTTPS для выдачи токенов) и `7443/tcp` (TLS-релей). Порт `8080/tcp` остаётся привязанным к `127.0.0.1`.

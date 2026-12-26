# Чеклист развёртывания Remote Assist 0.1.1

Целевой VPS: `194.32.230.200`, порт релея: `7443/tcp` (TLS 1.2+).

## 1. Выпуск самоподписанного сертификата с SAN

Выполняется один раз (на рабочей машине или на VPS). Поле `subjectAltName` обязательно: `boost::asio::ssl::host_name_verification` сверяет IP именно с ним.

```bash
mkdir -p tls && openssl req -x509 -newkey rsa:2048 -nodes -days 3650 \
  -keyout tls/relay-key.pem \
  -out tls/relay-cert.pem \
  -subj "/CN=194.32.230.200" \
  -addext "subjectAltName = IP:194.32.230.200"
```

## 2. Деплой `ra_relay` на Debian VPS (`7443/tcp`)

1. Установить зависимости сборки (без `libsdl2-dev`):

```bash
sudo apt update && sudo apt install -y \
  cmake g++ pkg-config \
  libboost-dev liblz4-dev libssl-dev
```

2. Собрать только `ra_relay` с `-DRA_BUILD_VIEWER=OFF`:

```bash
cmake -S . -B build-relay \
  -DCMAKE_BUILD_TYPE=Release \
  -DRA_ENABLE_TLS=ON \
  -DRA_BUILD_VIEWER=OFF \
  -DBUILD_TESTING=OFF
cmake --build build-relay --target ra_relay -j
```

3. Создать системного пользователя и разложить бинарник и пару TLS-ключей:

```bash
sudo useradd --system --no-create-home --shell /usr/sbin/nologin remoteassist
sudo mkdir -p /opt/remote-assist/bin /opt/remote-assist/tls
sudo cp build-relay/relay/ra_relay /opt/remote-assist/bin/ra_relay
sudo chmod 755 /opt/remote-assist/bin/ra_relay
sudo cp tls/relay-cert.pem tls/relay-key.pem /opt/remote-assist/tls/
sudo chown -R root:remoteassist /opt/remote-assist/tls
sudo chmod 640 /opt/remote-assist/tls/relay-key.pem
sudo chmod 644 /opt/remote-assist/tls/relay-cert.pem
```

4. Установить unit-файл и запустить сервис:

```bash
sudo cp deploy/ra-relay.service /etc/systemd/system/ra-relay.service
sudo systemctl daemon-reload
sudo systemctl enable --now ra-relay
sudo systemctl status ra-relay --no-pager
```

5. Открыть в фаерволе порт `7443/tcp` (порты `80`, `443` и `8080` для релея не нужны):

```bash
sudo ufw allow 7443/tcp
sudo ufw status
```

## 3. Сборка `RemoteAssistSetup.exe` под Windows

1. Подготовить каталог `build-win64\dist\` рядом с `build-win64\agent\ra_agent.exe` и положить туда:
   - `libcrypto-3-x64.dll`
   - `libssl-3-x64.dll`
   - `libgcc_s_seh-1.dll`
   - `libstdc++-6.dll`
   - `libwinpthread-1.dll`
   - публичный сертификат `tls/relay-cert.pem`, переименованный в `ca.pem` (`ra_agent.exe` подхватывает его автоматически рядом с исполняемым файлом)

2. Собрать установщик через Inno Setup с параметрами VPS:

```powershell
ISCC.exe /DRelayHost=194.32.230.200 /DRelayPort=7443 packaging\windows\remote_assist.iss
```

## 4. Запуск и проверка подключения

1. На Windows запустить установленный ярлык **Remote Assist** (параметры `--host 194.32.230.200 --port 7443`). Агент сам запросит одноразовый код у `ra_relay` и покажет его в окне поверх остальных окон (`XXX-XXX-XXX`).
2. На машине оператора подключиться через `ra_viewer`:

```bash
./build-release/viewer/ra_viewer \
  --host 194.32.230.200 \
  --port 7443 \
  --tls-ca tls/relay-cert.pem \
  --token XXX-XXX-XXX
```

3. Управление отображением во `viewer`:
   - `Ctrl+Alt+1` — переключение режима `Fit` / `1:1` (отображается в заголовке окна).
   - Увод курсора в полосу `28 px` у края окна или `Ctrl+Alt+Стрелки` — прокрутка в режиме `1:1`.

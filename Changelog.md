## Remote Assist 0.1.4

- Добавлен прикладной backpressure со скользящим окном `W = 6` неподтверждённых кадров в `AgentClient` (`PingMessage` / `PongMessage` с префиксом `nonce = 0x524141434B000000ULL`), эхо `ping->nonce` в `ra_viewer` и подъём страховочного лимита `maxPendingWriteFrames` на `ra_relay` с `64U` до `256U`.
- Вынесен платформонезависимый маппинг клавиатуры `ra/agent/key_mapping.hpp`: добавлена полная поддержка OEM-пунктуации US-раскладки, клавиш numpad (`SDLK_KP_0`..`9`, `.`, `/`, `*`, `-`, `+`, `Enter`) и ввод кириллицы через WinAPI `KEYEVENTF_UNICODE` (при не зажатых `Ctrl`/`Alt`).
- Добавлены юнит-тесты маппинга клавиш и окна подтверждений `FrameAckWindow` в `ra_agent_launch_tests`; убрано экранирование `\$` в командах замера трафика в `README.md`; версия поднята до `0.1.4`.

## Remote Assist 0.1.3

- Добавлена сквозная поддержка `MoveRect` (`DXGI_OUTDUPL_MOVE_RECT` -> `MessageType::FrameMove = 7`, `kMaxMoveRects = 64`) для копирования сдвинутых областей без повторной пересылки пикселей при скроллинге и перетаскивании окон (`ra_relay` прозрачно пропускает кадр без пересборки).
- В `ShadowFramebuffer` добавлено применение `moveRects` с промежуточным буфером при перекрытии `src` и `dst` строго до наложения `dirtyRect`; в `AgentClient` сдвиги накапливаются в порядке поступления с откатом на полный кадр при превышении `kMaxMoveRects`.
- В `DxgiScreenCapturer` добавлено чтение `GetFrameMoveRects` до `GetFrameDirtyRects` (с обработкой `DXGI_ERROR_MORE_DATA`) и удалён лишний полноэкранный `CopyResource` перед `CopySubresourceRegion`.
- В `ra_viewer` входящие `FrameMoveMessage` и `FrameUpdateMessage` объединены в единую упорядоченную очередь, а удалённый экран переведён на пару `SDL_TEXTUREACCESS_TARGET` текстур (`canvas` + `scratch`).
- Добавлены тесты `FrameMoveMessage` в `ra_proto_tests` и перекрывающихся `MoveRect` в `ra_core_tests`; синхронизирован `README.md`.
- Замер на боевом VPS (`194.32.230.200:7443`, окно 10 s при активной динамике/скроллинге): `RX = 16 238 831 B` (`15.49 MiB`, `12.99 Mbit/s`), `TX = 10 276 214 B` (`9.8 MiB`, `8.22 Mbit/s`), `rtt = 30.7–32.8 ms`.


## Remote Assist 0.1.2

- Добавлен кодек `CompressionCodec::Jpeg` (`libjpeg-turbo` / TurboJPEG API, `TJPF_BGRX`, `TJSAMP_420`, `kDefaultJpegQuality = 60`) с проверкой ожидаемого размера и заголовка JPEG; `ra_agent` автоматически выбирает меньший буфер между `Jpeg` и `Lz4` с откатом на `None`.
- В `scripts/prepare_mingw_sysroot.sh` добавлена статическая сборка `libturbojpeg.a` (`-DENABLE_STATIC=ON -DENABLE_SHARED=OFF`) без изменения состава DLL для Windows.
- Интервал опроса захвата в `ra_agent` снижен с `80 ms` до `16 ms`; в `DxgiScreenCapturer` полноэкранный `CopyResource` заменён на `CopySubresourceRegion` по `dirtyRect`; убран дублирующийся вызов `load_verify_file`.
- В `ra_viewer` добавлена распаковка `CompressionCodec::Jpeg`, устранена потеря инкрементальных `dirtyRect` в `SharedFrameQueue` (артефакты анимаций окон), а прокрутка в режиме `1:1` перенесена с `Ctrl+Alt+Стрелки` на `Alt+Shift+Стрелки`.
- Добавлен воспроизводимый бенчмарк `ra_bandwidth_bench` (`--codec lz4|jpeg`, сценарии `calm_desktop` и `two_corners`, вне быстрого `ctest`), обновлены `README.md`, `ra_core_tests` и `ra_proto_tests`.
- Замер на боевом VPS (`1920x1080` / `1920x900+`): рост с `1–3 fps` (`ratio = 1.8x–4.1x`, `avgWriteMs = 340–1315 ms`) до `17–26 fps` на динамике и `25–61 fps` на обычных обновлениях (`ratio = 22x–114x`, `avgWriteMs = 0.09–16.4 ms`).

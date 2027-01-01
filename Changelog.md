## Remote Assist 0.1.2

- Добавлен кодек `CompressionCodec::Jpeg` (`libjpeg-turbo` / TurboJPEG API, `TJPF_BGRX`, `TJSAMP_420`, `kDefaultJpegQuality = 60`) с проверкой ожидаемого размера и заголовка JPEG; `ra_agent` автоматически выбирает меньший буфер между `Jpeg` и `Lz4` с откатом на `None`.
- В `scripts/prepare_mingw_sysroot.sh` добавлена статическая сборка `libturbojpeg.a` (`-DENABLE_STATIC=ON -DENABLE_SHARED=OFF`) без изменения состава DLL для Windows.
- Интервал опроса захвата в `ra_agent` снижен с `80 ms` до `16 ms`; в `DxgiScreenCapturer` полноэкранный `CopyResource` заменён на `CopySubresourceRegion` по `dirtyRect`; убран дублирующийся вызов `load_verify_file`.
- В `ra_viewer` добавлена распаковка `CompressionCodec::Jpeg`, устранена потеря инкрементальных `dirtyRect` в `SharedFrameQueue` (артефакты анимаций окон), а прокрутка в режиме `1:1` перенесена с `Ctrl+Alt+Стрелки` на `Alt+Shift+Стрелки`.
- Добавлен воспроизводимый бенчмарк `ra_bandwidth_bench` (`--codec lz4|jpeg`, сценарии `calm_desktop` и `two_corners`, вне быстрого `ctest`), обновлены `README.md`, `ra_core_tests` и `ra_proto_tests`.
- Замер на боевом VPS (`1920x1080` / `1920x900+`): рост с `1–3 fps` (`ratio = 1.8x–4.1x`, `avgWriteMs = 340–1315 ms`) до `17–26 fps` на динамике и `25–61 fps` на обычных обновлениях (`ratio = 22x–114x`, `avgWriteMs = 0.09–16.4 ms`).

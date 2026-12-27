# Архитектура Apology

Apology работает поверх совместимого XANTARES x64. Bluestacks.exe загружает Qt-плагин `generic/xanresolutions.dll` при запуске с `-plugin xanresolutions`. HD-Player.exe отвечает за отрисовку Android. ReShade подключается к графическому API отдельно, Capture и датчики запускаются из плагина отдельными процессами.

| Задача | Начните здесь |
| --- | --- |
| Загрузка плагина и интеграция с XANTARES | `src/plugin.cpp` (фабрика Qt), `src/plugin.json`, `src/panel.h` |
| Быстрое меню F6, фокус, навигация и бинды | `src/quickmenu.h`, `src/panel.h` |
| Apology Sounds (F6), звуковые наборы, XAudio2 и физические события | `src/sounds.h`, `src/sounds_audio.h`, `src/sounds_core.h`, `src/sounds_packs.h`, `soundpacks/`, [формат и проверки](SOUNDS.md) |
| Чувствительность, DPI и отклик ввода | `src/sensitivity.h`, `src/input_response.h`, `src/input_response_native.h`, `src/density.h` |
| Прицел, цвета и наложение | `src/crosshair.h`, `src/crosshair_runtime.h`, `src/crosshair_layer.h` |
| Фоны, темы и оформление Qt и ReShade | `src/appearance.h`, `src/gothic_style.h`, `src/blood_gothic_art.h`, `artwork/blood-gothic/`, `src/wallpaper.h`, `src/apology.qrc` |
| Спаммер и наборы Toolza | `src/quickphrases.h` и опциональные пользовательские данные из Desktop/so2_spammer/dist |
| Метрики, датчики, CPU Optimization | `src/performance.h`, `src/performance_metrics.h`, `src/performance_cpu_sensors.h`, `src/cpu_optimization*.h`, `src/hardware-monitor/Program.cs` |
| Запуск и остановка записи | `src/capture.h` → `capture/worker.c`, сигнал остановки через именованное событие |
| WGC, WASAPI, энкодер и ресайз | `capture/wcap/`, шейдеры в `wcap_shaders.hlsl`, сборка байт-кода в `capture/shader-build.c` |
| Окно, библиотека и пресеты ReShade | `reshade-6.9.1-apology/source/runtime_apology.cpp`, `runtime_gui.cpp`, `apology_library.hpp` |
| Ввод ReShade на Windows | `reshade-6.9.1-apology/source/windows/user32_input.cpp` |
| Vulkan swapchain и кэш вариантов | `reshade-6.9.1-apology/source/vulkan/vulkan_hooks_swapchain.cpp`, `runtime.cpp`, `runtime_manager.cpp` |
| Дымовые проверки | `tests/`, `reshade-6.9.1-apology/tools/test-apology.ps1` и для записи есть `benchmark-capture.ps1` |

Настройки Apology и фоны живут в `%LOCALAPPDATA%/XantaresSettingsLab` текущего пользователя. Настройки и пресеты ReShade находятся рядом с использующим их приложением или в пути, который задаёт установленный слой. Изменения внутренних интерфейсов XANTARES проверяйте на совместимой сборке.

## Apology Gothic UI

`ApologyAppearance` применяет палитру, `gothic::Style` и общий QSS к Qt-интерфейсу. QProxyStyle рисует кнопки, вкладки, индикаторы и горизонтальные ползунки поверх стандартной геометрии Qt. Для переключателя используется обычный QCheckBox со свойством `apologySwitch`. Свойство `apologyHeading` задаёт Georgia для заголовков секций. Основной текст использует Segoe UI. Клавиатурный фокус, мнемоники и навигацию обслуживают стандартные виджеты Qt.

Набор Blood Gothic собран из 53 предоставленных изображений и масок RGB. Qt и ReShade используют один встроенный атлас и общую геометрию растяжения с сохранением краёв. Атлас и отдельные QSS-растры можно заново собрать командой `python scripts/pack-blood-gothic.py <архив.zip>` с Pillow 12.1+. Для штатной сборки готовы файлы в `artwork/blood-gothic/`.

Маски окрашиваются палитрой Obsidian, Dragon Blood, Royal Gold, Amethyst или Custom. RGB использует текущую фазу в существующих областях переливания. Qt кэширует маски и масштабированный герб в `QPixmapCache`, а фоны в кэше по размеру, масштабу и DPI. ReShade загружает один атлас оформления при первом открытии собственного окна и освобождает его вместе с ресурсами GUI.

Переключатель «Декоративная анимация» в оформлении управляет короткими переходами при наведении и появлении рамок. Qt завершает переход при скрытии виджета, ReShade вычисляет прогресс во время отрисовки видимого меню из времени ImGui. RGB включается отдельно.

Выполняйте визуальную приёмку совместимого клиента по [инструкции для локального Codex](GOTHIC-UI-REVIEW.md).

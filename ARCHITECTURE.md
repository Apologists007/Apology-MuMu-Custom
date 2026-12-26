# Архитектура Apology

Apology работает поверх совместимого XANTARES x64. Bluestacks.exe загружает Qt-плагин `generic/xanresolutions.dll` при запуске с `-plugin xanresolutions`. HD-Player.exe отвечает за отрисовку Android. ReShade подключается к графическому API отдельно, Capture и датчики запускаются из плагина отдельными процессами.

| Задача | Начните здесь |
| --- | --- |
| Загрузка плагина и интеграция с XANTARES | `src/plugin.cpp` (фабрика Qt), `src/plugin.json`, `src/panel.h` |
| Быстрое меню F6, фокус, навигация и бинды | `src/quickmenu.h`, `src/panel.h` |
| Apology Sounds (F6), звуковые наборы, XAudio2 и физические события | `src/sounds.h`, `src/sounds_audio.h`, `src/sounds_core.h`, `src/sounds_packs.h`, `soundpacks/`, [формат и проверки](SOUNDS.md) |
| Чувствительность, DPI и отклик ввода | `src/sensitivity.h`, `src/input_response.h`, `src/input_response_native.h`, `src/density.h` |
| Прицел, цвета и наложение | `src/crosshair.h`, `src/crosshair_runtime.h`, `src/crosshair_layer.h` |
| Фоны, темы и оформление Qt | `src/appearance.h`, `src/wallpaper.h`, `src/dragon.h`, `backgrounds/`, `src/apology.qrc` |
| Спаммер и наборы Toolza | `src/quickphrases.h` и опциональные пользовательские данные из Desktop/so2_spammer/dist |
| Метрики, датчики, CPU Optimization | `src/performance.h`, `src/performance_metrics.h`, `src/performance_cpu_sensors.h`, `src/cpu_optimization*.h`, `src/hardware-monitor/Program.cs` |
| Запуск и остановка записи | `src/capture.h` → `capture/worker.c`, сигнал остановки через именованное событие |
| WGC, WASAPI, энкодер и ресайз | `capture/wcap/`, шейдеры в `wcap_shaders.hlsl`, сборка байт-кода в `capture/shader-build.c` |
| Окно, библиотека и пресеты ReShade | `reshade-6.9.1-apology/source/runtime_apology.cpp`, `runtime_gui.cpp`, `apology_library.hpp` |
| Ввод ReShade на Windows | `reshade-6.9.1-apology/source/windows/user32_input.cpp` |
| Vulkan swapchain и кэш вариантов | `reshade-6.9.1-apology/source/vulkan/vulkan_hooks_swapchain.cpp`, `runtime.cpp`, `runtime_manager.cpp` |
| Дымовые проверки | `tests/`, `reshade-6.9.1-apology/tools/test-apology.ps1` и для записи есть `benchmark-capture.ps1` |

Настройки Apology и фоны живут в `%LOCALAPPDATA%/XantaresSettingsLab` текущего пользователя. Настройки и пресеты ReShade находятся рядом с использующим их приложением или в пути, который задаёт установленный слой. Изменения внутренних интерфейсов XANTARES проверяйте на совместимой сборке.

# Архитектура Apology

Apology работает поверх совместимого XANTARES x64. Штатные ярлыки открывают `ApologyLauncher.exe`. После проверки подписи, размеров и SHA-256 лаунчер запускает `Bluestacks.exe -plugin apology`, который загружает Qt-плагин `generic/ApologyPlugin.dll`. HD-Player.exe отвечает за отрисовку Android. ReShade подключается к графическому API отдельно, Capture и датчики запускаются из плагина отдельными процессами.

| Задача | Начните здесь |
| --- | --- |
| Проверка подписанного выпуска и обновление | `release/launcher.cpp`, `release/files.json`, `release/`, [развёртывание](DEPLOYMENT.md#подписанный-выпуск) |
| Загрузка плагина и интеграция с XANTARES | `src/plugin.cpp` (фабрика Qt), `src/plugin.json`, `src/panel.h` |
| Быстрое меню F6, фокус, навигация и бинды | `src/quickmenu.h`, `src/panel.h` |
| Запуск Android Training из F6 | `src/quickmenu.h`, сигнал `XantaresHome::launchRequested(QString)` для `com.apology.training` |
| Лицензия Windows и окно активации | `src/license_ui.h`, `src/plugin.cpp`, `licensing/` |
| Общие настройки → Звуки, эквалайзер Android | `src/equalizer.h`, `src/plugin.cpp`, `tests/test-native-settings.ps1` |
| Подсказки F6 и CPU | `src/settings_help.h`, тексты параметров рядом с элементами управления |
| Apology Sounds (F6), звуковые наборы, XAudio2 и физические события | `src/sounds.h`, `src/sounds_audio.h`, `src/sounds_core.h`, `src/sounds_packs.h`, `soundpacks/`, [формат и проверки](SOUNDS.md) |
| Чувствительность, DPI и отклик ввода | `src/sensitivity.h`, `src/input_response.h`, `src/input_response_native.h`, `src/density.h` |
| Прицел, цвета и наложение | `src/crosshair.h`, `src/crosshair_runtime.h`, `src/crosshair_layer.h` |
| Фоны, темы и оформление Qt | `src/appearance.h`, `src/gothic_style.h`, `src/wallpaper.h`, `src/dragon.h`, `backgrounds/`, `src/apology.qrc` |
| Спаммер и наборы Toolza | `src/quickphrases.h` и опциональные пользовательские данные из Desktop/so2_spammer/dist |
| Метрики, датчики, CPU Optimization | `src/performance.h`, `src/performance_metrics.h`, `src/performance_cpu_sensors.h`, `src/cpu_optimization*.h`, `src/hardware-monitor/Program.cs` |
| Запуск и остановка записи | `src/capture.h` → `capture/worker.c`, сигнал остановки через именованное событие |
| WGC, WASAPI, энкодер и ресайз | `capture/wcap/`, шейдеры в `wcap_shaders.hlsl`, сборка байт-кода в `capture/shader-build.c` |
| Окно, библиотека и пресеты ReShade | `reshade-6.9.1-apology/source/runtime_apology.cpp`, `runtime_gui.cpp`, `apology_library.hpp` |
| Ввод ReShade на Windows | `reshade-6.9.1-apology/source/windows/user32_input.cpp` |
| Vulkan swapchain и кэш вариантов | `reshade-6.9.1-apology/source/vulkan/vulkan_hooks_swapchain.cpp`, `runtime.cpp`, `runtime_manager.cpp` |
| Дымовые проверки | `tests/`, `reshade-6.9.1-apology/tools/test-apology.ps1` и для записи есть `benchmark-capture.ps1` |

Настройки Apology и фоны живут в `%LOCALAPPDATA%/Apology` текущего пользователя. При отсутствии этой папки плагин и ReShade читают прежнюю папку профилей, если она есть. Настройки и пресеты ReShade находятся рядом с использующим их приложением или в пути, который задаёт установленный слой. Изменения внутренних интерфейсов XANTARES проверяйте на совместимой сборке.

## Apology Gothic UI

`ApologyAppearance` применяет палитру, `gothic::Style` и общий QSS к Qt-интерфейсу. QProxyStyle рисует скошенные кнопки и вкладки, ромбовидные индикаторы и горизонтальные ползунки поверх стандартной геометрии Qt. Для переключателя используется обычный QCheckBox со свойством `apologySwitch`. Свойство `apologyHeading` задаёт Georgia для заголовков секций. Основной текст использует Segoe UI. Клавиатурный фокус, мнемоники и навигацию обслуживают стандартные виджеты Qt.

Рамки и разделители из `gothic_style.h` используются также в отрисовке главного экрана, настроек и F6. Цвета металла и акцент берутся из Obsidian, Dragon Blood, Royal Gold, Amethyst или Custom. RGB использует текущую фазу в существующих областях переливания. Нулевая интенсивность свечения убирает ореол при наведении, сохраняя контрастную рамку для обратной связи. Фоны используют существующий кэш по размеру, масштабу и DPI. Масштабированный герб хранится в ограниченном `QPixmapCache`. Отрисовка геометрии зависит от событий Qt, а таймеры переливания останавливаются при скрытии соответствующих поверхностей.

Выполняйте визуальную приёмку совместимого клиента по [инструкции для локального Codex](GOTHIC-UI-REVIEW.md).

## Apology Performance

`performance.h` использует один worker для HUD и/или benchmark, `performance_metrics.h` отвечает за PDH/DXGI/NVML/renderer, `performance_cpu_sensors.h` — demand-driven helper LHM. `performance_benchmark.h` владеет временным PresentMon-сеансом, расчётом и JSON истории; независимое C++17 ядро в `performance_benchmark_core.h`, представление истории в `performance_history_ui.h`. История и настройки локальны. Формат отчёта, ограничения и запуск описаны в [PERFORMANCE.md](PERFORMANCE.md).

## Лицензирование Apology для Windows

При каждом запуске Windows-плагин выполняет обмен challenge/proof с сервером на рабочем потоке. SDK проверяет подпись, аудиторию, продукт, устройство, challenge, время и защиту от отката, сохраняет решение в DPAPI и передаёт его инициировавшему процессу. Для допуска требуется свежий подписанный `allow` с `win.core`. Проверка запуска игнорирует `refresh_after`, соблюдает `Retry-After` и бюджет приёма ответа 25 секунд. Сохранённая запись нужна для привязки устройства, защиты от отката и отображения последнего подписанного ответа.

До допуска доступны модальное окно, активация, повторная проверка и выход. Окно показывает срок лицензии, оставшееся время, условия автономной работы и время последнего подписанного ответа. Новый запуск всегда требует сеть. Допущенный сеанс продолжается при временной недоступности сети. Запросы идут при запуске и при явном действии пользователя. Подписанный отказ при принудительной проверке блокирует Windows-плагин. После восстановления прав свежий `allow` снова открывает доступ.

Capture выполняет собственный онлайн-обмен перед записью. В процессе HD-Player worker запускает проверку дополнений ReShade и FG. Базовый рендер продолжается во время проверки и при отказе. Каждый процесс проверяет `win.core` и нужное право продукта. Потоки рендера и ввода читают атомарную маску в памяти. Дополнения ReShade используют права, полученные на запуске процесса, до его выхода. Новый рендерер и новый Capture проверяют актуальные права самостоятельно.

Вкладка «Тренировки» доступна в F6 после допуска Windows и запускает установленный Android-пакет через домашний экран XANTARES. Право продукта Android и лицензирование самостоятельного APK относятся к Android-релизу.

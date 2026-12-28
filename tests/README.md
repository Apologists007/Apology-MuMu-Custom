# Проверки плагина

`run-target-smoke.ps1` компилирует выбранный тест с Qt и запускает в отдельном процессе. По умолчанию используется QPA offscreen. `crosshair-layer-smoke` использует QPA Windows и собственный неактивный рабочий стол для проверки HWND. Сначала выполните `./build.ps1`.

```powershell
.\tests\run-target-smoke.ps1 crosshair-replacement-smoke
```

Сценарии с рабочим клиентом Apology, игровым вводом или аппаратными датчиками требуют выделенной машины. Проверки, зависящие от версии нативного компонента, могут потребовать локальной фикстуры. Для `input-response-smoke` её путь задаёт `APOLOGY_TEST_RENDERER`.

Apology Sounds: `sounds-core-smoke` (переносимые состояния, RIFF, ограниченная очередь) и `sounds-smoke` (Qt, ресурсы из qrc, импорт, профиль и UI при отключённых звуках). Соберите плагин перед вторым тестом. [Ручная приёмка](../SOUNDS.md).

`gothic-ui-smoke` проверяет состояния тем и элементов, фокус и нажатия, вкладки F6 и доступность прокрутки при размерах 1280×1024, 1920×1080, 520×340 и 420×300. Android DPI использует пустую фикстуру вместо пути к ADB. Для экспорта PNG из отдельного Qt-процесса задайте `APOLOGY_GOTHIC_PREVIEW` с путём к существующему каталогу. `wallpaper-smoke` принимает `APOLOGY_REAL_BACKGROUND_ROOT` с путём к `backgrounds` и проверяет соответствующие 4K-изображения обеих пропорций. [Приёмка в клиенте](../GOTHIC-UI-REVIEW.md).

Performance: `performance-benchmark-core-smoke` (portable C++17), `performance-benchmark-smoke` (Qt CSV-фикстура, история), `performance-overlay-smoke` (Qt и действительные метрики). Детали и переменные обязательности аппаратных датчиков в [PERFORMANCE.md](../PERFORMANCE.md).


`rebrand-smoke` проверяет оформление до получения прав, поздний текст уведомлений, меню, ошибки, экран загрузки и сохранность путей, ссылок и строк авторства. Проверка переноса переключателя FPS выполняется в `performance-overlay-smoke` с предоставленным допуском Performance и после его снятия.

`license-ui-smoke` проверяет заголовок и иконку Apology в главном окне и диалоге, скрытый ввод ключа и модальность. По умолчанию нужен Windows-профиль без сохранённой staging-лицензии. Бинарник принимает путь к плагину и ожидаемый сценарий `unlicensed`, `activate` (ключ через stdin), `restore`, `forced-check`, `expired`, `revoked`, `offline` или `server-error`. [Проверки SDK](../licensing/README.md)

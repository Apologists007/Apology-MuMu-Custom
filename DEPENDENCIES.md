# Зависимости

## Разработка

| Компонент | Версия | Назначение и установка |
| --- | --- | --- |
| PowerShell | 7.x | Скрипты сборки и тестов. Установите PowerShell 7 отдельно от Windows PowerShell. |
| Visual Studio 2022 Build Tools | MSVC v143 14.44.35207 | C++17 для плагина/ReShade, C11 и атомики для Capture. Выберите Desktop development with C++ и x64/x86 tools. |
| Windows SDK | 10.0.22621.0 x64 | Win32, WGC, D3DCompiler, DXGI, Media Foundation, WASAPI и rc.exe. |
| Qt Base | 6.8.3 MSVC2022 x64 | Qt Core, Gui, Widgets, moc/rcc и QPA. Установите полный Qt Base через Qt Installer. |
| CMake / Ninja | 3.23+ / 1.13.2 проверен | Для ReShade. Проверен CMake 4.5.1. |
| Git | Git for Windows | Работа с репозиторием, ветками и worktree. |

Подробности установки [MSVC](https://visualstudio.microsoft.com/downloads/), [Windows SDK](https://developer.microsoft.com/windows/downloads/windows-sdk/), [Qt](https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/qt6_683/qt6_683/qt.qt6.683.win64_msvc2022_64/), [CMake](https://cmake.org/download/) и [Ninja](https://github.com/ninja-build/ninja/releases).

Direct3D12On7 1.1.0 используется при сборке ReShade. Скрипт сохраняет заголовок и лицензию в локальном каталоге зависимостей. [Официальный пакет Microsoft](https://www.nuget.org/packages/Microsoft.Direct3D.D3D12On7/1.1.0)

## Запуск

- Совместимый **XANTARES x64** с Qt 6.8.3, VC++ Runtime x64 и XANTARES Qt ABI. Фактическая проверка исходной поставки относится к установленным Bluestacks.exe и HD-Player.exe. Публичной матрицы версий пока нет.
- Поддержка Windows Graphics Capture, WASAPI и Media Foundation для записи. На Windows N может потребоваться Media Feature Pack. Для Vulkan или OpenGL нужен соответствующий драйвер GPU. Пользовательские шейдеры, игровые данные и INI устанавливаются владельцем отдельно.
- ReShade 6.9.1 и wcap представлены в исходниках. Снимки зависимостей, ревизии и лицензии см. в [VENDORED.md](reshade-6.9.1-apology/VENDORED.md) и [лицензии wcap](capture/wcap/LICENSE).

## Необязательно

- **.NET SDK 10.0.100** для сборки датчиков и **.NET Runtime 10 x64** для их запуска. `LibreHardwareMonitorLib 0.9.6` восстанавливается из NuGet при сборке. Доступ к аппаратным датчикам зависит от модели устройства и прав. [.NET 10](https://dotnet.microsoft.com/download/dotnet/10.0), [NuGet](https://www.nuget.org/packages/LibreHardwareMonitorLib/0.9.6)
- FFmpeg для проверки и сравнения записей. Python с pip нужен при регенерации GLAD и для вспомогательных скриптов. Штатная сборка с сохранённым GLAD их не требует.
- Toolza, наборы фраз и их состояние. Apology компилирует собственную интеграцию. Внешняя программа использует отдельный локальный дистрибутив. Версия и условия лицензии внешнего проекта не зафиксированы.

- PresentMon 2.x x64 **Console CLI** — необязательный источник покадровых данных для F6 Performance (не служба и не обязательная зависимость). См. [PERFORMANCE.md](PERFORMANCE.md) для пути, проверки ETW и поведения при отсутствии. Для fallback GPU обязательно обновить LibreHardwareMonitor helper одновременно с плагином; доступные датчики зависят от драйвера/PawnIO и прав.

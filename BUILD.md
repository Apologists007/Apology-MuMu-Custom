# Сборка Windows x64

Сборка выполняется из корня клона, например `C:\Apology-Dev`. Нужны PowerShell 7, MSVC с Windows SDK, Qt для плагина, CMake и Ninja для ReShade. См. [DEPENDENCIES.md](DEPENDENCIES.md).

Откройте **x64 Developer PowerShell for VS 2022**. Если VS настроен на другой SDK, загрузите окружение для Windows SDK 10.0.22621.0. Укажите корень установленного комплекта Qt:

```powershell
$env:APOLOGY_QT_ROOT = 'C:\Qt\6.8.3\msvc2022_64'
.\build.ps1                          # ApologyPlugin.dll и парный ApologyCapture.exe
.\capture\build-capture.ps1 -WorkerOnly  # автономная сборка Capture для проверки
.\reshade-6.9.1-apology\build-apology.ps1 -FrameGeneration # ReShade64.dll с FG V3
.\build.ps1 -HardwareMonitor         # также build\hardware-monitor\
```

`capture/build-capture.ps1` без `-WorkerOnly` собирает обе части и копирует плагин в `build/capture`. Наличие XANTARES или установленного ReShade для сборки не требуется. `-FrameGeneration` собирает Ghostframe через Cargo для Windows x64 MSVC. Эти команды автоматически собирают Windows-библиотеку лицензирования и встраивают публичную конфигурацию staging. Плагин использует `/MD`, Capture и ReShade используют `/MT`. Visual Studio solution ReShade предназначен для автономной сборки базового ReShade. Direct3D-ресурсы компилируются локально из HLSL через D3DCompiler 47. SPIR-V и GLAD C/H лежат в исходниках. При первой сборке ReShade скачивает заголовок Direct3D12On7 из официального пакета NuGet и сверяет SHA-256. Для сборки через Visual Studio сначала выполните ./scripts/Restore-D3D12On7.ps1. Для работы над GLAD его регенерация включается опцией CMake `APOLOGY_REGENERATE_GLAD` и требует Python, pip и доступа к upstream.

Если MSVC и SDK установлены раздельно, можно указать четыре переменные вместо окружения Visual Studio. Они действуют только в текущей сессии PowerShell.

| Переменная | Каталог |
| --- | --- |
| APOLOGY_MSVC_ROOT | Корень набора v143, содержащий include, lib и bin/Hostx64/x64 |
| APOLOGY_SDK_INCLUDE | Windows Kits/10/Include/10.0.22621.0 |
| APOLOGY_SDK_LIB | Windows Kits/10/Lib/10.0.22621.0 |
| APOLOGY_SDK_BIN | Windows Kits/10/bin/10.0.22621.0/x64 с rc.exe |

Убедитесь, что `cmake.exe`, `ninja.exe` и, для датчиков, `dotnet.exe` доступны в PATH. Запускайте сборки разных веток из разных worktree. Скрипты создают результаты внутри соответствующей рабочей копии.

Устанавливайте Plugin и Capture из одного прогона `build.ps1`. Плагин сверяет
SHA-256 парного EXE перед запуском записи. Отдельная пересборка Capture
может дать другой хеш и потребовать пересборки этой пары.

## Release и эксперимент xollvm

Штатная сборка использует MSVC с оптимизацией и удалением неиспользуемых
секций. Плагин экспортирует две точки входа Qt, Capture сохраняет
`NvOptimusEnablement`, а ReShade сохраняет экспортный ABI из
`res/exports.def` и обязательные интерфейсы слоя и дополнений.
Компоновщик создаёт полные нативные PDB отдельно и записывает в PE только
имя PDB. Release-сборка ApologySensors записывает нормализованный путь
к отдельному Portable PDB. Сохраните символы и контрольные суммы
соответствующего выпуска в закрытом каталоге вне пакета.

| Компонент | Символы |
| --- | --- |
| Launcher | `build/launcher/ApologyLauncher.pdb` |
| Plugin | `build/ApologyPlugin.pdb` |
| Capture | `build/capture/ApologyCapture.pdb` |
| ReShade | `reshade-6.9.1-apology/.build/ReShade.pdb` |
| Sensors | `build/hardware-monitor/ApologySensors.pdb` после `-HardwareMonitor` |

Для лабораторной сборки используйте отдельный worktree и бесплатный
xollvm v0.12.0 с LLVM 22 для Windows x64. SHA-256 архива
`xollvm-windows-llvm22-Release.7z` —
`c8cc537a0837529ec009e85ff838026f78047b6465c580ffc373356600907ef4`.
[Релиз xollvm v0.12.0](https://github.com/und3ath/xollvm/releases/tag/v0.12.0)

~~~powershell
$obfuscator = 'C:\Tools\xollvm\bin\clang-cl.exe'
.\build.ps1 -HardwareMonitor -Obfuscator $obfuscator
.\reshade-6.9.1-apology\build-apology.ps1 -FrameGeneration -Obfuscator $obfuscator
.\release\build.ps1 -Obfuscator $obfuscator
~~~

`-Obfuscator` включает `split` и `sdiff` с фиксированным seed и проверкой
LLVM IR. Аннотации ограничены разбором подписанного решения, переводом
решения в права, получением дедлайна для Capture и двумя проверками лаунчера.
Нативный плагин Qt, C-воркер захвата, рендеринг, FG, мышь и звук собираются
штатным компилятором. Для всех выпускных файлов используется линкер MSVC.

## Проверки

- `./release/build.ps1` собирает `build/launcher/ApologyLauncher.exe` в том же x64-окружении. Нужен Node.js 22+. Сборка использует закреплённые libsodium и nlohmann/json из SDK лицензирования, статический CRT и открытый ключ из `release/release-public.hex`. Приватный ключ нужен только на этапе подписи. [Выпуск и проверка](DEPLOYMENT.md#подписанный-выпуск)

- `./reshade-6.9.1-apology/tools/test-apology.ps1` проверяет OpenGL и Vulkan в отдельных процессах на тестовых эффектах, пресетах и настройках. Vulkan-сценарий временно регистрирует явный тестовый слой в HKLM и удаляет его через finally. Запускайте из повышенного PowerShell на машине для интеграционных тестов.
- `./reshade-6.9.1-apology/tools/test-apology.ps1 -Extras` проверяет собственные функции ReShade в процессе с путём тестового XANTARES. Нужна действующая staging-лицензия с `win.reshade_extras` у текущего пользователя.
- Исходники целевых проверок плагина в `tests/`. Сначала соберите плагин для генерации moc. [Инструкция запуска](tests/README.md).
- Живую запись и тесты совместимости запускайте на выделенном экземпляре XANTARES. `benchmark-capture.ps1` требует PresentMon, отдельные EXE для сравнения, активный игровой сеанс и NVIDIA для проверки NVENC.

### Проверки Vulkan Performance и пустого пресета

Из корня проекта после сборки ReShade выполните в отдельном тестовом окружении с правами для временной регистрации слоя Vulkan

```powershell
.\reshade-6.9.1-apology\tools\test-apology.ps1 -Empty
.\reshade-6.9.1-apology\tools\test-apology.ps1 -Motion
```

Первый сценарий проверяет пропуск выключенных эффектов в OpenGL и Vulkan. Второй запускает отдельное тестовое приложение с синтетическими кадрами Vulkan. Для -Motion достаточно обычной консоли с VK_LAYER_PATH, HKLM не меняется. Для чистого сравнения запускайте сборку и тест вне матча. В тесте есть пауза 22 мс между кадрами, она находится за пределами измеряемого интервала GPU. Тест читает пиксели в отдельном процессе, проверяет режимы, приоритеты, смену размеров и сообщает время GPU при поддержке меток. В рендерере чтения пикселей для этих эффектов нет.

SPIR-V хранится рядом с исходниками, как у остальных Vulkan-шейдеров. Для обновления после изменения GLSL выполните в reshade-6.9.1-apology/res/shaders и пересоберите ресурс DLL

```powershell
glslc.exe -O motion.vert -o motion.vert.spv
foreach ($shader in Get-ChildItem motion*.frag) {
    glslc.exe -O $shader.Name -o "$($shader.Name).spv"
    if ($LASTEXITCODE) { throw $shader.Name }
    spirv-val.exe "$($shader.Name).spv"
    if ($LASTEXITCODE) { throw $shader.Name }
}
```

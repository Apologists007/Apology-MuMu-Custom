# Установка и откат на тестовом XANTARES

Сначала проверьте происхождение и SHA-256 сборок. Для каждой установки используйте отдельную резервную копию. Никогда не подменяйте файлы запущенного приложения.

| Сборка | Типовое место установки |
| --- | --- |
| `build/ApologyPlugin.dll` | `%ProgramData%/XANTARES/Client/generic/ApologyPlugin.dll` |
| `build/capture/ApologyCapture.exe` | `%ProgramData%/XANTARES/Client/generic/ApologyCapture.exe` |
| Файлы из `build/hardware-monitor/` | `%ProgramData%/XANTARES/Client/hardware-monitor/` |
| `reshade-6.9.1-apology/.build/ReShade64.dll` | Путь из активной регистрации ReShade. Здесь использовался `%ProgramData%/ReShade/ReShade64.dll` |
| `backgrounds/` | `%LOCALAPPDATA%/Apology/backgrounds/`, пофайловое добавление с сохранением пользовательских фонов |
| `Apology.ico` | `generic/Apology.ico`, если нужен ярлык Apology |

1. Завершите активную запись штатной командой. Закройте Bluestacks.exe и HD-Player.exe, для замены общей DLL дополнительно закройте приложения, использующие этот слой.
2. Сохраните файлы с относительными путями и хешами. Для DLL плагина, Capture и ReShade можно использовать сценарий ниже. Для фоновых изображений, датчиков и ярлыков сделайте отдельную копию заменяемых файлов вручную.
3. Запустите `Bluestacks.exe -plugin apology`. Проверьте фактический путь загрузки, F6, перезапуск из настроек и изменённый компонент. Для ReShade проверьте журнал и путь Vulkan-слоя. Установка новой регистрации Vulkan для этой замены не нужна.
4. При ошибке завершите процессы и восстановите соответствующий снимок. Повторно сверяйте SHA-256.

```powershell
.\scripts\Deploy-Apology.ps1 -Component Plugin,Capture -WhatIf
.\scripts\Deploy-Apology.ps1 -Component Plugin,Capture
.\scripts\Deploy-Apology.ps1 -Restore '.local\deployment\ИМЯ-СНИМКА\manifest.json'
```

Для изолированного клиента можно передать `-ClientRoot`, для другого зарегистрированного пути слоя — `-ReShadeRoot`. Добавляйте `ReShade` в список компонентов только при осознанной замене DLL. Общая DLL может использоваться другими приложениями. Старые снимки оригинала и прежние команды отката описаны в PROGRESS.md и находятся в исходной рабочей среде.

При переходе со старой сборки сохраните прежний ярлык и DLL и обновите аргумент ярлыка на `-plugin apology`. Перед переносом пользовательских данных сделайте копию прежней папки. Если установленная версия ReShade ещё читает старый путь, при закрытом клиенте перенесите данные в `%LOCALAPPDATA%\Apology` и создайте junction со старого пути на эту папку.

# Apology Windows Licensing v1

Автономная статическая библиотека C++17 для Windows x64 и консольный стенд. Реализация сверена с локальной редакцией APOLOGY-LICENSE-API.md с SHA-256 D44CF168345706234E79AB4F70705DBB5AF4F56F85AB0E3A4F99571F6EB49CBF.

## Сборка и тесты

Из корня worktree в x64 Developer PowerShell for VS 2022 или с явными переменными MSVC/SDK из [BUILD.md](../BUILD.md) выполните команды ниже.

~~~powershell
.\licensing\build.ps1
.\build\licensing\apology-license-stand.exe --self-test
.\build\licensing\apology-license-stand.exe --self-test .\build\licensing\temporary-v1.json
.\build\licensing\apology-license-stand.exe --vector .\build\licensing\temporary-v1.json
~~~

Скрипт по SHA-256 фиксирует libsodium 1.0.23 (ISC) и nlohmann/json 3.12.0 (MIT), кеширует их в .local/licensing-deps и собирает с /MT. Параметр -LibraryOnly собирает только библиотеку. Публичный заголовок находится в include/apology/licensing.hpp. Для потребителя MSVC x64 с /MT нужны apology-licensing.lib и системные библиотеки bcrypt.lib, ncrypt.lib, crypt32.lib, shell32.lib, ole32.lib, advapi32.lib и winhttp.lib. Выбранная сборка libsodium входит в статический архив. Для Qt `-DynamicCrt` пересобирает C++ SDK с `/MD` в `build/licensing-md`. Статические C-объекты libsodium используют CRT потребителя при линковке с `/NODEFAULTLIB:LIBCMT`. SDK не передаёт выделенную память через интерфейсы libsodium.

Для отдельного запроса WinHTTP без лицензии доступен режим --https-get <origin>. Он печатает HTTP-статус GET /v1/keyset. Стенд создаёт случайные текущие пользовательские ключи Apology.License.v1.apology.license.test.lab-* и отдельный профиль %LOCALAPPDATA%\XantaresSettingsLab\LicensingTests\lab-* с соседней контрольной копией. Ключи и файлы этого профиля удаляются при обычном выходе. Публичные Ed25519-ключи получают из синтетических тестовых seed только в коде стенда.

## Потребитель библиотеки

В релизную конфигурацию передаются номер сборки, окружение, имя профиля, root kid, публичный root и компактный root-подписанный встроенный keyset. Origin задаётся при создании WinHTTP-транспорта. Тестовый транспорт реализует тот же интерфейс Transport. Локальные потребители могут создавать Client без транспорта и должны использовать то же имя профиля, окружение и доверенный якорь, что и координатор обмена.

- Формы `activate`, `refresh` и `refresh_if_due` возвращают `std::future<Result>`. Обрабатывайте результат после готовности. Уничтожение незавершённого future ждёт рабочего потока. Плагин опрашивает `refresh_if_due` по таймеру и предоставляет ручное обновление. SDK соблюдает подписанное расписание и backoff.
- `check_features()` проверяет все права одной операцией и возвращает маску с монотонным сроком действия. Плагин и процесс рендерера опрашивают локальное состояние фоновыми задачами. `Rights` публикует снимок атомарно и прекращает разрешать операции при достижении срока лицензии или при остановке фоновой проверки.
- check(Feature) читает локальное состояние, проверяет подписанное решение и, при наличии права, подтверждает владение ключом с помощью CNG. Вызывайте её на границе защищённой операции. Статус allowed разрешает только запрошенный Feature.
- refresh() использует сохранённый ID. После потери кеша можно передать activation_id в refresh или повторить activate с продажным ключом. Оба пути используют прежний CNG-ключ при его наличии. Утрата уже привязанного CNG-ключа требует нового профиля и согласованного переноса места.
- Хранилище релизного профиля находится в %LOCALAPPDATA%\Apology\Licensing\<aud>\<profile>. DPAPI CurrentUser защищает состояние. Блокировка на профиль сериализует запись, отдельная блокировка допускает один обмен на профиль и освобождает локальные проверки от ожидания сети. Контрольная копия хранится в соседнем каталоге профиля с суффиксом .checkpoint. Её запись фиксирует транзакцию. После сбоя подготовленный файл продвигается только при точном совпадении с контрольной копией. Расхождение требует онлайн-проверки с сохранением максимальных значений из последней доступной записи. Откат полного снимка обеих копий и состояния ОС остаётся ограничением v1.

## Векторы backend

`--vector` принимает оригинальный UTF-8 `fixtures/v1/vectors.json` из backend и проверяет Windows-векторы `allow` и `deny`. Режим также принимает отдельный манифест Windows v1, который экспортирует `--self-test`.

| Поле | Источник |
| --- | --- |
| root_kid, root_public_key | Идентификатор и открытый Ed25519-ключ корня в B64u |
| keyset | Компактный JWS из ответа GET /v1/keyset |
| decision, keyset_generation | Поля успешного POST /v1/exchanges |
| device_key | Несжатый SEC1 в B64u из POST /v1/challenges или исходная привязка |
| challenge | Объект тела ответа 201 от POST /v1/challenges |
| proof | P1363 в B64u из POST /v1/exchanges |
| transcript_hex | Точные байты PoP в нижнем регистре hex |

Вектор проверяется в `apology.license.test` на подписанном `issued_at`. Проверка PoP использует импорт открытой точки и `BCryptVerifySignature`.

## Сквозная проверка с backend

После сборки стенда и установки зависимостей backend через `npm ci` запустите из корня Windows worktree.

~~~powershell
node licensing/tests/backend.mjs --local C:\Apology-License-Server\apology-license
node licensing/tests/backend.mjs --local C:\Apology-License-Server\apology-license --software-key
~~~

Локальный запуск использует отдельный Miniflare/Workers и временную D1. Запросы стенда по HTTP передаёт тестовый runner, а подписи и кеш обрабатывает Windows-библиотека. Runner проверяет активацию, точный повтор после потери ответа D1, refresh, отзыв, восстановление, сброс, отказ старому ключу, активацию новым ключом и истечение автономного доступа при виртуальном ходе времени.

Режим `--staging` принимает путь к публичному `client-public.json`. Стенд подключается к API через WinHTTP и системную TLS-проверку. Для операций панели runner читает из окружения `APOLOGY_STAGING_ACCESS_COOKIE` с действующим сеансом Cloudflare Access для hostname панели и ролью `owner`. Передайте сеанс локально в окружении процесса. Runner создаёт тестовую запись с уникальным `windows-lab-…` и отключает её после прогона.

## Границы проверки

На Windows 10 22H2 исходные fixtures и сквозной локальный прогон прошли с TPM и программным CNG. Экспортированный Windows-вектор отдельно прошёл проверку Ed25519, thumbprint и P-256 proof через Node Web Crypto. На Cloudflare staging прошли обмены WinHTTP TLS с TPM, включая активацию, refresh, отзыв, сброс и активацию новым ключом. Тестовая лицензия выпущена и изменена через административный API с сеансом Cloudflare Access и ролью `owner`. Windows 11 и VM без TPM требуют отдельного прогона.

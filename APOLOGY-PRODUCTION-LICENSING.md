# Production-лицензирование Apology

Адрес публичного production API хранится в license_origin файла client-public.json. Адрес панели указан в ADMIN_ORIGIN файла admin.json. Административный Worker защищён отдельным приложением Cloudflare Access. Подтверждённому владельцу назначена роль owner.

## Развёртывание

Backend находится в C:\Apology-License-Server\apology-license. Production использует Worker apology-license-prod и apology-admin-prod, D1 apology-prod с UUID из локального production-конфига и audience apology.license.prod. Preview URL отключены. Публичный Worker получает ключ подписи решений и pepper через secrets. Административный Worker получает только pepper. Android Training APK по-прежнему запускается без лицензии. Закрытая авторизация Download Worker и раздел «Релизы» используют существующую D1. Порядок подключения R2 и статус запуска указаны в [документации раздачи](APOLOGY-RELEASE-DELIVERY.md).

Запускайте команды Wrangler из каталога backend. Перед изменениями проверьте, что в счёте нет Workers Paid и в Zero Trust активен Teams Free Base с ценой $0. Используйте существующий .deploy/prod. Эти файлы исключены из Git.

~~~
npm.cmd ci
npm.cmd run check
npm.cmd test
npm.cmd exec --offline -- wrangler d1 migrations list DB --remote --config .deploy/prod/public.json
~~~

При первоначальном развёртывании создайте пустую D1 apology-prod. Выполните npm.cmd run setup -- prod D1_UUID WORKERS_SUBDOMAIN https://TEAM.cloudflareaccess.com pending. Setup генерирует новую пару root, ключ выдачи и pepper. Не восстанавливайте существующую среду через setup. Для восстановления используйте исходные ключи и конфигурацию. Примените миграции, загрузите pin и разверните оба Worker.

~~~powershell
npm.cmd exec --offline -- wrangler d1 migrations apply DB --remote --config .deploy/prod/public.json
npm.cmd exec --offline -- wrangler d1 execute DB --remote --config .deploy/prod/public.json --file .deploy/prod/pin-keyset.sql
npm.cmd exec --offline -- wrangler deploy --config .deploy/prod/public.json --secrets-file .deploy/prod/public-secrets.json
npm.cmd exec --offline -- wrangler deploy --config .deploy/prod/admin.json --secrets-file .deploy/prod/admin-secrets.json
~~~

Хеши исходного backend и развёрнутых bundles для воспроизведения версии от 28 декабря 2026 года.

| Файл | SHA-256 |
| --- | --- |
| package-lock.json | C0E86C90A9B827140BF055BF3CB025870D591301B39B7F8F42707EC716051393 |
| dist/public.js | 978CAC400B8AF65A9545EB62EFF19F8F6C084A5E76EDA752FFBE95435B86C30F |
| dist/admin.js | 015C55280090B51012D304EB8F2612191D8BC2BE9C3D07711147031538A40D4F |
| migrations/0001_initial.sql | BE01F59EA85A2A961AA8903AC21A77D4CF09B7F5BE30D9B5DF1221D965747F71 |

## Включение Cloudflare Access

1. В Zero Trust Free создайте отдельное приложение Self-hosted для полного hostname из production ADMIN_ORIGIN без ограничения по пути. Оставьте одну политику Allow для утверждённых операторов через IdP с MFA. Убедитесь, что Workers preview остаётся выключенным. Публичный production API остаётся без Access. [Cloudflare Access для Workers](https://developers.cloudflare.com/workers/configuration/cloudflare-access/)
2. В .deploy/prod/admin.json запишите Application Audience в vars.ACCESS_AUD. Проверьте точное совпадение vars.ACCESS_ISSUER с URL команды. Сохраните пустую карту ADMIN_ROLES до проверки личности. Выполните deploy административного Worker.
3. Войдите через Access на /whoami. Возьмите подтверждённые iss и sub. Назначьте роль owner в vars.ADMIN_ROLES по ключу ISS|SUB. Повторно разверните административный Worker. Назначайте support и viewer отдельно для каждой подтверждённой учётной записи.
4. Из сессии без cookie проверьте перенаправление на Access для /, /app.js, /whoami и /admin/v1/customers. Из сессии владельца проверьте загрузку панели, роли, CSRF и аудит. Соседний hostname и неверный Access AUD должны отклоняться. Публичный /v1/keyset должен по-прежнему возвращать HTTP 200.
5. Запустите Windows-стенд через административный API. Подтвердите вход через cloudflared access login и передайте полученный токен локально через APOLOGY_PRODUCTION_ACCESS_TOKEN. Для существующей браузерной сессии стенд также принимает APOLOGY_PRODUCTION_ACCESS_COOKIE. Удалите переменную по завершении. Стенд выпускает временную Windows-лицензию, проверяет выдачу, отзыв, восстановление и сброс устройства, затем отзывает право и отключает тестового покупателя. Проверьте обе записи в журнале. При сбое очистки найдите тестовую запись по префиксу windows-lab- и времени выпуска.

Для создания приложения использован Cloudflare CLI с отдельной авторизацией Access. Политика допускает один подтверждённый аккаунт через Cloudflare IdP. Для аккаунта включена двухфакторная аутентификация. Роль привязана к субъекту, сверённому с записью Cloudflare Access. Проверен редирект на вход для всех четырёх маршрутов панели. После обновления создана новая зашифрованная копия WorkerSecrets.

## Windows 102 и минимальная версия

Команды сборки Windows 102 и Backup-Production.ps1 относятся к ветке task/apology-production-licensing и её отдельному worktree. Ветка раздачи использует текущую ветку защищённого запуска.

Собирайте компоненты в отдельном worktree на основе 4bb4b7a. Сборка принимает только публичный client-public.json с production audience и действительной подписью keyset. Plugin, Capture и ReShade берут один и тот же корень доверия из своей связанной библиотеки. Параметр сборки стандартного staging не меняется. Профили CNG и DPAPI разделены по audience.

~~~powershell
$prodPublic = 'C:\Apology-License-Server\apology-license\.deploy\prod\client-public.json'
.\build.ps1 -ProductionLicenseConfig $prodPublic
.\reshade-6.9.1-apology\build-apology.ps1 -FrameGeneration -ProductionLicenseConfig $prodPublic
.\licensing\build.ps1 -ProductionLicenseConfig $prodPublic
.\build\licensing-test\apology-license-stand.exe --self-test
node licensing/tests/backend.mjs --production $prodPublic
~~~

Для пересборки с xollvm применяйте существующий параметр -Obfuscator из [BUILD.md](BUILD.md). Для коммерческой приёмки используйте отдельный стенд с production-бинарниками, парными Plugin/Capture и подписанным манифестом. Проверьте запуск из-под стандартного пользователя, отзыв, сетевой отказ, лицензируемые функции и возврат на прежний подписанный выпуск. Проверьте содержание пакета и совместимость с Defender по действующим настройкам.

Production Windows min_build сейчас равен 1. После подтверждения совместимости production-кандидата откройте в панели политику apology.windows, установите 102 и проверьте подписанный отказ UPDATE_REQUIRED на уже активированном тестовом профиле с build 101 и допуск при build 102. Отзовите эту тестовую лицензию после проверки. Минимальная версия проверяется по заявленному номеру клиента. На модифицированном клиенте это не замена контролю поставки.

## Квоты и журнал

Workers Free даёт 100 000 запросов в сутки на аккаунт и 10 мс CPU на HTTP-вызов. D1 Free даёт 5 млн прочитанных и 100 000 записанных строк в сутки на аккаунт. Индексы тоже расходуют квоту записи при изменениях. Production и staging имеют отдельные Worker, D1, secrets, корни, audience и пространства rate limit. Квоты аккаунта общие. Для независимых квот требуется отдельный аккаунт. [Workers Pricing](https://developers.cloudflare.com/workers/platform/pricing/) · [D1 Pricing](https://developers.cloudflare.com/d1/platform/pricing/)

На публичном API действуют раздельные ограничения по IP и маршруту, по идентификатору или отпечатку устройства и по HMAC кода. Код содержит 192 случайных бита. D1 хранит digest, а панель возвращает открытое значение при выдаче один раз. Worker логирует служебные идентификаторы, код ошибки и административного субъекта. Тела, ключи и заголовки аутентификации в логах приложения отсутствуют. Не записывайте их при диагностике на стороне оператора. Региональные счётчики Cloudflare срабатывают приблизительно. Общий NAT может задержать легитимный запуск. [Workers Rate Limiting](https://developers.cloudflare.com/workers/runtime-apis/bindings/rate-limit/)

После 429 клиент соблюдает Retry-After. Если D1 отклоняет запрос внутри Worker, обработчик отвечает 503 с Retry-After. Исчерпание квоты самого Worker обрабатывает Cloudflare до приложения. Новые запуски без свежего подписанного допуска закрываются. Проверяйте запросы, CPU, ошибки, D1 rows read/write и рост базы. Глобальная revision сериализует изменения и при высокой конкуренции ограничивает пропускную способность.

## Резервное копирование и восстановление

Запускайте Backup-Production.ps1 ежедневно и после значимых изменений лицензий или ключей. Для долгого хранения и восстановления на другой машине используйте -RecipientCertificate с открытым сертификатом шифрования CMS, приватный ключ которого хранится у оператора вне рабочего ПК. Удерживайте каталог backups под ACL владельца. Разделяйте носители root и эксплуатационного архива WorkerSecrets.

~~~powershell
$backend = 'C:\Apology-License-Server\apology-license'
.\licensing\ops\Backup-Production.ps1 -BackendDirectory $backend
.\licensing\ops\Backup-Production.ps1 -BackendDirectory $backend -Kind WorkerSecrets -RecipientCertificate 'E:\Recovery\workers-recipient.cer'
# Запускается при создании root или при его временном возврате для ротации.
.\licensing\ops\Backup-Production.ps1 -BackendDirectory $backend -Kind RootKey -RecipientCertificate 'F:\Recovery\root-recipient.cer'
~~~

Режим по умолчанию создаёт DPAPI-копию для текущего Windows-пользователя и его профиля. Локально созданы проверенные DPAPI-копии D1, WorkerSecrets и RootKey. Открытый файл root удалён после проверки расшифровки и совпадения SHA-256. Переносимый архив требует сертификатов восстановления и отдельного носителя. Штатный экспорт D1 может кратко приостановить обслуживание запросов. Запускайте его в окно низкой нагрузки. Экспорт восстанавливается скриптом в отдельную БД SQLite и проверяется через integrity_check и foreign_key_check до шифрования. Wrangler может печатать временный URL экспорта, поэтому скрипт подавляет весь вывод этой команды. Сохраняйте хеши зашифрованных архивов и проверяйте расшифровку вне исходной машины после подготовки CMS. [D1 Time Travel](https://developers.cloudflare.com/d1/reference/time-travel/)

1. Остановите публичную выдачу и запись в панели. Для текущих Worker отключите workers_dev и preview_urls, убедитесь в отсутствии других маршрутов. Проверьте остановку по HTTPS. Зафиксируйте текущие сведения о версии Worker, signing generation и D1 bookmark.
2. В пределах 7 дней оцените D1 Time Travel. Для резервной копии расшифруйте архив внутри закрытого каталога. Для CMS декодируйте Base64 из Unprotect-CmsMessage. Для DPAPI используйте ProtectedData.Unprotect с CurrentUser на исходной машине. Проверьте экспорт через node licensing/ops/verify-d1-backup.mjs EXPORT.sql. Выполните пробный импорт в новую D1 с отдельным UUID и конфигурацией без маршрутов. Команда Wrangler d1 execute с --file применяет SQL. Сверьте таблицы, подпись keyset, min_build, права, отозванные лицензии, устройства и аудит.
3. Перед переключением сравните состояния с журналом изменений после точки снимка. Сверьте revisions, epoch, seq, отозванные права и retired-устройства. Очистите старые challenges в целевой базе после сверки. При потерянном high-water для клиента организуйте переактивацию с новым activation ID. Не возвращайте старые значения seq и не открывайте выдачу до сверки.
4. При замене D1 укажите восстановленный UUID в конфигурациях обоих Worker. Используйте согласованные secrets, подписанный keyset и signing_policy. Проверьте, что Application Audience, issuer и роли восстановлены в admin.json. Откройте панель под Access, затем публичный API и выполните прогон с отдельной отзываемой лицензией. Удалите временные открытые копии из закрытого каталога. Не импортируйте production в staging.
5. Проверяйте срок keyset по расписанию. Для обновления восстановите root на короткое время в ACL-каталог .deploy/prod, выполните node scripts/renew-keyset.mjs prod renew и проверьте новую подпись. Разверните публичный Worker и затем обновите согласованный signing pin. В промежутке допустим закрытый отказ 503. После проверки верните root в зашифрованное хранилище. Компрометация корня требует нового доверенного выпуска клиента.

## Выполненные проверки и границы

- Backend прошёл TypeScript и 11 тестов. В Miniflare прошли подписанный отказ по минимальной сборке, параллельная активация, повтор точного обмена, роли, CSRF, отзыв, восстановление, сброс и закрытый 503 при несовпадении signing pin. Windows SDK прошёл self-test и локальные прогоны с TPM и программным CNG.
- Публичный production keyset вернулся через TLS без Access. Production и staging проверяются собственными корнями в обе стороны. Production-подпись решения отклонена staging-ключом выдачи. Административные маршруты публичного Worker вернули 404. После подключения Access анонимные обращения к панели, JS, API и /whoami вернули 302 на URL команды. Авторизованная сессия через cloudflared получила HTTP 200 на панели и /whoami. Запрос владельца без CSRF получил ADMIN_FORBIDDEN.
- На production получены 429 и Retry-After 60 при превышении лимита IP/маршрут и при повторах одного синтетического ключа. Поиск кода, подсчёт занятых мест и очистка expired challenges использовали индексы по EXPLAIN QUERY PLAN. Фактическое исчерпание дневных квот не запускалось.
- До прогона в production D1 было ноль покупателей и лицензий. Временная лицензия была выдана через D1 операторским тестом с записью в аудит. Windows SDK 102 с production-корнем активировался через WinHTTP/TLS и TPM, получил свежий подписанный допуск и после отзыва получил подписанный LICENSE_REVOKED. Тестовый покупатель отключён. Отдельный сквозной прогон через production Access подтвердил выпуск, продление, изменение прав, отзыв и восстановление, сброс TPM-привязки, повторную активацию и запись действий владельца в аудит. Тестовый грант отозван, покупатель отключён.
- Plugin, Capture и ReShade с Frame Generation собраны MSVC в отдельном worktree. Во всех трёх бинарниках проверены production-корень и URL. Полная коммерческая приёмка обфусцированного пакета 102, запуск на втором ПК, нагрузочная проверка и разбор поведения при исчерпании квот ещё не выполнены.
- Резервный экспорт production проверен на отдельной SQLite. Восстановление в отдельной удалённой D1 и восстановление с другого ПК ожидают эксплуатационной отработки. D1 и Workers делят квоты аккаунта со staging. Workers.dev подходит для пилота и не предоставляет SLA коммерческого уровня. [Workers.dev](https://developers.cloudflare.com/workers/configuration/routing/workers-dev/)

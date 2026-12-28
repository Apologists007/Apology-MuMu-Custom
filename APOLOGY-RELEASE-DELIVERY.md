# Эксплуатация сетевой раздачи

Реализация и тесты находятся в [server/apology-license](server/apology-license). Backend до этой задачи существовал отдельной папкой без Git. В репозиторий перенесены исходники, lockfile, синтетические векторы и справочные файлы. Конфиги развёртывания, выпущенные bundles, токены и ключи остаются в операционном каталоге вне Git. [API установщика](APOLOGY-DOWNLOAD-API.md)

## Развёртывание

1. Примените `0002_releases.sql` к целевой D1 миграциями Wrangler из рабочего backend. Она создаёт таблицы сессий, истории и суточных счётчиков, а также выключенный глобальный переключатель. `apology-license-prod` экспортирует `DownloadAuthority` как закрытый named entrypoint. `apology-admin-prod` использует прежние Access, MFA, RBAC, CSRF, журнал и ключи идемпотентности.
2. Подключение R2 подлежит подтверждению владельца. Создайте один выделенный bucket со storage class Standard в default jurisdiction. Проверьте `domains/managed` и `domains/custom` через Cloudflare API. Требуется `enabled=false` для `r2.dev` и пустой список custom domains. Не добавляйте Cache Rules, публичные R2 URL, CORS или URL с подписью. Доступ к архиву проходит через Worker, S3-доступ держит только оператор публикации. [Закрытый bucket](https://developers.cloudflare.com/r2/buckets/public-buckets/) · [Подключение R2](https://developers.cloudflare.com/r2/get-started/)
3. В конфиг `.deploy/prod/download.json` добавьте binding `RELEASES` к этому bucket и cron `*/15 * * * *`. Сохраните Service Binding `AUTHORITY` на `apology-license-prod`, entrypoint `DownloadAuthority`. Код загружает объекты через R2 binding с If-Match, без S3 credentials. Включите HTTPS origin Download Worker, отдельно от bucket. Можно использовать адрес Worker на `workers.dev`; preview URL оставьте выключенными. Шаблон [download.example.json](server/apology-license/examples/download.example.json) закрыт по умолчанию.
4. Создайте выделенную Ed25519 пару для манифестов тестовой поставки. Добавьте в конфиг **admin** `RELEASE_KID`, `RELEASE_PUBLIC` (сырой открытый ключ в base64url), `RELEASE_AUD=apology.release.prod` и `RELEASE_TEST_ONLY=1`. В production закрепляются только открытые параметры. Тестовый установщик получает тот же public key и audience по доверенному каналу. Для коммерческих архивов требуется отдельная приёмка содержимого, доверенного ключа и процедуры ротации.
5. Опубликуйте тестовый ZIP при выключенной раздаче. Затем установите `DOWNLOAD_ENABLED=1` в Download Worker и включите раздачу через раздел «Релизы». Для проверки используйте временную Windows-лицензию с `win.core`, после прогона отзовите её. Пока тестовый ZIP единственный, по окончании снова выключите раздачу.

Глобальная остановка и пауза отдельной версии действуют на следующие запросы и закрывают ранее выданные сессии. Резервная остановка — `DOWNLOAD_ENABLED=0` в конфигурации Worker или снятие его маршрута. При откате приложения сначала остановите раздачу, затем откатите Worker на прежнюю версию штатным Wrangler. Таблицы миграции аддитивны. Сохраняйте историю до сверки, перед восстановлением даты D1 закрывайте маршруты раздачи.

## Пакет и публикация

На Windows нужен Node.js и `tar.exe`. На других системах нужен `bsdtar`. Скрипт упаковки создаёт ZIP из синтетических README и случайного файла для проверки потока. Сборочная папка и установленный клиент в процесс не входят. В ZIP отсутствуют приватные ключи, PDB, исходники, программы, тестовые исполняемые компоненты, профили, логины, конфиги и данные пользователей.

```powershell
node scripts/release-package.mjs pack 0.0.1-test C:/Temp/ApologyFixture OFFLINE-TEST-PRIVATE.pem fixture-01 apology.release.prod
node scripts/release-package.mjs verify C:/Temp/ApologyFixture/manifest.jws C:/Temp/ApologyFixture/Apology-0.0.1-test.zip TEST-PUBLIC.pem fixture-01 apology.release.prod
node scripts/release-r2.mjs publish C:/Temp/ApologyFixture/manifest.jws C:/Temp/ApologyFixture/Apology-0.0.1-test.zip TEST-PUBLIC.pem fixture-01 apology.release.prod
```

Опубликование требует AWS CLI v2 с поддержкой `s3api put-object --if-none-match`, R2 S3 token с доступом к одному bucket и операторский Access JWT с ролью owner. Передайте значения через AWS profile или окружение AWS CLI, а операторский JWT через `APOLOGY_RELEASE_ACCESS_TOKEN`. Нужны также `APOLOGY_CF_ACCOUNT`, `APOLOGY_R2_BUCKET`, `APOLOGY_ADMIN_ORIGIN` и `CLOUDFLARE_API_TOKEN` с правами чтения R2 metadata и Analytics для мониторинга. Private PEM нужен только на отдельном шаге упаковки.

Скрипт сверяет инвентарь аккаунта и резерв в D1, создаёт черновик для подписанного манифеста, делает один условный PutObject (Standard), считывает объект и проверяет SHA‑256 перед фиксацией ETag и публикацией. ZIP хранится по неизменяемому ключу версии и хеша. Манифест хранится в D1. При сбое повторите публикацию тех же байтов для того же черновика. Для освобождения места сначала снимите версию в панели, завершите её активные передачи и публикации, удалите объект по ключу и подтвердите его отсутствие через инвентарь. Затем owner переводит запись в `purged` через admin API. Повторное использование номера снятой версии запрещено. `PATCH /admin/v1/releases/{id}` принимает `{state,expected_revision,reason}`. Такой же CSRF и Idempotency-Key действуют для `POST /releases`, `PATCH /releases/{id}/seal` и `PATCH /releases/control`.

В production используйте только этот путь записи с выделенными учётными данными. У аккаунта с активной раздачей должен быть единственный R2 bucket. Другие процессы записи, multipart, временные объекты R2 и импорт через Sippy выходят за пределы управляемого бюджета. Скрипт блокирует публикацию при чужих или неучтённых объектах, других buckets в доступных юрисдикциях коммерческого аккаунта (default, EU, US) и незавершённых multipart. Временный readback находится на диске оператора. Доступ с правами администратора Cloudflare может обойти лимиты приложения. В случае расхождения инвентаря остановите раздачу и закройте запись до сверки.

## Квоты и мониторинг

| Ограничение | Значение |
| --- | --- |
| Резерв D1 и инвентарь публикации | 8 000 000 000 байт на аккаунт |
| Одно чтение | 32 MiB и до 120 с |
| Защита от параллельной передачи | Один активный поток на лицензию во всех версиях и на всех устройствах |
| Входные запросы | 30 в минуту на IP на точку присутствия |
| Глобально на лицензию | 4 новые сессии и 12 допусков чтения за 60 с |
| Глобально для раздачи | 1 000 сессий и 2 000 допусков чтения в сутки UTC |
| Журнал | 30 дней, с выдачей только owner |

Один допуск чтения расходует максимум один R2 GET. После исчерпания глобального дневного лимита Worker прекращает GET. Верхняя плановая граница за 31 день — 62 000 GET от Download Worker. Операции публикации, мониторинга и прямого доступа считаются отдельно. Запуск большого числа запросов может исчерпать общие бесплатные квоты D1 или Workers раньше. Free допускает 100 000 Worker-запросов в сутки на аккаунт, D1 даёт 5 млн прочитанных и 100 000 записанных строк в сутки. Индексы тоже расходуют записи. [Workers](https://developers.cloudflare.com/workers/platform/limits/) · [D1](https://developers.cloudflare.com/d1/platform/pricing/)

Для мониторинга запускайте `node scripts/release-r2.mjs monitor` с read-only AWS profile и Cloudflare API token. Он проверяет инвентарь, приватность и запросы R2 с начала календарного месяца UTC. В панели «Релизы» видны резерв, суточные допуски и разрешённый объём выдачи. Использование квот аккаунта сверяйте с R2 Metrics/Billing, Workers Analytics и D1 Metrics. Порог оперативной проверки — 80% любой бесплатной квоты. Analytics может запаздывать. Уведомления Cloudflare не останавливают расходы. [R2 Analytics](https://developers.cloudflare.com/r2/platform/metrics-analytics/)

В R2 Standard включено 10 GB-month, 1 млн операций класса A и 10 млн класса B в месяц. Исходящий трафик бесплатен. Превышения тарифицируются. Предел 8 ГБ относится к контролируемому хранению Apology. Предела счёта Cloudflare он не устанавливает. [R2 Pricing](https://developers.cloudflare.com/r2/pricing/)

## Состояние production и проверки

Миграция D1 `0002_releases.sql` применена. `apology-license-prod` отдаёт `/v1/keyset` с HTTP 200. Вызовы `/authorize` и `/v1/download-sessions` на origin лицензирования получают 404. Неавторизованные запросы к панели, JS и обоим новым GET под `/admin/v1/releases` получают 302 на Access. Вход production owner подтверждён HTTP 200. Поддержка и читатель проверены локально с JWT тестового issuer.

`apology-download-prod` развёрнут на HTTPS с привязкой `apology-license-prod#DownloadAuthority` и R2 binding к `apology-releases-prod`. Cloudflare подтвердил R2 Standard, отключённый `r2.dev` и пустой список custom domains. В R2 проверен один тестовый ZIP 0.0.1-test размером 8 398 986 байт по результатам чтения и SHA‑256. Тестовый ключ сгенерирован в памяти для одного выпуска, в конфигурации закреплён его открытый ключ. Следующий тестовый выпуск потребует нового ключа и закрепления открытой части. В D1 0.0.1-test приостановлен, глобальная раздача выключена, тестовое право отозвано и тестовый покупатель отключён. Windows `min_build=1`.

Production-прогон прошёл по TLS. Проверены настоящая временная лицензия, отказ без онлайн-обмена, чужой ключ, повтор сессии и GET, неверный Range, возобновление с сохранённого байта, подпись и SHA‑256, отказ после отзыва. История зарегистрировала два допущенных чтения. Первый поток успел передаться в транспорт до отмены на клиенте. Исход `interrupted`, истечение, параллельность и пороги проверены локально на Miniflare. Публикация этого ZIP выполнена через production admin и Wrangler R2 с обратным чтением объекта. Самостоятельные S3-команды `release-r2.mjs publish/monitor` требуют AWS CLI и операторские credentials, на этом аккаунте выполнены инвентаризация и проверка истории через Wrangler и D1.

Workers и D1 остались Free. Teams Free Base подтверждён за $0. Подписка провайдера `R2 Paid` добавлена после подтверждения с базовой ценой $0, только bucket Standard. Предусмотрена оплата превышений. Workers Paid не подключён. Версии Worker после обновления:

| Worker | Версия |
| --- | --- |
| `apology-license-prod` | `c52897da-3722-4c7a-99d9-5124779a5f2a` |
| `apology-admin-prod` | `e3b7db07-831d-47aa-83b0-991b3c2d4fab` |
| `apology-download-prod` | `49bd90bd-8799-415d-ab7f-464b54aa31f0` |

# Развёртывание Apology License Server

Все команды Windows PowerShell выполняются из корня распакованного проекта. Сначала только staging. Production — отдельный шаг после проверки.

## 1. Что нужно от владельца
- Зарегистрироваться https://dash.cloudflare.com/sign-up, подтвердить почту.
- Workers Free: создать бесплатный поддомен workers.dev в Workers & Pages. Включить Zero Trust / Access, создать team name, выбрать Free если доступен. Не выбирать платный план без решения владельца. Включить MFA в Cloudflare и IdP.
- Установить Node.js LTS https://nodejs.org/. Авторизовать Wrangler самостоятельно в открывшемся браузере. Пароли и API-токены передавать агенту не нужно.

## 2. Подготовка проекта и базы
    npm ci
    npm run check
    npm test
    npm run build
    npx wrangler login
    npx wrangler whoami
    npx wrangler d1 create apology-staging
    npm run setup -- staging

Ввести ID созданной базы, account subdomain без .workers.dev, team URL https://TEAM.cloudflareaccess.com. Для Access AUD пока ввести pending. Setup создаёт локальные конфиги и криптографические ключи без deploy.
Для запуска из CLI без интерактивных вопросов передать те же параметры после `staging` в указанном порядке. Если команды Access ещё нет, передать `pending pending`. Конфигурация панели будет отклонять запросы до заполнения `ACCESS_ISSUER` и `ACCESS_AUD`.

    npm run setup -- staging D1_ID WORKERS_SUBDOMAIN https://TEAM.cloudflareaccess.com pending

ВАЖНО: .deploy/staging содержит приватные ключи и pepper. Setup ограничивает Windows ACL текущей учётной записью перед записью ключей. Сделать зашифрованную резервную копию. Не загружать в Git, AI, облачные общие папки или архивы клиента. .gitignore исключает каталог. OFFLINE-ROOT-PRIVATE.pem хранить в защищённом офлайн-хранилище, возвращать только для ротации. Не удалять root без проверенной резервной копии.

    npx wrangler d1 migrations apply DB --remote --config .deploy/staging/public.json
    npx wrangler d1 execute DB --remote --config .deploy/staging/public.json --file .deploy/staging/pin-keyset.sql

Пилот использует два отдельных workers.dev hostname. Для своего домена изменить ADMIN_ORIGIN/license_origin, workers_dev=false, preview_urls=false, настроить маршруты. На admin Worker проверяется точный origin, JWT и роль.

## 3. Развёртывание двух Worker

    npx wrangler deploy --config .deploy/staging/public.json --secrets-file .deploy/staging/public-secrets.json
    npx wrangler deploy --config .deploy/staging/admin.json --secrets-file .deploy/staging/admin-secrets.json

Wrangler загружает secrets вместе с версией Worker. Выдача закрыта до совпадения подписанного keyset с signing pin. Admin initial config имеет пустые роли. Публичный API не должен требовать Access. HMAC pepper нужен обеим сторонам. Lease private key передаётся только public Worker.
Не создавать обходные маршруты, preview выключено. В Dashboard защитить только apology-admin-staging Worker целиком с помощью Cloudflare Access / Zero Trust, включая assets и API. Разрешить собственную учётную запись/IdP с MFA. При hostname-based Access защищать полный admin hostname без path. Документация:
- https://developers.cloudflare.com/workers/configuration/cloudflare-access/
- https://developers.cloudflare.com/cloudflare-one/access-controls/applications/http-apps/authorization-cookie/validating-json/

Скопировать Application Audience (AUD) из настроек Access application в .deploy/staging/admin.json → vars.ACCESS_AUD. Проверить, что vars.ACCESS_ISSUER содержит https://TEAM.cloudflareaccess.com. Повторить deploy admin:
    npx wrangler deploy --config .deploy/staging/admin.json

Открыть https://apology-admin-staging.<поддомен>.workers.dev/whoami, пройти Access. Ответ содержит iss и sub проверенного JWT, но не даёт прав. В admin.json → vars.ADMIN_ROLES установить строку JSON:
    "ADMIN_ROLES": "{\"https://TEAM.cloudflareaccess.com|ВАШ_SUB\":\"owner\"}"

Снова развернуть admin Worker. Открыть его корневую страницу. Роли support/viewer добавлять в этот же объект, отдельная MFA учётная запись каждому оператору. Проверить неавторизованные запросы /admin/v1/customers, /, /app.js и альтернативный hostname — доступ закрыт. Не отменять JWT-проверку для исправления ошибки. Если Access действует на всех Worker, исключить из него только публичный license Worker.

## 4. Staging
    $cfg = Get-Content .deploy/staging/client-public.json | ConvertFrom-Json
    Invoke-RestMethod ($cfg.license_origin + "/v1/keyset")
    node scripts/smoke-client.mjs staging activate windows
    node scripts/smoke-client.mjs staging refresh windows
    node scripts/smoke-client.mjs staging activate android

Перед CLI создать тестового покупателя и ключ в панели. Проверить отдельные места, отзыв, продление, минимальную версию, сброс, повтор запроса, неверные ключи/подписи, роли и MFA. Передать Codex только client-public.json, тестовый код и fixtures/v1/vectors.json. Проверить SDK на Win10/11 и APK. CLI — smoke, полная проверка на SDK.

Production: повторить с prod, D1 apology-prod, отдельными Worker, Access application, root, pepper и lease key. Не переносить БД/ключи staging. Не выкатывать до независимого ревью и решения владельца.

## 5. Эксплуатация
- Для обновления существующей админки примените миграцию D1 `0007_license_key_archive.sql` перед развёртыванием admin Worker. Создайте отдельный секрет Worker `LICENSE_KEY_ARCHIVE_SECRET` из 32 случайных байт в base64url. Для новых сред скрипт setup создаёт его в `admin-secrets.json`. Сохраните секрет вместе с защищённой резервной копией. При развёртывании сохраните действующие привязки и секреты.
- Владелец может открыть сохранённый код и скопировать его из карточки лицензии. Каждое открытие попадает в журнал. Коды, выпущенные до этой миграции, появятся после перевыпуска. При переносе проверяйте номер покупки и сбрасывайте место. При утечке перевыпустите код. После сброса нужен новый ключ устройства.
- Поиск поддерживает полное совпадение и подстроку. В лицензиях можно искать по псевдониму покупателя, ID лицензии, ID активации или отпечатку устройства и сортировать по дате выдачи или покупателю.
- Временная лицензия задаётся полем `expires_at`, бессрочная — значением `null`. В карточке лицензии выберите продукт → «Восстановить доступ». Для истёкшей лицензии укажите новый срок или явно выберите «Бессрочный доступ». На привязанном устройстве нажмите «Повторить проверку». Перевыпуск кода сохраняет состояние прав и привязок.
- Причину операции можно оставить пустой. Журнал записывает действие, оператора и отметку «Причина не указана».
- Актуальная Windows-сборка требует свежий подписанный ответ при каждом запуске. Отзыв применяется при следующем запуске или принудительной проверке в Windows-плагине. Сбой сети блокирует новый запуск, а допущенный сеанс продолжается. Поля `refresh_after` и `offline_until` сохраняются в API v1 для совместимости.
- Перед повышением min_build проверить, что покупатели могут обновиться.
- Ротация pepper: обе стороны получают новый PEPPER_ID/PEPPER и OLD_PEPPERS с прежними ID/секретами через secrets, старые коды остаются до перевыпуска. Не хранить OLD_PEPPERS в vars.
- Dashboard Workers/D1: ежедневно requests, CPU, errors, D1 read/write rows/size, latency p95/p99. Проверять 429/503. Free — квоты без SLA. На выдачу несколько строк и индексов, challenge, GC и CAS. Перед масштабированием измерить реальный staging и запас. Не включать платные ресурсы автоматически.
- Cron каждые 5 минут очищает до 1000 просроченных challenges/idempotency/аудит старше 180 дней. Логи без тел запросов, ключей, IP. Настроить уведомления о квотах/ошибках. Rate-limit короткоживущий по хешу IP+маршрут, перед D1, не глобальная гарантия от DDoS.
- Срок хранения email и истории определить политикой данных. Регулярный зашифрованный экспорт (например ежедневно) и после существенных изменений прав. Проверить синтаксис актуальной версии wrangler d1 export --help. Пример:
    npx wrangler d1 export DB --remote --config .deploy/staging/public.json --output staging-backup.sql
  Экспорт содержит данные покупателей, не отправлять в чат/Git. Проверять восстановление в отдельной DB. Цель RPO ≤24 ч, RTO ≤2 ч для пилота — не измеренная гарантия. Независимо сохранять историю отзыва/переноса и max seq. После отката D1 закрыть публичные выдачи (убрать lease secret либо поставить несовпадающий signing pin), сверить revisions/epoch/seq/ретайр/места, восстановить только актуальные данные. Если последовательность потеряна — переактивация затронутых клиентов с новым activation id и согласованный план миграции. Не сбрасывать seq вручную.
- При упавшем deploy вернуть совместимую Worker-версию только если pin и ключ совпадают. При смене ключей использовать новое подписанное поколение. Доступность API обязательна для новых запусков актуальной Windows-сборки. Текущие игровые сеансы продолжаются при сетевых сбоях.
- Production root нельзя заменить через обычный keyset. При компрометации root требуется новый доверенный релиз клиента.

## 6. Ротация
Каждые 60–75 дней проверить срок keyset (максимум 90 дней). Ротация не позднее чем за 7 суток до срока. Сделать резервную копию .deploy/staging, временно вернуть офлайн root:
    node scripts/renew-keyset.mjs staging renew
    # node scripts/renew-keyset.mjs staging rotate
    # node scripts/renew-keyset.mjs staging revoke lic-staging-01

Script создаёт новое поколение, прежние неотозванные ключи остаются до срока. Здесь используется короткое окно 503 при смене pin: это безопаснее устаревшей выдачи. При компрометации сначала остановить выдачу.
1. Проверить новую подписанную публикацию и список предыдущих ключей.
2. Развернуть публичный Worker с новым keyset, загрузить secret bulk при смене lease, затем атомарно применить новый pin-keyset.sql в D1 (команды из разделов 2–3). До совпадения config/secret/pin keyset/exchange возвращают 503, кеш клиентов остаётся действительным.
3. Проверить keyset и smoke, включая старые клиенты, учитывать 5 минут кеша.
4. Сохранить публичный client-public.json, убрать root private в офлайн-хранилище.

Не менять прежнее поколение и не переиспользовать kid. При компрометации lease уведомить клиентов, офлайн узнают на новом соединении или по истечению TTL.

## 7. Стоимость
https://developers.cloudflare.com/workers/platform/limits/
https://developers.cloudflare.com/d1/platform/pricing/
Поддомен workers.dev и Free дают бесплатный пилот в пределах квот. Коммерческие гарантии, домен, подпись Windows и хостинг дистрибутива отдельно.

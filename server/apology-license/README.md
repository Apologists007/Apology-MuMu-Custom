# Apology License Server v1

Сервер лицензирования и закрытая панель на Cloudflare Workers + D1. Оригинальный контракт Codex в docs. Исходники эмулятора не изменялись.

## Быстрый старт (Windows PowerShell)
Установить Node.js 22.19+ (поддерживаемый LTS), распаковать архив, открыть PowerShell в корне:
    npm ci
    npm run check
    npm test
    npm run local

Открыть http://127.0.0.1:8788/ — локальная русская админка, API http://127.0.0.1:8787/v1. В локальном режиме авторизация панели выключена исключительно на loopback, используется отдельная test-only точка входа. Не открывать порт в сеть. Данные в .local. Для новой тестовой БД переименовать .local при остановленном процессе.

Создать покупателя → открыть карточку → выдать лицензию с продуктами/правами → скопировать код. В другом PowerShell:
    node scripts/smoke-client.mjs local activate windows
    node scripts/smoke-client.mjs local refresh windows
    node scripts/smoke-client.mjs local activate android

CLI использует программные тестовые ключи, а не TPM/Android Keystore. Не распространять его пользователям и не использовать как release SDK. Ввод тестового кода виден в терминале.

## Структура
- src/public.ts — challenge, exchange, keyset, GC.
- src/crypto.ts, common.ts — стандартная криптография Web Crypto, строгий JSON, D1, HTTP.
- src/admin-api.ts, access.ts, admin.ts — отдельный Worker, Access JWT, роли, CSRF.
- admin/ — русская адаптивная панель, поиск и сортировка лицензий, выдача, просмотр и перевыпуск ключей, права и срок, устройства, блокировка, версии, аудит.
- migrations/ — SQL-модель. D1 batch защищён CAS по глобальной revision с CHECK; при конфликте транзакция откатывается. Это простой согласованный профиль для небольшого сервиса. При росте нагрузки проверить contention и расход квот.
- fixtures/v1/vectors.json — фиксированные векторы, время проверки fixed_time.
- scripts/ — сборка, локальный запуск, ключи на ПК владельца, ротация, smoke CLI, генераторы схем и векторов.
- openapi.yaml — JSON-синтаксис, допустимый YAML 1.2/OpenAPI 3.1; schemas содержит decision/keyset. Семантика и байтовые форматы — в исходном контракте.
- RUNBOOK.md — развертывание и сопровождение, TEST-REPORT.md — тесты и открытые риски, PROTOCOL-CHANGES.md — уточнения.

## Интеграция Codex
Передать архив/fixtures и оригинальный API v1. SDK использует точные aud, alg Ed25519, SEC1/P1363, 48 ч / 7 суток, отдельное Android-место. Для первого теста использовать test-only fixtures с виртуальными часами или реальный локальный API. Для staging достаточно публичных параметров .deploy/staging/client-public.json и тестового кода от владельца. Root private, lease private, pepper, токены Cloudflare не передавать AI и не включать в клиент.

После staging выполнить тесты Windows/TPM/Android, затем подключать модули. Сроки и протокол не менять самовольно. Архив не содержит credentials, реальных ключей клиентов и production секретов.

Примеры без секретов: examples/ (не deploy напрямую). Генератор setup создаёт рабочие конфиги. Версии и поля лицензий зависимостей: DEPENDENCIES.md. Проверки и незакрытые сценарии: TEST-REPORT.md.

## Раздача релизов

Примените миграцию D1 `0002_releases.sql` в среде релизов. Контракт установщика и
операторские команды находятся в [документации API](../../APOLOGY-DOWNLOAD-API.md) и
[инструкции раздачи](../../APOLOGY-RELEASE-DELIVERY.md).

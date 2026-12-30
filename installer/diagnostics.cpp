#include "setup.hpp"
#include "../release/components.hpp"
#include "internal.hpp"
#include <objbase.h>

namespace setup {
namespace {
using Json = apology::components::Json;
constexpr auto module_name = "ApologyModules/Diagnostics/Apology-Input-Diagnostics.cmd";

std::string bounded_file(HANDLE file, Count limit)
{
    const auto size = length(file);
    require(size && size <= limit, L"Размер диагностического файла вне допустимого диапазона.");
    std::string result(static_cast<std::size_t>(size), '\0');
    read(file, result.data(), static_cast<DWORD>(size));
    return result;
}

std::wstring ps_string(const std::wstring& value)
{
    std::wstring escaped = L"'";
    for (const auto ch : value) {
        escaped += ch;
        if (ch == L'\'') escaped += ch;
    }
    return escaped + L"'";
}

fs::path new_report()
{
    GUID id{};
    wchar_t value[40]{};
    require(SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, value, static_cast<int>(std::size(value))),
        L"Не удалось создать имя диагностического отчёта.");
    const auto dir = known(FOLDERID_LocalAppData) / L"Apology" / L"Diagnostics";
    directories(dir, true);
    return dir / (std::wstring(L"Apology-Input-") + value + L".json");
}

void run_probe(const fs::path& script, const fs::path& target, const fs::path& output, bool support)
{
    const auto powershell = known(FOLDERID_System) / L"WindowsPowerShell/v1.0/powershell.exe";
    const auto body = L"$env:APOLOGY_INPUT_DIAGNOSTICS=" + ps_string(script.wstring()) +
        L";$env:APOLOGY_INPUT_MANAGED_ROOT=" + ps_string(target.wstring()) +
        L";$env:APOLOGY_INPUT_MANAGED_REPORT=" + ps_string(output.wstring()) +
        L";$env:APOLOGY_INPUT_MODE=" + ps_string(support ? L"--support" : L"--managed") +
        L";$s=[IO.File]::ReadAllText($env:APOLOGY_INPUT_DIAGNOSTICS);$m='#'+' APOLOGY_INPUT_POWERSHELL';"
        L"& ([scriptblock]::Create($s.Substring($s.IndexOf($m)+$m.Length)))";
    const auto size = body.size() * sizeof(wchar_t);
    std::string encoded(sodium_base64_ENCODED_LEN(size, sodium_base64_VARIANT_ORIGINAL), '\0');
    sodium_bin2base64(encoded.data(), encoded.size(), reinterpret_cast<const unsigned char*>(body.data()),
        size, sodium_base64_VARIANT_ORIGINAL);
    encoded.resize(encoded.find('\0'));
    auto command = L"\"" + powershell.wstring() + L"\" -NoLogo -NoProfile -EncodedCommand " + wide(encoded);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION info{};
    require(CreateProcessW(powershell.c_str(), command.data(), nullptr, nullptr, FALSE,
        CREATE_NEW_CONSOLE | BELOW_NORMAL_PRIORITY_CLASS, nullptr, output.parent_path().c_str(), &startup, &info),
        L"Не удалось запустить проверенную диагностику.");
    CloseHandle(info.hThread);
    const Handle child(info.hProcess);
    if (WaitForSingleObject(child, 180000) != WAIT_OBJECT_0) {
        TerminateProcess(child, ERROR_TIMEOUT);
        throw Error{L"Время диагностического замера истекло."};
    }
    require(plain(output, false), L"Диагностика не создала отчёт.");
}

void notice(const std::wstring& message, UINT icon = MB_ICONINFORMATION)
{
    MessageBoxW(nullptr, message.c_str(), L"Диагностика Apology", MB_OK | icon);
}
}

int diagnostics(const fs::path& target)
{
    try {
        const Handle gate(CreateMutexW(nullptr, FALSE, L"Local\\Apology.Diagnostics"));
        const auto existing = GetLastError() == ERROR_ALREADY_EXISTS;
        require(gate.valid() && !existing, L"Диагностика уже открыта.");
        require(sodium_init() >= 0, L"Не удалось подготовить проверку подписи.");
        const auto relative = fs::u8path(module_name);
        const auto held = verify_diagnostic_script(target, relative);
        const auto script = target / relative;

        const auto mode = MessageBoxW(nullptr,
            L"Откройте Training и завершите игровой сеанс перед замером.\n\n"
            L"Да — проверить запрос поддержки.\nНет — собрать отчёт только на этом ПК.\nОтмена — закрыть.",
            L"Диагностика Apology", MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON3);
        if (mode != IDYES && mode != IDNO) return 0;
        std::string request;
        if (mode == IDYES) {
            const auto pending = Json::parse(diagnostic_request("pending", "-", {})).at("request");
            if (pending.is_null()) { notice(L"Активных запросов поддержки нет."); return 0; }
            request = apology::licensing::detail::id(pending.at("id"));
            const auto answer = MessageBoxW(nullptr,
                L"Поддержка просит проверить путь мыши до Android. Сбор запишет версии, статусы и счётчики. "
                L"Отправка потребует отдельного подтверждения.\n\nЗапустить замер?",
                L"Запрос поддержки Apology", MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON3);
            if (answer == IDNO) { diagnostic_request("decline", request, {}); return 0; }
            if (answer != IDYES) return 0;
            diagnostic_request("accept", request, {});
        }
        const auto output = new_report();
        run_probe(script, target, output, !request.empty());
        if (request.empty()) {
            notice(L"Локальный отчёт сохранён.\n" + output.wstring());
            return 0;
        }
        const auto payload = Json::parse(bounded_file(open_read(output), 8192));
        const auto review = L"Поддержка получит следующий отчёт.\n\n" + wide(payload.dump(2)) + L"\n\nОтправить?";
        if (MessageBoxW(nullptr, review.c_str(), L"Предпросмотр отчёта Apology",
                        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) != IDYES) return 0;
        diagnostic_request("upload", request, payload.dump());
        notice(L"Отчёт отправлен.");
        return 0;
    } catch (const Error& e) { notice(e.text, MB_ICONWARNING); }
      catch (...) { notice(L"Диагностику не удалось завершить. Проверьте установку или повторите позже.", MB_ICONWARNING); }
    return 1;
}
}

#include "setup.hpp"
#include "setup_config.hpp"
#include <gdiplus.h>
#include <dwmapi.h>
#include <commctrl.h>
#include <shlwapi.h>
#include <algorithm>
#include <iomanip>
#include <sstream>
#include <thread>

namespace setup {
#ifdef APOLOGY_SETUP_TESTS
void offline_tests(const fs::path&, const fs::path&, const fs::path&, const fs::path&);
void audit_zip(const fs::path&, const fs::path&, const fs::path&);
void offline_update(const fs::path&, const fs::path&, const std::string&, const fs::path&, const fs::path&);
void offline_components(const fs::path&, const fs::path&, const fs::path&, const fs::path&, const fs::path&, const fs::path&);
void offline_transfer(HANDLE, Count, const std::string&, const std::wstring&);
#endif
namespace {
constexpr COLORREF ink = RGB(243, 236, 240), muted = RGB(176, 165, 176), panel = RGB(21, 17, 24);
constexpr COLORREF field = RGB(33, 27, 37), line = RGB(61, 47, 61), accent = RGB(144, 49, 78);
constexpr COLORREF light_accent = RGB(231, 142, 166);
constexpr int width = 856, height = 520, change = WM_APP + 1, finished = WM_APP + 2;
constexpr WPARAM notices_command = 0x10;
constexpr UINT first_update_check = WM_APP + 3;
enum Id { key_box = 101, folder_box, browse_button, primary_button, second_button, mode_box, keep_box };
enum class Page { license, folder, progress, done, updates };

struct Image {
    IStream* stream = nullptr;
    std::unique_ptr<Gdiplus::Image> value;
    explicit Image(int id) {
        const auto module = GetModuleHandleW(nullptr);
        const auto resource = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
        if (resource) {
            stream = SHCreateMemStream(static_cast<const BYTE*>(LockResource(LoadResource(module, resource))), SizeofResource(module, resource));
            if (stream) value.reset(Gdiplus::Image::FromStream(stream));
        }
    }
    ~Image() { value.reset(); if (stream) stream->Release(); }
};

std::wstring control_text(HWND control)
{
    std::wstring value(GetWindowTextLengthW(control) + 1, L'\0');
    const int count = GetWindowTextW(control, value.data(), static_cast<int>(value.size()));
    value.resize(count);
    return value;
}

std::wstring units(double bytes)
{
    const wchar_t* suffix = L"МБ";
    double number = bytes / (1024 * 1024);
    if (number >= 1024) { number /= 1024; suffix = L"ГБ"; }
    else if (number < 1) { number *= 1024; suffix = L"КБ"; }
    std::wostringstream out;
    out << std::fixed << std::setprecision(number >= 10 ? 0 : 1) << number << L' ' << suffix;
    return out.str();
}

std::wstring eta(double seconds)
{
    if (seconds <= 0 || seconds >= 86400) return L"—";
    const auto count = static_cast<unsigned>(seconds + 0.5);
    return count >= 60 ? std::to_wstring(count / 60) + L" мин " + std::to_wstring(count % 60) + L" с" :
        std::to_wstring(count) + L" с";
}

struct Window {
    HWND window = nullptr, key = nullptr, folder = nullptr, browse = nullptr, primary = nullptr, second = nullptr,
        mode = nullptr, keep = nullptr;
    HFONT normal = nullptr, title = nullptr, brand = nullptr, label_font = nullptr;
    HBRUSH background = CreateSolidBrush(field);
    Image art{102}, logo{101};
    unsigned dpi = 96;
    Page page = Page::license;
    Mode action = Mode::install;
    Control control;
    std::thread worker;
    std::mutex mutex;
    Status latest;
    std::optional<Session> session;
    fs::path target;
    std::wstring error;
    std::string current_version, available_version;
    bool ota = false, no_update = false, repairing = false;
    bool busy = false, checking = false, forced_remove = false, lock_folder = false;
    std::optional<LocalPackage> local;
    double progress = 0;
    int pulse = 0;

    Window() {
        control.report = [this](Status next) {
            std::lock_guard guard(mutex);
            latest = std::move(next);
            PostMessageW(window, change, 0, 0);
        };
    }

    ~Window() {
        if (worker.joinable()) worker.join();
        DeleteObject(normal); DeleteObject(title); DeleteObject(brand); DeleteObject(label_font); DeleteObject(background);
    }

    int px(int value) const { return MulDiv(value, dpi, 96); }
    RECT rectangle(int x, int y, int w, int h) const { return {px(x), px(y), px(x + w), px(y + h)}; }

    void position(HWND child_window, int x, int y, int w, int h) const {
        SetWindowPos(child_window, nullptr, px(x), px(y), px(w), px(h), SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void scale() {
        DeleteObject(normal); DeleteObject(title); DeleteObject(brand); DeleteObject(label_font);
        const auto font = [this](int size, int weight, const wchar_t* family) {
            return CreateFontW(-px(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, family);
        };
        normal = font(16, FW_NORMAL, L"Segoe UI");
        title = font(34, FW_SEMIBOLD, L"Segoe UI");
        brand = font(34, FW_NORMAL, L"Georgia");
        label_font = font(13, FW_SEMIBOLD, L"Segoe UI");
        for (auto child : {key, folder, browse, primary, second, mode, keep})
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(normal), TRUE);
        position(key, 376, 223, 430, 34);
        position(folder, 376, 248, 324, 34);
        position(browse, 710, 245, 96, 38);
        position(mode, 376, 290, 430, 160);
        position(keep, 376, 335, 426, 30);
        position(second, 495, 431, 133, 45);
        position(primary, 642, 431, 164, 45);
    }

    HWND child(const wchar_t* type, const wchar_t* text, DWORD style, Id id, DWORD extended = 0) const {
        return CreateWindowExW(extended, type, text, WS_CHILD | WS_TABSTOP | style, 0, 0, 0, 0, window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
    }

    void initialise() {
        key = child(L"EDIT", L"", ES_AUTOHSCROLL | ES_PASSWORD, key_box, WS_EX_CLIENTEDGE);
        folder = child(L"EDIT", L"", ES_AUTOHSCROLL, folder_box, WS_EX_CLIENTEDGE);
        browse = child(L"BUTTON", L"Обзор", BS_OWNERDRAW, browse_button);
        primary = child(L"BUTTON", L"Продолжить", BS_OWNERDRAW, primary_button);
        second = child(L"BUTTON", L"Отмена", BS_OWNERDRAW, second_button);
        mode = child(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, mode_box);
        keep = child(L"BUTTON", L"Сохранить пользовательские данные", BS_AUTOCHECKBOX, keep_box);
        SendMessageW(key, EM_LIMITTEXT, 48, 0);
        SendMessageW(folder, EM_LIMITTEXT, 180, 0);
        SendMessageW(key, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"AP1-…"));
        SendMessageW(keep, BM_SETCHECK, BST_CHECKED, 0);
        for (const auto text : {L"Новая установка", L"Обновление", L"Восстановление", L"Удаление"})
            SendMessageW(mode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
        SendMessageW(mode, CB_SETCURSEL, static_cast<WPARAM>(action), 0);
        SetWindowTextW(folder, target.c_str());
        scale();
        DWORD dark = 1;
        DwmSetWindowAttribute(window, 20, &dark, sizeof(dark));
        const auto system = GetSystemMenu(window, FALSE);
        InsertMenuW(system, 0, MF_BYPOSITION | MF_STRING, notices_command, L"Лицензии компонентов");
        SetTimer(window, 1, 30, nullptr);
        controls();
        if (ota) PostMessageW(window, first_update_check, 0, 0);
    }

    void notices() const {
        std::string text;
        const auto module = GetModuleHandleW(nullptr);
        for (const int id : {103, 104}) {
            const auto resource = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
            if (!resource) continue;
            const auto data = static_cast<const char*>(LockResource(LoadResource(module, resource)));
            text.append(data, SizeofResource(module, resource));
            text.append("\n\n");
        }
        std::string lines;
        for (const char value : text) {
            if (value == '\r') continue;
            if (value == '\n') lines.push_back('\r');
            lines.push_back(value);
        }
        const auto edit = CreateWindowExW(WS_EX_TOOLWINDOW, L"EDIT", wide(lines).c_str(),
            WS_OVERLAPPEDWINDOW | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            CW_USEDEFAULT, CW_USEDEFAULT, px(690), px(530), window, nullptr, module, nullptr);
        if (edit) SendMessageW(edit, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    }

    Status snapshot() { std::lock_guard guard(mutex); return latest; }

    void controls() {
        const auto status = snapshot();
        const bool maintenance = page == Page::license && !forced_remove && !target.empty() &&
            (GetFileAttributesW((target / L".apology-setup" / L"installed").c_str()) != INVALID_FILE_ATTRIBUTES ||
             GetFileAttributesW((target / L"Apology.release").c_str()) != INVALID_FILE_ATTRIBUTES);
        const bool choosing = page == Page::folder;
        ShowWindow(key, page == Page::license && action != Mode::remove ? SW_SHOW : SW_HIDE);
        ShowWindow(mode, maintenance ? SW_SHOW : SW_HIDE);
        ShowWindow(folder, choosing ? SW_SHOW : SW_HIDE);
        ShowWindow(browse, choosing && !lock_folder ? SW_SHOW : SW_HIDE);
        ShowWindow(keep, choosing && action == Mode::remove ? SW_SHOW : SW_HIDE);
        EnableWindow(folder, !lock_folder);
        EnableWindow(mode, !busy);
        EnableWindow(key, !busy);
        ShowWindow(primary, !busy || status.can_pause ? SW_SHOW : SW_HIDE);
        EnableWindow(second, !busy || status.can_cancel);
        SetWindowTextW(primary, page == Page::license ? L"Продолжить" : page == Page::folder ?
            (action == Mode::remove ? L"Удалить" : L"Начать") : page == Page::done ?
            (action == Mode::remove || delivery_test ? L"Закрыть" : L"Запустить") :
            (control.paused ? L"Продолжить" : L"Пауза"));
        SetWindowTextW(second, page == Page::folder && !forced_remove ? L"Назад" : page == Page::done ? L"Закрыть" : L"Отмена");
        ShowWindow(second, page == Page::done && (action == Mode::remove || delivery_test) ? SW_HIDE : SW_SHOW);
        if (page == Page::updates) {
            SetWindowTextW(primary, session ? (repairing ? L"Восстановить" : L"Установить") : L"Проверить");
            SetWindowTextW(second, L"Закрыть");
        }
        InvalidateRect(window, nullptr, FALSE);
    }

    void text(HDC dc, const std::wstring& value, int x, int y, int w, int h, HFONT font,
              COLORREF colour, UINT flags = DT_SINGLELINE | DT_VCENTER) const {
        RECT rect = rectangle(x, y, w, h);
        SelectObject(dc, font);
        SetTextColor(dc, colour);
        SetBkMode(dc, TRANSPARENT);
        DrawTextW(dc, value.c_str(), -1, &rect, flags | DT_NOPREFIX);
    }

    void fill(HDC dc, RECT rect, COLORREF colour) const {
        const auto brush = CreateSolidBrush(colour);
        FillRect(dc, &rect, brush);
        DeleteObject(brush);
    }

    void rounded(HDC dc, RECT rect, COLORREF colour, COLORREF edge, int radius) const {
        const auto brush = CreateSolidBrush(colour);
        const auto pen = CreatePen(PS_SOLID, 1, edge);
        const auto old_brush = SelectObject(dc, brush);
        const auto old_pen = SelectObject(dc, pen);
        RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, px(radius), px(radius));
        SelectObject(dc, old_brush); SelectObject(dc, old_pen);
        DeleteObject(brush); DeleteObject(pen);
    }

    void paint(HDC dc) {
        const auto rect = rectangle(0, 0, width, height);
        fill(dc, rect, panel);
        fill(dc, rectangle(0, 0, 328, height), RGB(13, 10, 16));
        {
            Gdiplus::Graphics graphics(dc);
            graphics.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
            if (art.value) {
                const auto w = art.value->GetWidth(), h = art.value->GetHeight();
                const auto crop = static_cast<INT>(h * 328 / height);
                graphics.DrawImage(art.value.get(), Gdiplus::Rect(0, 0, px(328), px(height)),
                    (static_cast<INT>(w) - crop) / 2, 0, crop, static_cast<INT>(h), Gdiplus::UnitPixel);
            }
            Gdiplus::LinearGradientBrush veil(Gdiplus::Point(0, 0), Gdiplus::Point(0, px(height)),
                Gdiplus::Color(165, 15, 8, 16), Gdiplus::Color(246, 15, 8, 19));
            graphics.FillRectangle(&veil, 0, 0, px(328), px(height));
            if (logo.value) graphics.DrawImage(logo.value.get(), px(82), px(69), px(164), px(164));
        }
        fill(dc, rectangle(327, 0, 1, height), line);
        text(dc, L"APOLOGY", 24, 224, 280, 50, brand, ink, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        text(dc, ota ? L"Обновления для Windows" : action == Mode::remove ? L"Удаление Apology для Windows" :
            L"Установка Apology для Windows", 20, 279, 288, 24, label_font, muted, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
        const auto stage = page == Page::license ? 0 : page == Page::folder ? 1 : 2;
        const wchar_t* labels[] = {L"Лицензия", L"Размещение", L"Установка"};
        for (int i = 0; !ota && action != Mode::remove && i < 3; ++i) {
            const int y = 360 + i * 37;
            rounded(dc, rectangle(48, y + 7, 10, 10), i <= stage ? light_accent : line,
                i <= stage ? light_accent : line, 5);
            text(dc, labels[i], 73, y, 215, 24, i == stage ? normal : label_font, i == stage ? ink : muted);
        }
        const auto status = snapshot();
        std::wstring heading, detail;
        if (page == Page::license) {
            heading = action == Mode::remove ? L"Удаление Apology" : L"Активация Apology";
            detail = action == Mode::remove ? L"Выберите, какие данные сохранить после удаления." :
                L"Введите ключ Apology или продолжите с лицензией, уже привязанной к этому устройству.";
            if (action != Mode::remove) text(dc, L"Лицензионный ключ", 376, 187, 430, 27, label_font, ink);
        } else if (page == Page::folder) {
            heading = action == Mode::remove ? L"Удалить Apology?" : L"Папка установки";
            detail = action == Mode::remove ? L"Apology будет удалена из указанной папки." :
                L"При первой установке мастер также подготовит движок и необходимые компоненты Windows.";
            text(dc, L"Путь к Apology", 376, 212, 430, 27, label_font, ink);
        } else if (page == Page::updates) {
            heading = L"Обновления Apology";
            const auto current = current_version.empty() ? L"—" : wide(current_version);
            const auto available = available_version.empty() ? L"—" : wide(available_version);
            text(dc, L"Текущая версия    " + current, 376, 214, 430, 27, normal, ink);
            text(dc, L"Доступная версия    " + available, 376, 250, 430, 27, normal, ink);
            detail = session ? L"Закройте эмулятор перед установкой обновления." :
                no_update ? L"Целостность подтверждена. Обновлений нет." : L"Проверьте целостность и наличие обновлений.";
        } else if (page == Page::progress) {
            heading = status.title.empty() ? L"Подготовка" : status.title;
            detail = status.detail;
            rounded(dc, rectangle(376, 218, 430, 9), field, field, 7);
            if (status.total) {
                rounded(dc, rectangle(376, 218, static_cast<int>(430 * progress), 9), light_accent, light_accent, 7);
                text(dc, std::to_wstring(status.received * 100 / status.total) + L"%", 376, 241, 430, 25, normal, ink);
                if (status.can_cancel) text(dc, units(static_cast<double>(status.received)) + L" из " + units(static_cast<double>(status.total)), 376, 274, 430, 25, normal, muted);
                if (status.can_cancel) text(dc, (status.speed > 0 ? units(status.speed) + L"/с" : L"—") + L"   ·   Осталось " +
                    eta(status.speed > 0 ? static_cast<double>(status.total - status.received) / status.speed : 0),
                    376, 303, 430, 25, normal, muted);
            } else if (busy && !control.paused) {
                rounded(dc, rectangle(376 + pulse, 218, 60, 9), light_accent, light_accent, 7);
            }
        } else {
            heading = action == Mode::remove ? L"Apology удалена" : delivery_test ? L"Архив проверен" : L"Apology готова";
            detail = action == Mode::remove ? L"Удаление завершено." : delivery_test ? L"Размер, подпись и SHA-256 тестового выпуска проверены." :
                L"Apology установлена. Откройте её сейчас или через меню «Пуск».";
        }
        if (ota && page == Page::done) detail = L"Установлена версия " + wide(current_version) + L".";
        text(dc, heading, 376, 65, 430, 64, title, ink, DT_WORD_ELLIPSIS | DT_SINGLELINE | DT_VCENTER);
        text(dc, detail, 376, 138, 430, 55, normal, muted, DT_WORDBREAK);
        if (!error.empty()) text(dc, error, 376, 370, 430, 60, normal, light_accent, DT_WORDBREAK);
        fill(dc, rectangle(376, 416, 430, 1), line);
    }

    void button(const DRAWITEMSTRUCT& item) const {
        const bool main = item.CtlID == primary_button;
        const auto colour = item.itemState & ODS_DISABLED ? field : main ?
            (item.itemState & ODS_SELECTED ? RGB(109, 38, 63) : accent) : field;
        rounded(item.hDC, item.rcItem, colour, item.itemState & ODS_FOCUS ? light_accent : line, 9);
        auto rect = item.rcItem;
        const auto text = control_text(item.hwndItem);
        SelectObject(item.hDC, label_font);
        SetTextColor(item.hDC, item.itemState & ODS_DISABLED ? muted : ink);
        SetBkMode(item.hDC, TRANSPARENT);
        DrawTextW(item.hDC, text.c_str(), -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
    }

#ifdef APOLOGY_SETUP_TESTS
    void render(const fs::path& output, bool transfer) {
        scale();
        if (transfer) {
            page = Page::progress;
            latest = {L"Загружаем Apology", L"Версия 102.0.0", 635 * 1024 * 1024, 1150 * 1024 * 1024, 16 * 1024 * 1024, true};
            progress = 0.552;
        }
        Gdiplus::Bitmap bitmap(width, height, PixelFormat32bppRGB);
        Gdiplus::Graphics canvas(&bitmap);
        const auto dc = canvas.GetHDC();
        paint(dc);
        if (!transfer) {
            rounded(dc, rectangle(376, 223, 430, 36), field, line, 7);
            text(dc, L"AP1-…", 389, 223, 390, 36, normal, muted);
        }
        rounded(dc, rectangle(495, 431, 133, 45), field, line, 9);
        rounded(dc, rectangle(642, 431, 164, 45), accent, accent, 9);
        text(dc, L"Отмена", 495, 431, 133, 45, label_font, ink, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        text(dc, transfer ? L"Пауза" : L"Продолжить", 642, 431, 164, 45, label_font, ink, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        canvas.ReleaseHDC(dc);
        const CLSID png{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
        require(bitmap.Save(output.c_str(), &png) == Gdiplus::Ok, L"Не удалось сохранить изображение интерфейса.");
    }
#endif

    void choose() {
        IFileOpenDialog* raw = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&raw)))) return;
        const auto release = [](IFileOpenDialog* dialog) { dialog->Release(); };
        const std::unique_ptr<IFileOpenDialog, decltype(release)> dialog(raw, release);
        dialog->SetTitle(L"Папка установки Apology");
        dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        if (FAILED(dialog->Show(window))) return;
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR value = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &value))) {
                SetWindowTextW(folder, value);
                CoTaskMemFree(value);
            }
            item->Release();
        }
    }

    void start(bool activation, std::optional<std::string> supplied = std::nullopt) {
        if (action != Mode::remove) {
            HANDLE raw = nullptr;
            require(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw) != FALSE, L"Не удалось определить пользователя Windows.");
            const Handle token(raw);
            TOKEN_ELEVATION_TYPE elevation{};
            DWORD size = 0;
            require(GetTokenInformation(token, TokenElevationType, &elevation, sizeof(elevation), &size) &&
                elevation != TokenElevationTypeFull, L"Откройте ApologySetup обычным способом. Мастер сам запросит права для установки драйвера.");
        }
        if (worker.joinable()) worker.join();
        control.cancelled = false;
        control.paused = false;
        error.clear();
        progress = 0;
        busy = true;
        checking = activation;
        page = Page::progress;
        control.report({L"Подготовка", L"Проверяем необходимые условия."});
        controls();
        const bool retain = SendMessageW(keep, BM_GETCHECK, 0, 0) == BST_CHECKED;
        worker = std::thread([this, activation, retain, supplied = std::move(supplied)]() mutable {
            const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            std::wstring message;
            try {
                if (ota) {
                    if (activation) {
                        no_update = false;
                        session.reset();
                        available_version.clear();
                        current_version = recover_update(target, true);
                        repairing = !check_components(target, current_version, control);
                        auto client = license_client();
                        try {
                            session = authorize(client, std::nullopt, control, current_version + (repairing ? "-repair" : "-ota"));
                            available_version = repairing ? current_version : update_version(session->release, current_version);
                        } catch (const NoUpdate&) { no_update = true; }
                        catch (...) { session.reset(); throw; }
                    } else {
                        if (repairing) apply_repair(target, *session, current_version, control);
                        else apply_update(target, *session, current_version, control);
                        current_version = available_version;
                        session.reset();
                    }
                } else if (activation) {
                    auto client = license_client();
                    if (local) activate_local_package(client, std::move(supplied), control);
                    else {
                        const auto existing = installed_version(target);
                        session = authorize(client, std::move(supplied), control,
                            action == Mode::repair && !existing.empty() ? existing : "0.0.0-full2");
                    }
                } else work(target, action, std::exchange(session, std::nullopt), retain, control, window, local);
            } catch (const Cancelled&) { message = L"Операция отменена."; }
            catch (const Error& problem) { message = problem.text; }
            catch (const std::exception&) { message = L"Не удалось завершить операцию. Проверьте доступ к папке и свободное место."; }
            if (SUCCEEDED(com)) CoUninitialize();
            auto result = new std::wstring(std::move(message));
            if (!PostMessageW(window, finished, 0, reinterpret_cast<LPARAM>(result))) delete result;
        });
    }

    void command(int id, int notification) {
        if (id == mode_box && notification == CBN_SELCHANGE) {
            action = static_cast<Mode>(SendMessageW(mode, CB_GETCURSEL, 0, 0));
            controls();
        }
        if (id == browse_button && notification == BN_CLICKED) choose();
        if (id == second_button && notification == BN_CLICKED) {
            if (busy) {
                if (snapshot().can_cancel) { control.cancelled = true; control.wake(); }
            } else if (page == Page::folder && !forced_remove) { page = Page::license; controls(); }
            else DestroyWindow(window);
        }
        if (id != primary_button || notification != BN_CLICKED) return;
        if (busy) {
            if (snapshot().can_pause) { control.paused = !control.paused; control.wake(); controls(); }
            return;
        }
        try {
            if (page == Page::updates) start(!session.has_value());
            else if (page == Page::license && action == Mode::remove) { page = Page::folder; controls(); }
            else if (page == Page::license) {
                auto value = utf8(control_text(key));
                SetWindowTextW(key, L"");
                start(true, value.empty() ? std::nullopt : std::optional<std::string>(std::move(value)));
            } else if (page == Page::folder) {
                target = fs::path(control_text(folder)).lexically_normal();
                while (target.has_relative_path() && !target.has_filename()) target = target.parent_path();
                start(false);
            } else if (page == Page::done) {
                if (action != Mode::remove && !delivery_test) launch(target);
                DestroyWindow(window);
            }
        } catch (const Error& failure) { error = failure.text; controls(); }
    }
};

LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM wp, LPARAM lp)
{
    auto view = reinterpret_cast<Window*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        view = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        view->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(view));
    }
    if (!view) return DefWindowProcW(window, message, wp, lp);
    switch (message) {
    case WM_CREATE: view->dpi = GetDpiForWindow(window); view->initialise(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_DPICHANGED: {
        view->dpi = HIWORD(wp);
        const auto& rect = *reinterpret_cast<RECT*>(lp);
        SetWindowPos(window, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, SWP_NOZORDER);
        view->scale(); return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const auto dc = BeginPaint(window, &paint);
        const auto memory = CreateCompatibleDC(dc);
        const auto bitmap = CreateCompatibleBitmap(dc, view->px(width), view->px(height));
        const auto previous = SelectObject(memory, bitmap);
        view->paint(memory);
        BitBlt(dc, 0, 0, view->px(width), view->px(height), memory, 0, 0, SRCCOPY);
        SelectObject(memory, previous); DeleteObject(bitmap); DeleteDC(memory);
        EndPaint(window, &paint); return 0;
    }
    case WM_DRAWITEM: view->button(*reinterpret_cast<DRAWITEMSTRUCT*>(lp)); return TRUE;
    case WM_CTLCOLOREDIT: case WM_CTLCOLORSTATIC: case WM_CTLCOLORLISTBOX:
        SetTextColor(reinterpret_cast<HDC>(wp), ink);
        SetBkColor(reinterpret_cast<HDC>(wp), field);
        return reinterpret_cast<LRESULT>(view->background);
    case WM_COMMAND: view->command(LOWORD(wp), HIWORD(wp)); return 0;
    case WM_SYSCOMMAND:
        if (wp == notices_command) { view->notices(); return 0; }
        break;
    case WM_CLOSE: view->command(second_button, BN_CLICKED); return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case first_update_check:
        try { view->start(true); }
        catch (const Error& failure) { view->error = failure.text; view->controls(); }
        return 0;
    case change: {
        MSG extra{};
        while (PeekMessageW(&extra, window, change, change, PM_REMOVE)) {}
        view->controls(); return 0;
    }
    case finished: {
        const std::unique_ptr<std::wstring> message_text(reinterpret_cast<std::wstring*>(lp));
        view->worker.join();
        view->busy = false;
        view->error = *message_text;
        if (view->ota) view->page = view->checking || !view->error.empty() ? Page::updates : Page::done;
        else view->page = view->checking ? (view->error.empty() ? Page::folder : Page::license) :
            (view->error.empty() ? Page::done : Page::folder);
        view->controls();
        SetFocus(view->page == Page::license ? view->key : view->primary);
        return 0;
    }
    case WM_TIMER:
        if (view->busy && view->page == Page::progress && !view->control.paused) {
            BOOL animate = TRUE;
            SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
            const auto status = view->snapshot();
            if (status.total) {
                const double ratio = static_cast<double>(status.received) / status.total;
                view->progress += (ratio - view->progress) * (animate ? 0.18 : 1.0);
            }
            if (animate) view->pulse = (view->pulse + 5) % 371;
            auto rect = view->rectangle(376, 218, 430, 12);
            InvalidateRect(window, &rect, FALSE);
        }
        return 0;
    }
    return DefWindowProcW(window, message, wp, lp);
}
}
}

namespace {
struct Graphics {
    ULONG_PTR token = 0;
    Graphics() {
        Gdiplus::GdiplusStartupInput input;
        setup::require(Gdiplus::GdiplusStartup(&token, &input, nullptr) == Gdiplus::Ok,
            L"Не удалось запустить графический интерфейс установщика.");
    }
    ~Graphics() { Gdiplus::GdiplusShutdown(token); }
};

int run_setup(HINSTANCE instance, int show)
{
    using namespace setup;
    int result = 1;
#if !defined(APOLOGY_UNINSTALLER) || defined(APOLOGY_SETUP_TESTS)
    int count = 0;
    const std::unique_ptr<wchar_t*, decltype(&LocalFree)> arguments(
        CommandLineToArgvW(GetCommandLineW(), &count), LocalFree);
    const auto args = arguments.get();
#endif
#ifndef APOLOGY_UNINSTALLER
    if (args && count == 2 && std::wstring_view(args[1]) == L"--check-updates") {
        try {
            if (_wcsicmp(self().filename().c_str(), L"ApologyUpdater.exe") != 0) return 1;
            const auto response = update_status(self().parent_path());
            DWORD written = 0;
            return WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), response.data(),
                static_cast<DWORD>(response.size()), &written, nullptr) && written == response.size() ? 0 : 1;
        } catch (const Error&) { return 1; }
        catch (const std::exception&) { return 1; }
    }
    if (args && count == 2 && std::wstring_view(args[1]) == L"--diagnostics" &&
        _wcsicmp(self().filename().c_str(), L"ApologyUpdater.exe") == 0)
        return diagnostics(self().parent_path());
    if (args && count == 3 && std::wstring_view(args[1]) == L"--install-factory-engine") {
        try { result = install_factory_engine(args[2]); }
        catch (const std::exception&) { result = 1; }
        catch (const Error&) { result = 1; }
        return result;
    }
    if (args && count == 3 && std::wstring_view(args[1]) == L"--install-pawnio") {
        try { result = install_pawnio(args[2]); }
        catch (const std::exception&) { result = 1; }
        catch (const Error&) { result = 1; }
        return result;
    }
    if (args && count == 2 && std::wstring_view(args[1]) == L"--remove-stock-shortcuts") {
        try { result = remove_factory_desktop_shortcut() ? 0 : 1; }
        catch (const Error&) { result = 1; }
        return result;
    }
#endif
#ifdef APOLOGY_SETUP_TESTS
    const auto test_error = [](const std::string& message) {
        DWORD written = 0;
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), message.data(), static_cast<DWORD>(message.size()), &written, nullptr);
    };
    if (args && count == 6 && std::wstring_view(args[1]) == L"--offline-transfer") {
        try {
            Handle part(CreateFileW(args[2], GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
            require(part.valid(), L"Unable to create test part file");
            offline_transfer(part, std::stoull(args[3]), utf8(args[4]), args[5]);
            result = 0;
        } catch (...) { result = 1; }
        return result;
    }
    if (args && count == 7 && std::wstring_view(args[1]) == L"--offline-ota") {
        try { offline_update(args[2], args[3], utf8(args[4]), args[5], args[6]); result = 0; }
        catch (const Error& e) { test_error(utf8(e.text)); }
        catch (const std::exception& e) { test_error(e.what()); }
        return result;
    }
    if (args && count == 8 && std::wstring_view(args[1]) == L"--offline-components") {
        try { offline_components(args[2], args[3], args[4], args[5], args[6], args[7]); result = 0; }
        catch (const Error& e) { test_error(utf8(e.text)); }
        catch (const std::exception& e) { test_error(e.what()); }
        return result;
    }
    if (args && count == 5 && std::wstring_view(args[1]) == L"--audit-zip") {
        try { audit_zip(args[2], args[3], args[4]); result = 0; }
        catch (const Error& e) { test_error(utf8(e.text)); }
        catch (const std::exception& e) { test_error(e.what()); }
        return result;
    }
    if (args && count == 6 && std::wstring_view(args[1]) == L"--offline-test") {
        try { offline_tests(args[2], args[3], args[4], args[5]); result = 0; }
        catch (const Error& e) { OutputDebugStringW(e.text.c_str()); result = 1; }
        return result;
    }
    if (args && count == 4 && std::wstring_view(args[1]) == L"--render") {
        const Graphics graphics;
        Window view;
    if (args && count == 4 && std::wstring_view(args[1]) == L"--local-package")
        view.local = LocalPackage{fs::absolute(args[2]), fs::absolute(args[3])};
        view.render(args[2], std::wstring_view(args[3]) == L"progress");
        return 0;
    }
#endif
#ifdef APOLOGY_UNINSTALLER
    const Graphics graphics;
    Window view;
    view.action = Mode::remove;
    view.page = Page::folder;
    view.forced_remove = true;
    view.target = registered_client();
    if (view.target.empty()) view.target = known(FOLDERID_LocalAppData) / L"Apology" / L"Client";
#else
    const auto bootstrap = _wcsicmp(self().filename().c_str(), L"ApologyBootstrap.exe") == 0;
    const bool boot_updates = bootstrap && count == 2 && std::wstring_view(args[1]) == L"--boot-ota";
    if (bootstrap && (count == 1 || boot_updates) && boot_client(boot_updates)) return 0;
    const Graphics graphics;
    Window view;
    if ((bootstrap && (count == 1 || boot_updates)) ||
        (args && (count == 2 || count == 3) && std::wstring_view(args[1]) == L"--ota")) {
        view.ota = true;
        view.page = Page::updates;
        view.action = Mode::update;
        view.target = count == 3 ? fs::absolute(args[2]) : self().parent_path();
    } else if (args && count == 3 && std::wstring_view(args[1]) == L"--remove") {
        view.action = Mode::remove; view.page = Page::folder; view.forced_remove = true;
        view.lock_folder = true; view.target = args[2];
    } else {
        view.target = registered_client();
        if (view.target.empty()) view.target = known(FOLDERID_LocalAppData) / L"Apology" / L"Client";
        if (!installed_version(view.target).empty()) view.action = Mode::update;
        else {
            const auto old = known(FOLDERID_ProgramData) / L"Apology" / L"Client";
            if (GetFileAttributesW((old / L"Apology.release").c_str()) != INVALID_FILE_ATTRIBUTES) {
                view.target = old; view.action = Mode::update;
            }
        }
    }
    if (args && count == 4 && std::wstring_view(args[1]) == L"--local-package")
        view.local = LocalPackage{fs::absolute(args[2]), fs::absolute(args[3])};
#endif
    const auto style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    const auto icon = LoadIconW(instance, MAKEINTRESOURCEW(100));
    const WNDCLASSW type{CS_HREDRAW | CS_VREDRAW, procedure, 0, 0, instance, icon,
        LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, L"ApologySetupWindow"};
    require(RegisterClassW(&type) != 0, L"Windows не удалось создать окно установщика.");
    const unsigned dpi = GetDpiForSystem();
    RECT size{0, 0, MulDiv(width, dpi, 96), MulDiv(height, dpi, 96)};
    AdjustWindowRectExForDpi(&size, style, FALSE, 0, dpi);
    RECT work_area{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work_area, 0);
    const int w = size.right - size.left, h = size.bottom - size.top;
    const auto window = CreateWindowExW(WS_EX_CONTROLPARENT, type.lpszClassName, view.ota ? L"Обновления Apology" :
        view.forced_remove ? L"Удаление Apology" : L"Установка Apology", style,
        (work_area.left + work_area.right - w) / 2, (work_area.top + work_area.bottom - h) / 2, w, h,
        nullptr, nullptr, instance, &view);
    require(window != nullptr, L"Windows не удалось открыть установщик.");
    ShowWindow(window, show);
    SetFocus(view.page == Page::license ? view.key : view.primary);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_KEYDOWN && message.wParam == VK_RETURN &&
            (GetFocus() == view.key || GetFocus() == view.folder)) view.command(primary_button, BN_CLICKED);
        else if (!IsDialogMessageW(window, &message)) { TranslateMessage(&message); DispatchMessageW(&message); }
    }
    result = static_cast<int>(message.wParam);
    return result;
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show)
{
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int result = 1;
    try { result = run_setup(instance, show); }
    catch (const setup::Error& failure) { MessageBoxW(nullptr, failure.text.c_str(), L"Установка Apology", MB_ICONERROR); }
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}

#pragma once

#include <Windows.h>
#include <cwchar>
#include <memory>

namespace apology_fg
{
    enum class status : LONG {
        waiting,
        inactive_window,
        overlay,
        unsupported_queue,
        unsupported_present,
        initialization_failed,
        waiting_image,
        active,
        native_at_refresh,
    };

    struct control
    {
        struct counters {
            DWORD original;
            DWORD generated;
            DWORD no_image;
            DWORD busy;
        };

        static constexpr size_t size = 7 * sizeof(LONG);

        static void name(wchar_t (&buffer)[64], DWORD pid)
        {
            swprintf_s(buffer, L"Local\\ApologyFrameGeneration.v3.%lu", pid);
        }

        explicit control(HANDLE mapping) :
            _mapping(mapping),
            _data(static_cast<volatile LONG *>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, size))) {}

        ~control()
        {
            if (_data)
                UnmapViewOfFile(const_cast<const LONG *>(_data));
            CloseHandle(_mapping);
        }

        control(const control &) = delete;
        control &operator=(const control &) = delete;

        bool valid() const { return _data != nullptr; }
        bool enabled() const { return InterlockedCompareExchange(_data, 0, 0) != 0; }
        void set_enabled(bool enabled) const { InterlockedExchange(_data, enabled ? 1 : 0); }
        void add_generated() const { InterlockedIncrement(_data + 1); }
        void add_original() const { InterlockedIncrement(_data + 3); }
        void add_no_image() const { InterlockedIncrement(_data + 4); }
        void add_busy() const { InterlockedIncrement(_data + 5); }
        counters totals() const
        {
            return {read(3), read(1), read(4), read(5)};
        }
        DWORD crosshair_radius() const { return read(6); }
        void set_crosshair_radius(DWORD pixels) const { InterlockedExchange(_data + 6, static_cast<LONG>(pixels)); }
        status state() const { return static_cast<status>(InterlockedCompareExchange(_data + 2, 0, 0)); }
        void set_status(status state) const
        {
            const LONG value = static_cast<LONG>(state);
            if (InterlockedCompareExchange(_data + 2, 0, 0) != value)
                InterlockedExchange(_data + 2, value);
        }

    private:
        DWORD read(size_t slot) const
        {
            return static_cast<DWORD>(InterlockedCompareExchange(_data + slot, 0, 0));
        }
        HANDLE _mapping;
        volatile LONG *_data;
    };

    inline std::unique_ptr<control> open_control(DWORD pid, bool create = false)
    {
        if (!pid)
            return nullptr;
        wchar_t name[64];
        control::name(name, pid);
        const HANDLE mapping = create ?
            CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, control::size, name) :
            OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
        if (!mapping)
            return nullptr;
        auto session = std::make_unique<control>(mapping);
        if (!session->valid())
            return nullptr;
        return session;
    }
}

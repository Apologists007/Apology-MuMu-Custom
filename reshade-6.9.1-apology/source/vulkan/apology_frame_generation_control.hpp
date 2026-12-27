#pragma once

#include <Windows.h>
#include <cwchar>
#include <memory>

namespace apology_fg
{
    enum class mode : LONG {
        off,
        automatic,
        smooth,
        low_latency,
        unlimited,
    };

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
        deadline,
        queue_busy,
    };

    struct control
    {
        struct counters {
            DWORD original;
            DWORD generated;
            DWORD no_image;
            DWORD busy;
            DWORD deadline;
            DWORD rejected;
            DWORD policy;
        };

        struct timing {
            DWORD gpu_us;
            DWORD original_interval_us;
            DWORD present_interval_us;
        };

        static constexpr size_t size = 14 * sizeof(LONG);

        static void name(wchar_t (&buffer)[64], DWORD pid)
        {
            swprintf_s(buffer, L"Local\\ApologyFrameGeneration.v5.%lu", pid);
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
        mode selected_mode() const
        {
            const auto value = static_cast<mode>(read(0));
            return value >= mode::off && value <= mode::unlimited ? value : mode::off;
        }
        bool enabled() const { return selected_mode() != mode::off; }
        void set_mode(mode value) const { InterlockedExchange(_data, static_cast<LONG>(value)); }
        void add_generated() const { InterlockedIncrement(_data + 1); }
        void add_original() const { InterlockedIncrement(_data + 3); }
        void add_no_image() const { InterlockedIncrement(_data + 4); }
        void add_busy() const { InterlockedIncrement(_data + 5); }
        DWORD source_limit() const { return read(7); }
        void set_source_limit(DWORD fps) const { write(7, fps); }
        void add_deadline() const { InterlockedIncrement(_data + 8); }
        void add_rejected() const { InterlockedIncrement(_data + 9); }
        void add_policy() const { InterlockedIncrement(_data + 10); }
        timing timings() const { return {read(11), read(12), read(13)}; }
        void set_gpu_us(DWORD us) const { write(11, us); }
        void set_original_interval_us(DWORD us) const { write(12, us); }
        void set_present_interval_us(DWORD us) const { write(13, us); }
        counters totals() const
        {
            return {read(3), read(1), read(4), read(5), read(8), read(9), read(10)};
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
        void write(size_t slot, DWORD value) const
        {
            InterlockedExchange(_data + slot, static_cast<LONG>(value));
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

#pragma once
#include <Windows.h>
#include <cwchar>

namespace apology_motion
{
	// One session per HD-Player. Independent of frame generation and the FX preset.
	class control
	{
	public:
		explicit control(DWORD pid, bool create = false)
		{
			if (!pid) return;
			wchar_t name[64];
			swprintf_s(name, L"Local\\ApologyMotionBlur.v1.%lu", pid);
			file = create ?
				CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 2 * sizeof(LONG), name) :
				OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
			if (file)
			{
				data = static_cast<LONG *>(MapViewOfFile(file, FILE_MAP_WRITE, 0, 0, 2 * sizeof(LONG)));
			}
		}
		~control()
		{
			if (data) UnmapViewOfFile(data);
			if (file) CloseHandle(file);
		}
		control(const control &) = delete;
		control &operator=(const control &) = delete;
		bool valid() const { return data != nullptr; }
		int level() const
		{
			const LONG value = data ? InterlockedCompareExchange(data, 0, 0) : 0;
			return value >= 0 && value <= 3 ? value : 0;
		}
		void set_level(int value) { if (data) InterlockedExchange(data, value); }
		bool failed() const { return data && InterlockedCompareExchange(data + 1, 0, 0) != 0; }
		void set_failed(bool value) { if (data) InterlockedExchange(data + 1, value); }
	private:
		HANDLE file = nullptr;
		LONG *data = nullptr;
	};
}

#pragma once
#include <Windows.h>
#include <cwchar>

namespace apology_motion
{
	enum mode { off, clear_motion, stable };
	struct settings
	{
		int graphics = off, blur = 0, strength = 15;
		bool blend = false;
		unsigned revision = 0;

		bool temporal() const { return graphics == stable && !blend; }
		int active_blur() const { return blend ? 0 : blur; }
		bool active() const { return graphics || blur || blend; }
	};

	// Atomic snapshot per player. A new mapping is zero-filled. The revision
	// also invalidates history if two toggles land between consecutive frames.
	class control
	{
	public:
		explicit control(DWORD pid, bool create = false)
		{
			if (!pid) return;
			wchar_t name[64];
			swprintf_s(name, L"Local\\ApologyMotionBlur.v2.%lu", pid);
			file = create ?
				CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, 2 * sizeof(LONG), name) :
				OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
			if (file)
				data = static_cast<LONG *>(MapViewOfFile(file, FILE_MAP_WRITE, 0, 0, 2 * sizeof(LONG)));
		}
		~control()
		{
			if (data) UnmapViewOfFile(data);
			if (file) CloseHandle(file);
		}
		control(const control &) = delete;
		control &operator=(const control &) = delete;
		bool valid() const { return data != nullptr; }
		settings read() const
		{
			const unsigned word = data ? InterlockedCompareExchange(data, 0, 0) : 0;
			settings s;
			s.blur = word & 3;
			s.graphics = (word >> 2) & 3;
			if (s.graphics > stable) s.graphics = off;
			s.blend = (word & 16) != 0;
			const int amount = (word >> 5) & 127;
			if (amount >= 1 && amount <= 90) s.strength = amount;
			s.revision = word >> 12;
			return s;
		}
		int level() const { return read().blur; }
		void set_level(int v) { update(3, v >= 0 && v <= 3 ? v : 0); }
		void set_graphics(int v) { update(12, v >= off && v <= stable ? v << 2 : 0); }
		void set_blend(bool v) { update(16, v ? 16 : 0); }
		void set_strength(int v) { if (v >= 1 && v <= 90) update(127 << 5, v << 5, false); }
		bool failed() const { return data && InterlockedCompareExchange(data + 1, 0, 0) != 0; }
		void set_failed(bool value) { if (data) InterlockedExchange(data + 1, value); }
	private:
		void update(unsigned mask, unsigned bits, bool invalidate = true)
		{
			if (!data) return;
			for (unsigned old = InterlockedCompareExchange(data, 0, 0); (old & mask) != bits;)
			{
				const unsigned word = ((old & ~mask) | bits) + (invalidate ? 4096u : 0u);
				const unsigned prior = InterlockedCompareExchange(data, word, old);
				if (prior == old) break;
				old = prior;
			}
		}
		HANDLE file = nullptr;
		LONG *data = nullptr;
	};
}

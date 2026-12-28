#include "Fury/Platform/BrandIcon.h"

#include <cstdlib>
#include <vector>

#include "Fury/Macros.h"
#include "stb_image.h"

#include "Fury/BrandingData.h"

#if PLATFORM_WINDOWS
	#include <windows.h>
#endif

#if PLATFORM_MACOS
namespace fury
{
	void furySetMacOSDockIcon(const unsigned char* data, unsigned long size);
}
#endif

namespace fury
{
	namespace
	{
		struct DecodedIcon
		{
			std::vector<unsigned char> pixels;
			int width = 0;
			int height = 0;
			bool decoded = false;
		};

		BrandIconPixels Decode(const unsigned char* png, size_t size, DecodedIcon& cache)
		{
			if (!cache.decoded)
			{
				cache.decoded = true;
				unsigned char* rgba = stbi_load_from_memory(png, static_cast<int>(size), &cache.width, &cache.height, nullptr, 4);
				if (rgba != nullptr && cache.width > 0 && cache.height > 0)
				{
					const size_t count = static_cast<size_t>(cache.width) * static_cast<size_t>(cache.height) * 4;
					cache.pixels.assign(rgba, rgba + count);
				}
				if (rgba != nullptr)
					stbi_image_free(rgba);
			}
			BrandIconPixels out;
			if (!cache.pixels.empty())
			{
				out.Data = cache.pixels.data();
				out.Width = static_cast<unsigned int>(cache.width);
				out.Height = static_cast<unsigned int>(cache.height);
			}
			return out;
		}
	}

	BrandIconPixels GetBrandIconPixels()
	{
		static DecodedIcon cache;
		return Decode(branding::kBrandIconPng, sizeof(branding::kBrandIconPng), cache);
	}

	BrandIconPixels GetSmallBrandIconPixels(int size)
	{
		struct Frame
		{
			int size;
			const unsigned char* png;
			size_t bytes;
		};
		static const Frame frames[] = {
			{ 16, branding::kBrandIcon16Png, sizeof(branding::kBrandIcon16Png) },
			{ 24, branding::kBrandIcon24Png, sizeof(branding::kBrandIcon24Png) },
			{ 32, branding::kBrandIcon32Png, sizeof(branding::kBrandIcon32Png) },
			{ 48, branding::kBrandIcon48Png, sizeof(branding::kBrandIcon48Png) }
		};
		static DecodedIcon caches[sizeof(frames) / sizeof(frames[0])];

		int best = 0;
		for (int i = 1; i < static_cast<int>(sizeof(frames) / sizeof(frames[0])); ++i)
			if (std::abs(frames[i].size - size) < std::abs(frames[best].size - size))
				best = i;
		return Decode(frames[best].png, frames[best].bytes, caches[best]);
	}

	void ApplyMacOSDockBrandIcon()
	{
#if PLATFORM_MACOS
		static bool applied = false;
		if (applied) return;
		applied = true;
		furySetMacOSDockIcon(branding::kBrandIconPng, static_cast<unsigned long>(sizeof(branding::kBrandIconPng)));
#endif
	}

#if PLATFORM_WINDOWS
	void ApplyWin32BrandIcon(void* hwnd)
	{
		HWND window = static_cast<HWND>(hwnd);
		if (window == nullptr) return;

		auto createIcon = [](int size) -> HICON {
			const BrandIconPixels icon = GetSmallBrandIconPixels(size);
			if (icon.Data == nullptr) return nullptr;
			// Windows wants BGRA pixels: swap red and blue channels.
			std::vector<unsigned char> bgra(icon.Data, icon.Data + static_cast<size_t>(icon.Width) * icon.Height * 4);
			for (size_t i = 0; i < bgra.size(); i += 4)
				std::swap(bgra[i], bgra[i + 2]);
			return CreateIcon(GetModuleHandleW(nullptr), static_cast<int>(icon.Width), static_cast<int>(icon.Height),
				1, 32, nullptr, bgra.data());
		};

		static HICON small = createIcon(GetSystemMetrics(SM_CXSMICON));
		static HICON large = createIcon(GetSystemMetrics(SM_CXICON));
		if (small != nullptr)
			SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(small));
		if (large != nullptr)
			SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(large));
	}
#endif
}

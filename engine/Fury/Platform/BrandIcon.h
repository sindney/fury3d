#ifndef _FURY_PLATFORM_BRAND_ICON_H_
#define _FURY_PLATFORM_BRAND_ICON_H_

#include "Fury/Macros.h"

namespace fury
{
	struct BrandIconPixels
	{
		const unsigned char* Data = nullptr;
		unsigned int Width = 0;
		unsigned int Height = 0;
	};

	BrandIconPixels GetBrandIconPixels();

	// Small-size cut of the brand icon, nearest frame to `size` pixels.
	BrandIconPixels GetSmallBrandIconPixels(int size);

	void ApplyMacOSDockBrandIcon();

#if PLATFORM_WINDOWS
	// Sets the window's small (title bar) and big (taskbar) icons to
	// the small-size cut. The icons live for the rest of the process.
	void ApplyWin32BrandIcon(void* hwnd);
#endif
}

#endif // _FURY_PLATFORM_BRAND_ICON_H_

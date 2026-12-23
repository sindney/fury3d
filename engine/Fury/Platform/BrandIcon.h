#ifndef _FURY_PLATFORM_BRAND_ICON_H_
#define _FURY_PLATFORM_BRAND_ICON_H_

namespace fury
{
	struct BrandIconPixels
	{
		const unsigned char* Data = nullptr;
		unsigned int Width = 0;
		unsigned int Height = 0;
	};

	BrandIconPixels GetBrandIconPixels();
	void ApplyMacOSDockBrandIcon();
}

#endif // _FURY_PLATFORM_BRAND_ICON_H_

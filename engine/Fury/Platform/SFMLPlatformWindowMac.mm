#import <AppKit/AppKit.h>

namespace fury
{
	void* furySFMLGetNativeView(void* window)
	{
		NSWindow* native = (__bridge NSWindow*)window;
		return (__bridge void*)native.contentView;
	}
}

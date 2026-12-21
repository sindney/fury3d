#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>

#include "Fury/RHI/Metal/MetalWindowBridge.h"

namespace fury
{
	void* MetalAttachLayer(const NativeWindowDesc& window)
	{
		if (window.Type != NativeWindowType::Cocoa)
			return nullptr;

		@autoreleasepool {
			if (window.Layer != nullptr)
				return (void*)CFBridgingRetain((__bridge id)window.Layer);

			NSView* content = (__bridge NSView*)window.View;
			if (content == nil)
				return nullptr;

			NSView* metalView = [[NSView alloc] initWithFrame:content.bounds];
			metalView.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
			[content addSubview:metalView];
			[metalView release];

			CAMetalLayer* layer = [CAMetalLayer layer];
			layer.contentsScale = 1.0;
			[metalView setWantsLayer:YES];
			[metalView setLayer:layer];
			return (void*)CFBridgingRetain(layer);
		}
	}
}

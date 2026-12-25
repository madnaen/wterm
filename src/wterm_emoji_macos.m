// Tiny CoreText color emoji renderer for wterm on macOS (Apple Color Emoji)
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>
#import <CoreFoundation/CoreFoundation.h>
#include <stdlib.h>
#include <string.h>

static CTFontRef g_emoji_font = NULL;
static int g_emoji_font_size = 0;

// Renders a single UTF-8 emoji string into a newly malloc'd RGBA8888 buffer (size x size).
unsigned char *wterm_render_emoji_rgba(const char *utf8, int size) {
    if (!utf8 || !*utf8 || size <= 0) return NULL;
    CFStringRef str = CFStringCreateWithCString(NULL, utf8, kCFStringEncodingUTF8);
    if (!str) return NULL;

    if (!g_emoji_font || g_emoji_font_size != size) {
        if (g_emoji_font) CFRelease(g_emoji_font);
        g_emoji_font = CTFontCreateWithName(CFSTR("Apple Color Emoji"), (CGFloat)(size * 0.85), NULL);
        g_emoji_font_size = size;
    }
    CFStringRef keys[] = { kCTFontAttributeName };
    CFTypeRef vals[] = { g_emoji_font };
    CFDictionaryRef attrs = CFDictionaryCreate(NULL, (const void **)keys, (const void **)vals, 1,
                                               &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
    CFAttributedStringRef attrStr = CFAttributedStringCreate(NULL, str, attrs);
    CTLineRef line = CTLineCreateWithAttributedString(attrStr);

    size_t bytes = (size_t)size * (size_t)size * 4;
    unsigned char *buf = (unsigned char *)calloc(1, bytes);
    if (buf) {
        CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
        CGContextRef ctx = CGBitmapContextCreate(buf, (size_t)size, (size_t)size, 8, (size_t)size * 4,
                                                 cs, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
        if (ctx) {
            CGContextSetTextPosition(ctx, 0, (CGFloat)size * 0.15);
            CTLineDraw(line, ctx);
            CGContextRelease(ctx);
        }
        CGColorSpaceRelease(cs);
    }

    CFRelease(line);
    CFRelease(attrStr);
    CFRelease(attrs);
    CFRelease(str);
    return buf;
}

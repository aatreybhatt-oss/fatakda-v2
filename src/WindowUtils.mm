#include "WindowUtils.h"

#define GLFW_EXPOSE_NATIVE_COCOA
#define GLFW_EXPOSE_NATIVE_NSGL
#include <GLFW/glfw3native.h>
#import <Cocoa/Cocoa.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreText/CoreText.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <vector>

namespace {
int64_t steadyNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}
} // namespace

// Objective-C selector-based notification target so Cocoa never invokes a block
// capturing C++ lambda stack references after attach() returns.
@interface FatakdaFullscreenObserver : NSObject {
@public
    std::atomic<bool>* inTransition;
    std::atomic<int64_t>* transitionStartMs;
    std::atomic<bool>* needsContextUpdate;
}
- (void)handleWillTransition:(NSNotification*)note;
- (void)handleDidTransition:(NSNotification*)note;
@end

@implementation FatakdaFullscreenObserver

- (void)handleWillTransition:(NSNotification*)note {
    (void)note;
    if (transitionStartMs) {
        transitionStartMs->store(steadyNowMs(), std::memory_order_relaxed);
    }
    if (inTransition) {
        inTransition->store(true, std::memory_order_release);
    }
}

- (void)handleDidTransition:(NSNotification*)note {
    (void)note;
    if (inTransition) {
        inTransition->store(false, std::memory_order_release);
    }
    if (needsContextUpdate) {
        needsContextUpdate->store(true, std::memory_order_release);
    }
}

@end

struct WindowMonitor::Impl {
    mutable std::atomic<bool> inFullscreenTransition{false};
    std::atomic<int64_t> transitionStartMs{0};
    std::atomic<bool> needsContextUpdate{false};
    FatakdaFullscreenObserver* observer = nil;
    id activityToken = nil;

    void clearObservers() {
        if (observer) {
            observer->inTransition = nullptr;
            observer->transitionStartMs = nullptr;
            observer->needsContextUpdate = nullptr;
            [[NSNotificationCenter defaultCenter] removeObserver:observer];
            observer = nil;
        }
    }

    void endActivity() {
        if (activityToken) {
            [[NSProcessInfo processInfo] endActivity:activityToken];
            activityToken = nil;
        }
    }
};

WindowMonitor::WindowMonitor()
    : m_impl(std::make_unique<Impl>()) {}

WindowMonitor::~WindowMonitor() {
    detach();
}

void WindowMonitor::attach(GLFWwindow* visualWindow) {
    if (!visualWindow) {
        detach();
        return;
    }
    @autoreleasepool {
        NSWindow* nsWin = glfwGetCocoaWindow(visualWindow);
        attachToObject((__bridge void*)nsWin, true);
    }
}

void WindowMonitor::attachToObject(void* nsObject, bool enableActivity) {
    detach();

    @autoreleasepool {
        if (enableActivity) {
            // Prevent macOS App Nap / timer coalescing from throttling the visualizer loop
            m_impl->activityToken = [[NSProcessInfo processInfo]
                beginActivityWithOptions:NSActivityUserInteractive
                                  reason:@"Real-time audio-reactive OpenGL synthesis"];
        }

        id targetObj = (__bridge id)nsObject;
        if (!targetObj) return;

        FatakdaFullscreenObserver* obs = [[FatakdaFullscreenObserver alloc] init];
        obs->inTransition = &m_impl->inFullscreenTransition;
        obs->transitionStartMs = &m_impl->transitionStartMs;
        obs->needsContextUpdate = &m_impl->needsContextUpdate;
        m_impl->observer = obs;

        NSNotificationCenter* nc = [NSNotificationCenter defaultCenter];
        [nc addObserver:obs
               selector:@selector(handleWillTransition:)
                   name:NSWindowWillEnterFullScreenNotification
                 object:targetObj];
        [nc addObserver:obs
               selector:@selector(handleDidTransition:)
                   name:NSWindowDidEnterFullScreenNotification
                 object:targetObj];
        [nc addObserver:obs
               selector:@selector(handleWillTransition:)
                   name:NSWindowWillExitFullScreenNotification
                 object:targetObj];
        [nc addObserver:obs
               selector:@selector(handleDidTransition:)
                   name:NSWindowDidExitFullScreenNotification
                 object:targetObj];
    }
}

void WindowMonitor::detach() {
    if (!m_impl) return;
    @autoreleasepool {
        m_impl->clearObservers();
        m_impl->endActivity();
        m_impl->inFullscreenTransition.store(false, std::memory_order_relaxed);
        m_impl->transitionStartMs.store(0, std::memory_order_relaxed);
        m_impl->needsContextUpdate.store(false, std::memory_order_relaxed);
    }
}

bool WindowMonitor::isVisualInFullscreenTransition() const {
    if (!m_impl || !m_impl->inFullscreenTransition.load(std::memory_order_acquire)) {
        return false;
    }
    constexpr int64_t kTransitionSafetyTimeoutMs = 2500;
    int64_t startMs = m_impl->transitionStartMs.load(std::memory_order_relaxed);
    if (startMs > 0 && (steadyNowMs() - startMs) >= kTransitionSafetyTimeoutMs) {
        m_impl->inFullscreenTransition.store(false, std::memory_order_relaxed);
        m_impl->needsContextUpdate.store(true, std::memory_order_release);
        return false;
    }
    return true;
}

bool WindowMonitor::consumeNeedsContextUpdate() {
    if (!m_impl) return false;
    return m_impl->needsContextUpdate.exchange(false, std::memory_order_acq_rel);
}

bool WindowMonitor::initGLContext() {
    return true;
}

void WindowMonitor::updateOpenGLContext(GLFWwindow* window) {
    if (!window) return;
    @autoreleasepool {
        NSOpenGLContext* glCtx = glfwGetNSGLContext(window);
        if (glCtx) {
            [glCtx update];
        }
        NSWindow* nsWin = glfwGetCocoaWindow(window);
        if (nsWin) {
            [nsWin setViewsNeedDisplay:YES];
            if (nsWin.contentView) {
                [nsWin.contentView setNeedsDisplay:YES];
            }
        }
    }
}

void WindowMonitor::disableFullscreen(GLFWwindow* window) {
    if (!window) return;
    @autoreleasepool {
        NSWindow* nsWin = glfwGetCocoaWindow(window);
        if (!nsWin) return;

        NSWindowCollectionBehavior behavior = nsWin.collectionBehavior;
        behavior &= ~(NSWindowCollectionBehaviorFullScreenPrimary |
                      NSWindowCollectionBehaviorFullScreenAuxiliary |
                      NSWindowCollectionBehaviorFullScreenAllowsTiling);
        behavior |= (NSWindowCollectionBehaviorFullScreenNone |
                     NSWindowCollectionBehaviorFullScreenDisallowsTiling);
        nsWin.collectionBehavior = behavior;

        NSButton* zoomBtn = [nsWin standardWindowButton:NSWindowZoomButton];
        if (zoomBtn) {
            zoomBtn.enabled = NO;
        }
    }
}

bool WindowMonitor::isWindowOccluded(GLFWwindow* window) {
    if (!window) return true;
    if (glfwGetWindowAttrib(window, GLFW_VISIBLE) != GLFW_TRUE ||
        glfwGetWindowAttrib(window, GLFW_ICONIFIED) == GLFW_TRUE) {
        return true;
    }
    @autoreleasepool {
        NSWindow* nsWin = glfwGetCocoaWindow(window);
        if (!nsWin) return false;
        return (nsWin.occlusionState & NSWindowOcclusionStateVisible) == 0;
    }
}

float WindowMonitor::backingScaleFactor(GLFWwindow* window) {
    if (!window) return 1.0f;
    @autoreleasepool {
        NSWindow* nsWin = glfwGetCocoaWindow(window);
        if (nsWin && nsWin.backingScaleFactor > 0.0) {
            return static_cast<float>(nsWin.backingScaleFactor);
        }
        if (NSScreen* screen = [NSScreen mainScreen]) {
            if (screen.backingScaleFactor > 0.0) {
                return static_cast<float>(screen.backingScaleFactor);
            }
        }
    }
    return 1.0f;
}

std::string WindowMonitor::resolveFontPath(const char* fileName) {
    if (!fileName || fileName[0] == '\0') return "";
    namespace fs = std::filesystem;
    std::error_code ec;

    @autoreleasepool {
        NSBundle* bundle = [NSBundle mainBundle];
        if (bundle && bundle.resourcePath) {
            fs::path bundleFont = fs::path(bundle.resourcePath.UTF8String) / "fonts" / fileName;
            if (fs::exists(bundleFont, ec) && fs::is_regular_file(bundleFont, ec)) {
                return bundleFont.string();
            }
        }
        if (bundle && bundle.executablePath) {
            fs::path execDir = fs::path(bundle.executablePath.UTF8String).parent_path();
            fs::path nearbyFont = execDir.parent_path() / "assets" / "fonts" / fileName;
            if (fs::exists(nearbyFont, ec) && fs::is_regular_file(nearbyFont, ec)) {
                return nearbyFont.string();
            }
        }
    }

    fs::path localFont = fs::path("assets") / "fonts" / fileName;
    if (fs::exists(localFont, ec) && fs::is_regular_file(localFont, ec)) {
        return localFont.string();
    }

    fs::path sysFont = fs::path("/Library/Fonts") / fileName;
    if (fs::exists(sysFont, ec) && fs::is_regular_file(sysFont, ec)) {
        return sysFont.string();
    }

    if (const char* home = std::getenv("HOME"); home && home[0] != '\0') {
        fs::path userFont = fs::path(home) / "Library" / "Fonts" / fileName;
        if (fs::exists(userFont, ec) && fs::is_regular_file(userFont, ec)) {
            return userFont.string();
        }
    }
    return "";
}

std::string WindowMonitor::pickFolderDialog(const std::string& initialDir) {
    @autoreleasepool {
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        [panel setCanChooseDirectories:YES];
        [panel setCanChooseFiles:NO];
        [panel setAllowsMultipleSelection:NO];
        [panel setPrompt:@"Select Folder"];
        if (!initialDir.empty()) {
            NSString* dirStr = [NSString stringWithUTF8String:initialDir.c_str()];
            if (dirStr) {
                [panel setDirectoryURL:[NSURL fileURLWithPath:dirStr]];
            }
        }
        NSModalResponse response = [panel runModal];
        if (response == NSModalResponseOK) {
            NSURL* url = [panel URL];
            if (url && [url path]) {
                return std::string([[url path] UTF8String]);
            }
        }
    }
    return "";
}

void WindowMonitor::revealFileInFinder(const std::string& path) {
    if (path.empty()) return;
    @autoreleasepool {
        NSString* nsPath = [NSString stringWithUTF8String:path.c_str()];
        if (!nsPath) return;
        NSURL* url = [NSURL fileURLWithPath:nsPath];
        if (!url) return;
        BOOL isDir = NO;
        if ([[NSFileManager defaultManager] fileExistsAtPath:nsPath isDirectory:&isDir] && isDir) {
            [[NSWorkspace sharedWorkspace] openURL:url];
        } else {
            [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[url]];
        }
    }
}

bool WindowMonitor::createWordmarkTexture(const std::string& utf8Text,
                                                 const std::string& fontPath,
                                                 float pointSize,
                                                 float scaleFactor,
                                                 uint8_t r,
                                                 uint8_t g,
                                                 uint8_t b,
                                                 GLuint& outTex,
                                                 int& outLogicalW,
                                                 int& outLogicalH) {
    outTex = 0;
    outLogicalW = 0;
    outLogicalH = 0;
    if (utf8Text.empty() || fontPath.empty() || pointSize <= 1.0f) return false;

    @autoreleasepool {
        CGDataProviderRef prov = CGDataProviderCreateWithFilename(fontPath.c_str());
        if (!prov) return false;
        CGFontRef cgFont = CGFontCreateWithDataProvider(prov);
        CGDataProviderRelease(prov);
        if (!cgFont) return false;

        const float scale = std::clamp(scaleFactor, 1.0f, 4.0f);
        CTFontRef ctFont = CTFontCreateWithGraphicsFont(cgFont, static_cast<CGFloat>(pointSize * scale), nullptr, nullptr);
        CGFontRelease(cgFont);
        if (!ctFont) return false;

        NSString* nsStr = [NSString stringWithUTF8String:utf8Text.c_str()];
        if (!nsStr) {
            CFRelease(ctFont);
            return false;
        }

        CGColorRef whiteColor = CGColorCreateGenericRGB(1.0, 1.0, 1.0, 1.0);
        NSDictionary* attrs = @{
            (__bridge NSString*)kCTFontAttributeName: (__bridge id)ctFont,
            (__bridge NSString*)kCTForegroundColorAttributeName: (__bridge id)whiteColor,
        };
        NSAttributedString* attrStr = [[NSAttributedString alloc] initWithString:nsStr attributes:attrs];
        CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)attrStr);
        CGRect bounds = CTLineGetBoundsWithOptions(line, kCTLineBoundsUseGlyphPathBounds);

        const int padPx = static_cast<int>(std::ceil(3.0f * scale));
        const int pixW = std::max(8, static_cast<int>(std::ceil(bounds.size.width)) + padPx * 2);
        const int pixH = std::max(8, static_cast<int>(std::ceil(bounds.size.height)) + padPx * 2);

        std::vector<uint8_t> rawBuf(static_cast<size_t>(pixW) * static_cast<size_t>(pixH) * 4u, 0);
        CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
        CGContextRef ctx = CGBitmapContextCreate(rawBuf.data(),
                                                 static_cast<size_t>(pixW),
                                                 static_cast<size_t>(pixH),
                                                 8,
                                                 static_cast<size_t>(pixW) * 4u,
                                                 cs,
                                                 kCGBitmapByteOrder32Big | kCGImageAlphaPremultipliedLast);
        if (!ctx) {
            CGColorSpaceRelease(cs);
            CFRelease(line);
            CGColorRelease(whiteColor);
            CFRelease(ctFont);
            return false;
        }

        CGContextSetAllowsAntialiasing(ctx, true);
        CGContextSetShouldAntialias(ctx, true);
        CGContextClearRect(ctx, CGRectMake(0, 0, pixW, pixH));

        const CGFloat drawX = static_cast<CGFloat>(padPx) - bounds.origin.x;
        const CGFloat drawY = static_cast<CGFloat>(padPx) - bounds.origin.y;
        CGContextSetTextPosition(ctx, drawX, drawY);
        CTLineDraw(line, ctx);
        CGContextFlush(ctx);

        // Convert premultiplied alpha coverage into un-premultiplied RGBA tinted with (r, g, b)
        std::vector<uint8_t> texBuf(rawBuf.size(), 0);
        for (size_t idx = 0; idx + 3 < rawBuf.size(); idx += 4) {
            uint8_t a = rawBuf[idx + 3];
            texBuf[idx + 0] = r;
            texBuf[idx + 1] = g;
            texBuf[idx + 2] = b;
            texBuf[idx + 3] = a;
        }

        GLuint tex = 0;
        glGenTextures(1, &tex);
        GLint prevTex = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        GLint prevUnpackAlign = 4;
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevUnpackAlign);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, pixW, pixH, 0, GL_RGBA, GL_UNSIGNED_BYTE, texBuf.data());
        glPixelStorei(GL_UNPACK_ALIGNMENT, prevUnpackAlign);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));

        CGContextRelease(ctx);
        CGColorSpaceRelease(cs);
        CFRelease(line);
        CGColorRelease(whiteColor);
        CFRelease(ctFont);

        outTex = tex;
        outLogicalW = std::max(1, static_cast<int>(std::ceil(static_cast<float>(pixW) / scale)));
        outLogicalH = std::max(1, static_cast<int>(std::ceil(static_cast<float>(pixH) / scale)));
        return (outTex != 0);
    }
}

bool WindowMonitor::saveCurrentFramebufferPng(const std::string& pngPath, int fbW, int fbH) {
    if (pngPath.empty() || fbW <= 0 || fbH <= 0) return false;
    @autoreleasepool {
        std::vector<uint8_t> bottomUp(static_cast<size_t>(fbW) * static_cast<size_t>(fbH) * 4u);
        std::vector<uint8_t> topDown(bottomUp.size());
        GLint prevPack = 4;
        glGetIntegerv(GL_PACK_ALIGNMENT, &prevPack);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, fbW, fbH, GL_RGBA, GL_UNSIGNED_BYTE, bottomUp.data());
        glPixelStorei(GL_PACK_ALIGNMENT, prevPack);

        const size_t rowBytes = static_cast<size_t>(fbW) * 4u;
        for (int y = 0; y < fbH; ++y) {
            const uint8_t* src = bottomUp.data() + static_cast<size_t>(fbH - 1 - y) * rowBytes;
            uint8_t* dst = topDown.data() + static_cast<size_t>(y) * rowBytes;
            std::memcpy(dst, src, rowBytes);
            for (int x = 0; x < fbW; ++x) {
                dst[static_cast<size_t>(x) * 4u + 3u] = 255;
            }
        }

        unsigned char* planes[1] = { topDown.data() };
        NSBitmapImageRep* rep = [[NSBitmapImageRep alloc]
            initWithBitmapDataPlanes:planes
                          pixelsWide:fbW
                          pixelsHigh:fbH
                       bitsPerSample:8
                     samplesPerPixel:4
                            hasAlpha:YES
                            isPlanar:NO
                      colorSpaceName:NSCalibratedRGBColorSpace
                        bitmapFormat:NSBitmapFormatAlphaNonpremultiplied
                         bytesPerRow:static_cast<NSInteger>(rowBytes)
                        bitsPerPixel:32];
        if (!rep) return false;
        NSData* pngData = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        if (!pngData) return false;
        NSString* pathStr = [NSString stringWithUTF8String:pngPath.c_str()];
        return [pngData writeToFile:pathStr atomically:YES] == YES;
    }
}

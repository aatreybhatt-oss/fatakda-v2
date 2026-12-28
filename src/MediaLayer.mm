#include "MediaLayer.h"

#import <Foundation/Foundation.h>
#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <ImageIO/ImageIO.h>
#import <CoreGraphics/CoreGraphics.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <memory>
#include <random>

namespace fs = std::filesystem;

static const char* kMediaVertexShader = R"(
#version 150
in vec2 inPos;
in vec2 inUV;
out vec2 vUV;

uniform vec2 uResolution;
uniform vec2 uMediaSize;
uniform vec2 uCenterOffset;
uniform float uScale;
uniform int uRotationDeg;

void main() {
    float canvasAspect = max(0.001, uResolution.x / max(1.0, uResolution.y));
    float mediaAspect  = max(0.001, uMediaSize.x / max(1.0, uMediaSize.y));

    vec2 fitHalf;
    if (mediaAspect > canvasAspect) {
        fitHalf = vec2(1.0, canvasAspect / mediaAspect);
    } else {
        fitHalf = vec2(mediaAspect / canvasAspect, 1.0);
    }

    vec2 ndc = uCenterOffset + inPos * fitHalf * uScale;
    gl_Position = vec4(ndc, 0.0, 1.0);

    vec2 centeredUV = inUV - 0.5;
    vec2 rotUV = centeredUV;
    if (uRotationDeg == 90) {
        rotUV = vec2(centeredUV.y, -centeredUV.x);
    } else if (uRotationDeg == 180) {
        rotUV = vec2(-centeredUV.x, -centeredUV.y);
    } else if (uRotationDeg == 270) {
        rotUV = vec2(-centeredUV.y, centeredUV.x);
    }
    vUV = rotUV + 0.5;
}
)";

static const char* kMediaFragmentShader = R"(
#version 150
in vec2 vUV;
out vec4 fragColor;

uniform sampler2D uTexture;
uniform float uOpacity;

void main() {
    vec4 tex = texture(uTexture, vUV);
    fragColor = vec4(tex.rgb * uOpacity, tex.a * uOpacity);
}
)";

struct PlaylistEntry {
    std::string path;
    std::string fileName;
    bool isVideo = false;
};

struct AnimatedFrame {
    std::vector<uint8_t> rgba;
    float duration = 0.1f;
};

static std::string toLowerExtension(const std::string& pathStr) {
    std::string ext = fs::path(pathStr).extension().string();
    for (char& ch : ext) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return ext;
}

bool MediaLayer::isImageExtension(const std::string& extLower) {
    return extLower == ".png" || extLower == ".jpg" || extLower == ".jpeg" ||
           extLower == ".gif" || extLower == ".bmp" || extLower == ".tif" ||
           extLower == ".tiff" || extLower == ".webp" || extLower == ".heic" ||
           extLower == ".heif";
}

bool MediaLayer::isVideoExtension(const std::string& extLower) {
    return extLower == ".mov" || extLower == ".mp4" || extLower == ".m4v" ||
           extLower == ".qt" || extLower == ".3gp";
}

bool MediaLayer::isSupportedMediaFile(const std::string& path) {
    std::string ext = toLowerExtension(path);
    return isImageExtension(ext) || isVideoExtension(ext);
}

static int orientationToDegrees(int exifOrientation) {
    switch (exifOrientation) {
        case 3: return 180;
        case 6: return 90;
        case 8: return 270;
        default: return 0;
    }
}

static bool decodeCGImageToRGBA(CGImageRef cgImage, std::vector<uint8_t>& outRgba, int& outW, int& outH) {
    if (!cgImage) return false;

    size_t srcW = CGImageGetWidth(cgImage);
    size_t srcH = CGImageGetHeight(cgImage);
    if (srcW == 0 || srcH == 0) return false;

    // Cap dimensions safely within guaranteed OpenGL texture size
    constexpr size_t kMaxDim = 4096;
    size_t dstW = srcW;
    size_t dstH = srcH;
    if (dstW > kMaxDim || dstH > kMaxDim) {
        double scale = static_cast<double>(kMaxDim) / static_cast<double>(std::max(dstW, dstH));
        dstW = std::max<size_t>(1, static_cast<size_t>(std::round(dstW * scale)));
        dstH = std::max<size_t>(1, static_cast<size_t>(std::round(dstH * scale)));
    }

    outRgba.assign(dstW * dstH * 4, 0);
    CGColorSpaceRef colorSpace = CGColorSpaceCreateDeviceRGB();
    CGContextRef ctx = CGBitmapContextCreate(
        outRgba.data(),
        dstW,
        dstH,
        8,
        dstW * 4,
        colorSpace,
        kCGBitmapByteOrder32Big | kCGImageAlphaPremultipliedLast
    );
    CGColorSpaceRelease(colorSpace);

    if (!ctx) {
        outRgba.clear();
        return false;
    }

    CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
    CGContextDrawImage(ctx, CGRectMake(0.0, 0.0, static_cast<CGFloat>(dstW), static_cast<CGFloat>(dstH)), cgImage);
    CGContextRelease(ctx);

    outW = static_cast<int>(dstW);
    outH = static_cast<int>(dstH);
    return true;
}

struct ColorBin {
    double weight = 0.0;
    double rSum = 0.0;
    double gSum = 0.0;
    double bSum = 0.0;
    int count = 0;
};

struct ColorCluster {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    double weight = 0.0;
    int count = 0;
};

static float srgbLuminance(float r, float g, float b) {
    return 0.2126f * r + 0.7152f * g + 0.0722f * b;
}

static float colorDistanceNorm(float r1, float g1, float b1, float r2, float g2, float b2) {
    float dr = r1 - r2;
    float dg = g1 - g2;
    float db = b1 - b2;
    return std::sqrt(dr * dr + dg * dg + db * db) / 1.7320508f;
}

// Extracts 1 primary/main color and 1 contrasting color present in the pixel buffer.
static void extractTwoToneFromPixels(const uint8_t* data,
                                     int width,
                                     int height,
                                     size_t bytesPerRow,
                                     bool isBgra,
                                     bool premultiplied,
                                     float outMain[3],
                                     float outContrast[3]) {
    if (!data || width <= 0 || height <= 0 || bytesPerRow < static_cast<size_t>(width) * 4) {
        return;
    }

    constexpr int kBinsPerAxis = 10;
    constexpr int kTotalBins = kBinsPerAxis * kBinsPerAxis * kBinsPerAxis;
    std::vector<ColorBin> bins(kTotalBins);

    int stepX = std::max(1, width / 64);
    int stepY = std::max(1, height / 64);

    auto accumulatePixels = [&](uint8_t minAlpha) -> int {
        std::fill(bins.begin(), bins.end(), ColorBin{});
        int samples = 0;
        for (int y = 0; y < height; y += stepY) {
            const uint8_t* row = data + static_cast<size_t>(y) * bytesPerRow;
            for (int x = 0; x < width; x += stepX) {
                const uint8_t* px = row + static_cast<size_t>(x) * 4;
                uint8_t a8 = px[3];
                if (a8 < minAlpha) continue;

                float r = static_cast<float>(isBgra ? px[2] : px[0]) / 255.0f;
                float g = static_cast<float>(px[1]) / 255.0f;
                float b = static_cast<float>(isBgra ? px[0] : px[2]) / 255.0f;
                float a = static_cast<float>(a8) / 255.0f;

                if (premultiplied && a > 0.001f && a < 0.999f) {
                    r = std::clamp(r / a, 0.0f, 1.0f);
                    g = std::clamp(g / a, 0.0f, 1.0f);
                    b = std::clamp(b / a, 0.0f, 1.0f);
                }

                float maxC = std::max({r, g, b});
                float minC = std::min({r, g, b});
                float sat = (maxC > 1e-4f) ? ((maxC - minC) / maxC) : 0.0f;
                double w = 1.0 + 0.35 * static_cast<double>(sat);

                int bx = std::min(kBinsPerAxis - 1, static_cast<int>(r * kBinsPerAxis));
                int by = std::min(kBinsPerAxis - 1, static_cast<int>(g * kBinsPerAxis));
                int bz = std::min(kBinsPerAxis - 1, static_cast<int>(b * kBinsPerAxis));
                ColorBin& bin = bins[(bx * kBinsPerAxis + by) * kBinsPerAxis + bz];
                bin.weight += w;
                bin.rSum += static_cast<double>(r) * w;
                bin.gSum += static_cast<double>(g) * w;
                bin.bSum += static_cast<double>(b) * w;
                bin.count += 1;
                ++samples;
            }
        }
        return samples;
    };

    int totalSamples = accumulatePixels(128);
    if (totalSamples < 8) {
        totalSamples = accumulatePixels(16);
    }
    if (totalSamples == 0) {
        return;
    }

    std::vector<ColorCluster> sortedBins;
    sortedBins.reserve(256);
    for (const ColorBin& bin : bins) {
        if (bin.count > 0 && bin.weight > 0.0) {
            sortedBins.push_back({
                static_cast<float>(bin.rSum / bin.weight),
                static_cast<float>(bin.gSum / bin.weight),
                static_cast<float>(bin.bSum / bin.weight),
                bin.weight,
                bin.count
            });
        }
    }
    std::sort(sortedBins.begin(), sortedBins.end(),
              [](const ColorCluster& a, const ColorCluster& b) { return a.weight > b.weight; });

    std::vector<ColorCluster> clusters;
    for (const ColorCluster& b : sortedBins) {
        bool merged = false;
        for (ColorCluster& c : clusters) {
            if (colorDistanceNorm(b.r, b.g, b.b, c.r, c.g, c.b) < 0.16f) {
                double totW = c.weight + b.weight;
                c.r = static_cast<float>((c.r * c.weight + b.r * b.weight) / totW);
                c.g = static_cast<float>((c.g * c.weight + b.g * b.weight) / totW);
                c.b = static_cast<float>((c.b * c.weight + b.b * b.weight) / totW);
                c.weight = totW;
                c.count += b.count;
                merged = true;
                break;
            }
        }
        if (!merged && clusters.size() < 24) {
            clusters.push_back(b);
        }
    }
    if (clusters.empty()) return;

    std::sort(clusters.begin(), clusters.end(),
              [](const ColorCluster& a, const ColorCluster& b) { return a.weight > b.weight; });

    const ColorCluster& mainCol = clusters[0];
    outMain[0] = std::clamp(mainCol.r, 0.0f, 1.0f);
    outMain[1] = std::clamp(mainCol.g, 0.0f, 1.0f);
    outMain[2] = std::clamp(mainCol.b, 0.0f, 1.0f);

    float mainLum = srgbLuminance(outMain[0], outMain[1], outMain[2]);
    int minClusterSamples = std::max(2, totalSamples / 400);
    double maxWeight = std::max(1e-6, mainCol.weight);

    int bestIdx = -1;
    double bestScore = -1.0;
    for (size_t i = 1; i < clusters.size(); ++i) {
        const ColorCluster& c = clusters[i];
        if (c.count < minClusterSamples && clusters.size() > 2) continue;

        float dist = colorDistanceNorm(outMain[0], outMain[1], outMain[2], c.r, c.g, c.b);
        if (dist < 0.18f) continue;

        float lumDiff = std::fabs(mainLum - srgbLuminance(c.r, c.g, c.b));
        float contrast = 0.55f * dist + 0.45f * lumDiff;
        double prominence = std::pow(c.weight / maxWeight, 0.30);
        double score = static_cast<double>(contrast) * (0.45 + 0.55 * prominence);
        if (score > bestScore) {
            bestScore = score;
            bestIdx = static_cast<int>(i);
        }
    }

    if (bestIdx >= 0) {
        outContrast[0] = std::clamp(clusters[bestIdx].r, 0.0f, 1.0f);
        outContrast[1] = std::clamp(clusters[bestIdx].g, 0.0f, 1.0f);
        outContrast[2] = std::clamp(clusters[bestIdx].b, 0.0f, 1.0f);
    } else {
        float dr = 1.0f - outMain[0];
        float dg = 1.0f - outMain[1];
        float db = 1.0f - outMain[2];
        if (colorDistanceNorm(outMain[0], outMain[1], outMain[2], dr, dg, db) < 0.25f) {
            float target = (mainLum < 0.5f) ? 0.92f : 0.08f;
            outContrast[0] = outContrast[1] = outContrast[2] = target;
        } else {
            outContrast[0] = dr;
            outContrast[1] = dg;
            outContrast[2] = db;
        }
    }
}

struct MediaLayer::Impl {
    GLuint program = 0;
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint texture = 0;

    GLint uResolutionLoc = -1;
    GLint uMediaSizeLoc = -1;
    GLint uCenterOffsetLoc = -1;
    GLint uScaleLoc = -1;
    GLint uOpacityLoc = -1;
    GLint uRotationDegLoc = -1;
    GLint uTextureLoc = -1;

    std::vector<std::string> sourcePaths;
    std::vector<PlaylistEntry> playlist;
    int currentIndex = -1;
    bool mediaLoaded = false;
    bool currentIsVideo = false;

    struct AsyncVideoState {
        std::atomic<int> rotationDeg{0};
        std::atomic<uint64_t> loadGeneration{0};
    };

    int rawWidth = 0;
    int rawHeight = 0;
    int rotationDeg = 0;
    std::shared_ptr<AsyncVideoState> asyncState = std::make_shared<AsyncVideoState>();

    // Animated image state (e.g., animated GIF)
    std::vector<AnimatedFrame> animFrames;
    size_t currentAnimFrame = 0;
    float animTimer = 0.0f;

    // Native AVFoundation video playback state (managed under ARC)
    AVPlayer* player = nil;
    AVPlayerItemVideoOutput* videoOutput = nil;
    id endObserver = nil;

    // Playlist progression
    int cycleBeatCounter = 0;
    float cycleTimeCounter = 0.0f;
    std::string statusText = "Drag & drop an image, video, or folder onto the Visualizer window";
    std::mt19937 rng{std::random_device{}()};

    // Extracted two-tone palette cache (updated per loaded image / video)
    bool hasPalette = false;
    bool videoPaletteExtracted = false;
    uint64_t paletteGeneration = 0;
    float extractedMainColor[3] = {0.06f, 0.02f, 0.22f};
    float extractedContrastColor[3] = {1.00f, 0.48f, 0.08f};

    GLuint compileShader(GLenum type, const char* src) {
        GLuint sh = glCreateShader(type);
        glShaderSource(sh, 1, &src, nullptr);
        glCompileShader(sh);
        GLint ok = 0;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[1024];
            glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
            std::cerr << "[MediaLayer] Shader compile error: " << log << std::endl;
            glDeleteShader(sh);
            return 0;
        }
        return sh;
    }

    bool createProgram() {
        GLuint vs = compileShader(GL_VERTEX_SHADER, kMediaVertexShader);
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, kMediaFragmentShader);
        if (!vs || !fs) {
            if (vs) glDeleteShader(vs);
            if (fs) glDeleteShader(fs);
            return false;
        }

        program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glLinkProgram(program);

        GLint linked = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &linked);
        glDeleteShader(vs);
        glDeleteShader(fs);

        if (!linked) {
            char log[1024];
            glGetProgramInfoLog(program, sizeof(log), nullptr, log);
            std::cerr << "[MediaLayer] Program link error: " << log << std::endl;
            glDeleteProgram(program);
            program = 0;
            return false;
        }

        uResolutionLoc   = glGetUniformLocation(program, "uResolution");
        uMediaSizeLoc    = glGetUniformLocation(program, "uMediaSize");
        uCenterOffsetLoc = glGetUniformLocation(program, "uCenterOffset");
        uScaleLoc        = glGetUniformLocation(program, "uScale");
        uOpacityLoc      = glGetUniformLocation(program, "uOpacity");
        uRotationDegLoc  = glGetUniformLocation(program, "uRotationDeg");
        uTextureLoc      = glGetUniformLocation(program, "uTexture");
        return true;
    }

    void ensureTexture() {
        if (!texture) {
            glGenTextures(1, &texture);
            glBindTexture(GL_TEXTURE_2D, texture);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glBindTexture(GL_TEXTURE_2D, 0);
        }
    }

    void uploadRgbaTexture(const uint8_t* data, int w, int h) {
        if (!data || w <= 0 || h <= 0) return;
        ensureTexture();
        GLint prevUnpackAlign = 4;
        GLint prevUnpackRowLen = 0;
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevUnpackAlign);
        glGetIntegerv(GL_UNPACK_ROW_LENGTH, &prevUnpackRowLen);
        glBindTexture(GL_TEXTURE_2D, texture);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
        glPixelStorei(GL_UNPACK_ALIGNMENT, prevUnpackAlign);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, prevUnpackRowLen);
        glBindTexture(GL_TEXTURE_2D, 0);
    }

    void uploadPixelBuffer(CVPixelBufferRef pb) {
        if (!pb) return;
        CVPixelBufferLockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
        size_t w = CVPixelBufferGetWidth(pb);
        size_t h = CVPixelBufferGetHeight(pb);
        size_t bpr = CVPixelBufferGetBytesPerRow(pb);
        void* baseAddr = CVPixelBufferGetBaseAddress(pb);

        if (baseAddr && w > 0 && h > 0) {
            ensureTexture();
            GLint prevUnpackAlign = 4;
            GLint prevUnpackRowLen = 0;
            glGetIntegerv(GL_UNPACK_ALIGNMENT, &prevUnpackAlign);
            glGetIntegerv(GL_UNPACK_ROW_LENGTH, &prevUnpackRowLen);
            glBindTexture(GL_TEXTURE_2D, texture);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, static_cast<GLint>(bpr / 4));
            if (static_cast<int>(w) == rawWidth && static_cast<int>(h) == rawHeight) {
                glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0,
                                static_cast<GLsizei>(w), static_cast<GLsizei>(h),
                                GL_BGRA, GL_UNSIGNED_BYTE, baseAddr);
            } else {
                rawWidth = static_cast<int>(w);
                rawHeight = static_cast<int>(h);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8,
                             static_cast<GLsizei>(w), static_cast<GLsizei>(h),
                             0, GL_BGRA, GL_UNSIGNED_BYTE, baseAddr);
            }
            glPixelStorei(GL_UNPACK_ALIGNMENT, prevUnpackAlign);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, prevUnpackRowLen);
            glBindTexture(GL_TEXTURE_2D, 0);
            mediaLoaded = true;

            if (currentIsVideo && !videoPaletteExtracted) {
                extractTwoToneFromPixels(static_cast<const uint8_t*>(baseAddr),
                                         static_cast<int>(w),
                                         static_cast<int>(h),
                                         bpr,
                                         true,
                                         false,
                                         extractedMainColor,
                                         extractedContrastColor);
                videoPaletteExtracted = true;
                hasPalette = true;
                ++paletteGeneration;
            }
        }
        CVPixelBufferUnlockBaseAddress(pb, kCVPixelBufferLock_ReadOnly);
    }

    void stopPlayback() {
        asyncState->loadGeneration.fetch_add(1, std::memory_order_relaxed);
        if (endObserver) {
            [[NSNotificationCenter defaultCenter] removeObserver:endObserver];
            endObserver = nil;
        }
        if (player) {
            [player pause];
            [player replaceCurrentItemWithPlayerItem:nil];
            player = nil;
        }
        videoOutput = nil;
        animFrames.clear();
        currentAnimFrame = 0;
        animTimer = 0.0f;
        rawWidth = 0;
        rawHeight = 0;
        rotationDeg = 0;
        asyncState->rotationDeg.store(0, std::memory_order_relaxed);
        mediaLoaded = false;
        currentIsVideo = false;
        videoPaletteExtracted = false;
    }

    bool loadImageEntry(const PlaylistEntry& entry) {
        @autoreleasepool {
            NSString* nsPath = [NSString stringWithUTF8String:entry.path.c_str()];
            if (!nsPath) return false;
            NSURL* url = [NSURL fileURLWithPath:nsPath];
            CGImageSourceRef src = CGImageSourceCreateWithURL((__bridge CFURLRef)url, nullptr);
            if (!src) {
                statusText = "Failed to open image: " + entry.fileName;
                return false;
            }

            size_t count = CGImageSourceGetCount(src);
            if (count == 0) {
                CFRelease(src);
                statusText = "Empty image: " + entry.fileName;
                return false;
            }

            // Read EXIF orientation on frame 0
            int exifOrient = 1;
            CFDictionaryRef props0 = CGImageSourceCopyPropertiesAtIndex(src, 0, nullptr);
            if (props0) {
                CFNumberRef orientNum = (CFNumberRef)CFDictionaryGetValue(props0, kCGImagePropertyOrientation);
                if (orientNum) {
                    CFNumberGetValue(orientNum, kCFNumberIntType, &exifOrient);
                }
                CFRelease(props0);
            }

            size_t framesToLoad = std::min<size_t>(count, 240);
            std::vector<AnimatedFrame> decoded;
            int firstW = 0, firstH = 0;

            for (size_t i = 0; i < framesToLoad; ++i) {
                CGImageRef cgImg = CGImageSourceCreateImageAtIndex(src, i, nullptr);
                if (!cgImg) continue;

                AnimatedFrame frame;
                int fw = 0, fh = 0;
                if (decodeCGImageToRGBA(cgImg, frame.rgba, fw, fh)) {
                    if (firstW == 0) {
                        firstW = fw;
                        firstH = fh;
                    }
                    if (fw == firstW && fh == firstH) {
                        float delay = 0.1f;
                        CFDictionaryRef frameProps = CGImageSourceCopyPropertiesAtIndex(src, i, nullptr);
                        if (frameProps) {
                            CFDictionaryRef gifDict = (CFDictionaryRef)CFDictionaryGetValue(frameProps, kCGImagePropertyGIFDictionary);
                            if (gifDict) {
                                CFNumberRef unclamped = (CFNumberRef)CFDictionaryGetValue(gifDict, kCGImagePropertyGIFUnclampedDelayTime);
                                CFNumberRef clamped = (CFNumberRef)CFDictionaryGetValue(gifDict, kCGImagePropertyGIFDelayTime);
                                CFNumberRef chosen = unclamped ? unclamped : clamped;
                                if (chosen) {
                                    CFNumberGetValue(chosen, kCFNumberFloatType, &delay);
                                    if (delay < 0.02f) delay = 0.1f;
                                }
                            }
                            CFRelease(frameProps);
                        }
                        frame.duration = delay;
                        decoded.push_back(std::move(frame));
                    }
                }
                CGImageRelease(cgImg);
            }
            CFRelease(src);

            if (decoded.empty() || firstW <= 0 || firstH <= 0) {
                statusText = "Could not decode image: " + entry.fileName;
                return false;
            }

            rawWidth = firstW;
            rawHeight = firstH;
            rotationDeg = orientationToDegrees(exifOrient);
            currentIsVideo = false;
            uploadRgbaTexture(decoded[0].rgba.data(), firstW, firstH);

            extractTwoToneFromPixels(decoded[0].rgba.data(),
                                     firstW,
                                     firstH,
                                     static_cast<size_t>(firstW) * 4,
                                     false,
                                     true,
                                     extractedMainColor,
                                     extractedContrastColor);
            hasPalette = true;
            ++paletteGeneration;

            if (decoded.size() > 1) {
                animFrames = std::move(decoded);
            }
            mediaLoaded = true;
            statusText = entry.fileName;
            return true;
        }
    }

    bool loadVideoEntry(const PlaylistEntry& entry) {
        @autoreleasepool {
            NSString* nsPath = [NSString stringWithUTF8String:entry.path.c_str()];
            if (!nsPath) return false;
            NSURL* url = [NSURL fileURLWithPath:nsPath];

            AVURLAsset* asset = [AVURLAsset URLAssetWithURL:url options:nil];
            AVPlayerItem* item = [AVPlayerItem playerItemWithAsset:asset];

            NSDictionary* attrs = @{
                (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA)
            };
            videoOutput = [[AVPlayerItemVideoOutput alloc] initWithPixelBufferAttributes:attrs];
            [item addOutput:videoOutput];

            uint64_t gen = asyncState->loadGeneration.load(std::memory_order_relaxed);
            std::shared_ptr<AsyncVideoState> state = asyncState;
            [asset loadTracksWithMediaType:AVMediaTypeVideo
                         completionHandler:^(NSArray<AVAssetTrack*>* tracks, NSError* error) {
                (void)error;
                if (!tracks || tracks.count == 0) return;
                if (state->loadGeneration.load(std::memory_order_relaxed) != gen) return;

                AVAssetTrack* track = tracks.firstObject;
                CGAffineTransform t = track.preferredTransform;
                double angleRad = std::atan2(t.b, t.a);
                int deg = static_cast<int>(std::llround(angleRad * 180.0 / M_PI));
                deg = ((deg % 360) + 360) % 360;
                if (deg == 90 || deg == 180 || deg == 270) {
                    state->rotationDeg.store(deg, std::memory_order_relaxed);
                } else {
                    state->rotationDeg.store(0, std::memory_order_relaxed);
                }
            }];

            player = [AVPlayer playerWithPlayerItem:item];
            player.muted = YES;
            player.actionAtItemEnd = AVPlayerActionAtItemEndNone;

            __weak AVPlayer* weakPlayer = player;
            endObserver = [[NSNotificationCenter defaultCenter]
                addObserverForName:AVPlayerItemDidPlayToEndTimeNotification
                            object:item
                             queue:[NSOperationQueue mainQueue]
                        usingBlock:^(NSNotification* _Nonnull note) {
                            (void)note;
                            AVPlayer* p = weakPlayer;
                            if (p) {
                                [p seekToTime:kCMTimeZero completionHandler:^(BOOL finished) {
                                    if (finished) {
                                        [p play];
                                    }
                                }];
                            }
                        }];

            [player play];
            currentIsVideo = true;
            statusText = entry.fileName;
            return true;
        }
    }

    bool loadIndex(int index) {
        if (playlist.empty()) return false;
        int count = static_cast<int>(playlist.size());
        index = ((index % count) + count) % count;

        stopPlayback();
        currentIndex = index;
        cycleBeatCounter = 0;
        cycleTimeCounter = 0.0f;

        const PlaylistEntry& entry = playlist[static_cast<size_t>(index)];
        if (entry.isVideo) {
            return loadVideoEntry(entry);
        } else {
            return loadImageEntry(entry);
        }
    }
};

MediaLayer::MediaLayer()
    : m_impl(std::make_unique<Impl>()) {}

MediaLayer::~MediaLayer() {
    cleanup();
}

bool MediaLayer::init() {
    if (!m_impl->createProgram()) return false;

    // Centered quad with top-left UV=(0,0) matching CoreGraphics/CoreVideo row-0 top scanlines
    const float quadVertices[] = {
        -1.0f, -1.0f,  0.0f, 1.0f,
         1.0f, -1.0f,  1.0f, 1.0f,
        -1.0f,  1.0f,  0.0f, 0.0f,
        -1.0f,  1.0f,  0.0f, 0.0f,
         1.0f, -1.0f,  1.0f, 1.0f,
         1.0f,  1.0f,  1.0f, 0.0f
    };

    glGenVertexArrays(1, &m_impl->vao);
    glBindVertexArray(m_impl->vao);

    glGenBuffers(1, &m_impl->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, m_impl->vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quadVertices), quadVertices, GL_STATIC_DRAW);

    GLint posLoc = glGetAttribLocation(m_impl->program, "inPos");
    if (posLoc >= 0) {
        glEnableVertexAttribArray(posLoc);
        glVertexAttribPointer(posLoc, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)0);
    }
    GLint uvLoc = glGetAttribLocation(m_impl->program, "inUV");
    if (uvLoc >= 0) {
        glEnableVertexAttribArray(uvLoc);
        glVertexAttribPointer(uvLoc, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void*)(2 * sizeof(float)));
    }

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);
    return true;
}

void MediaLayer::cleanup() {
    if (!m_impl) return;
    m_impl->stopPlayback();
    if (m_impl->texture) {
        glDeleteTextures(1, &m_impl->texture);
        m_impl->texture = 0;
    }
    if (m_impl->vbo) {
        glDeleteBuffers(1, &m_impl->vbo);
        m_impl->vbo = 0;
    }
    if (m_impl->vao) {
        glDeleteVertexArrays(1, &m_impl->vao);
        m_impl->vao = 0;
    }
    if (m_impl->program) {
        glDeleteProgram(m_impl->program);
        m_impl->program = 0;
    }
}

bool MediaLayer::loadPaths(const std::vector<std::string>& droppedPaths) {
    std::vector<PlaylistEntry> collected;
    std::vector<std::string> validSources;
    std::error_code ec;

    for (const std::string& rawPath : droppedPaths) {
        fs::path p(rawPath);
        if (!fs::exists(p, ec)) continue;

        if (fs::is_directory(p, ec)) {
            std::vector<PlaylistEntry> dirEntries;
            fs::recursive_directory_iterator it(p, fs::directory_options::skip_permission_denied, ec);
            fs::recursive_directory_iterator end;
            for (; it != end && !ec; it.increment(ec)) {
                const fs::path& entryPath = it->path();
                std::string fname = entryPath.filename().string();
                if (!fname.empty() && fname[0] == '.') {
                    if (it->is_directory(ec)) {
                        it.disable_recursion_pending();
                    }
                    continue;
                }
                if (it->is_regular_file(ec) && isSupportedMediaFile(entryPath.string())) {
                    std::string ext = toLowerExtension(entryPath.string());
                    dirEntries.push_back({entryPath.string(), fname, isVideoExtension(ext)});
                }
            }
            if (!dirEntries.empty()) {
                std::sort(dirEntries.begin(), dirEntries.end(),
                          [](const PlaylistEntry& a, const PlaylistEntry& b) { return a.path < b.path; });
                collected.insert(collected.end(),
                                 std::make_move_iterator(dirEntries.begin()),
                                 std::make_move_iterator(dirEntries.end()));
                std::error_code absEc;
                fs::path absP = fs::absolute(p, absEc);
                validSources.push_back(absEc ? p.string() : absP.lexically_normal().string());
            }
        } else if (fs::is_regular_file(p, ec) && isSupportedMediaFile(p.string())) {
            std::string ext = toLowerExtension(p.string());
            collected.push_back({p.string(), p.filename().string(), isVideoExtension(ext)});
            std::error_code absEc;
            fs::path absP = fs::absolute(p, absEc);
            validSources.push_back(absEc ? p.string() : absP.lexically_normal().string());
        }
    }

    if (collected.empty()) {
        if (m_impl->playlist.empty()) {
            m_impl->statusText = "No supported image or video files found in drop";
        }
        return false;
    }

    m_impl->sourcePaths = std::move(validSources);
    m_impl->playlist = std::move(collected);
    return m_impl->loadIndex(0);
}

void MediaLayer::clear() {
    m_impl->stopPlayback();
    m_impl->sourcePaths.clear();
    m_impl->playlist.clear();
    m_impl->currentIndex = -1;
    m_impl->cycleBeatCounter = 0;
    m_impl->cycleTimeCounter = 0.0f;
    m_impl->hasPalette = false;
    m_impl->statusText = "Drag & drop an image, video, or folder onto the Visualizer window";
}

void MediaLayer::nextItem(bool allowShuffle) {
    int count = static_cast<int>(m_impl->playlist.size());
    if (count <= 1) return;

    int nextIdx = (m_impl->currentIndex + 1) % count;
    if (allowShuffle && count > 1) {
        std::uniform_int_distribution<int> dist(0, count - 2);
        nextIdx = dist(m_impl->rng);
        if (nextIdx >= m_impl->currentIndex) {
            ++nextIdx;
        }
    }
    m_impl->loadIndex(nextIdx);
}

void MediaLayer::prevItem() {
    int count = static_cast<int>(m_impl->playlist.size());
    if (count <= 1) return;
    int prevIdx = (m_impl->currentIndex - 1 + count) % count;
    m_impl->loadIndex(prevIdx);
}

void MediaLayer::resetCycleCounters() {
    m_impl->cycleBeatCounter = 0;
    m_impl->cycleTimeCounter = 0.0f;
}

void MediaLayer::update(float dt,
                        bool beatTriggered,
                        uint64_t masterBeatCount,
                        const MediaOverlayParams& params,
                        int beatsPerBar,
                        bool musicalClockActive) {
    if (m_impl->playlist.empty()) return;

    // 1. Playlist auto-cycle synchronized cleanly with the master bar/beat clock
    if (m_impl->playlist.size() > 1 && params.autoCycleMode != 0) {
        bool advance = false;
        if (params.autoCycleMode >= 1 && params.autoCycleMode <= 3) {
            const int bpb = std::max(1, beatsPerBar);
            const int beatTarget = (params.autoCycleMode == 1) ? bpb :
                                   (params.autoCycleMode == 2) ? (2 * bpb) : (4 * bpb);
            if (musicalClockActive) {
                m_impl->cycleBeatCounter = static_cast<int>((masterBeatCount % static_cast<uint64_t>(beatTarget)) + 1);
            } else {
                m_impl->cycleBeatCounter = (masterBeatCount == 0)
                    ? 0
                    : static_cast<int>(((masterBeatCount - 1) % static_cast<uint64_t>(beatTarget)) + 1);
            }
            if (beatTriggered && masterBeatCount > 0 &&
                (masterBeatCount % static_cast<uint64_t>(beatTarget)) == 0) {
                advance = true;
            }
        } else {
            const float timeTarget = (params.autoCycleMode == 4) ? 5.0f : 10.0f;
            m_impl->cycleTimeCounter += dt;
            if (m_impl->cycleTimeCounter >= timeTarget) {
                advance = true;
            }
        }
        if (advance) {
            nextItem(params.shuffle);
        }
    }

    // 2. Pull live decoded video frame or advance animated GIF
    if (m_impl->currentIsVideo && m_impl->videoOutput && m_impl->player) {
        @autoreleasepool {
            m_impl->rotationDeg = m_impl->asyncState->rotationDeg.load(std::memory_order_relaxed);
            CMTime hostNow = CMClockGetTime(CMClockGetHostTimeClock());
            CMTime itemTime = [m_impl->videoOutput itemTimeForHostTime:CMTimeGetSeconds(hostNow)];
            if (CMTIME_IS_VALID(itemTime) && [m_impl->videoOutput hasNewPixelBufferForItemTime:itemTime]) {
                CVPixelBufferRef pb = [m_impl->videoOutput copyPixelBufferForItemTime:itemTime itemTimeForDisplay:nullptr];
                if (pb) {
                    m_impl->uploadPixelBuffer(pb);
                    CVPixelBufferRelease(pb);
                }
            } else if (m_impl->player.currentItem && m_impl->player.currentItem.status == AVPlayerItemStatusFailed) {
                NSError* err = m_impl->player.currentItem.error;
                m_impl->statusText = std::string("Video error: ") +
                    (err ? err.localizedDescription.UTF8String : "Cannot decode");
            }
        }
    } else if (m_impl->animFrames.size() > 1 && m_impl->rawWidth > 0 && m_impl->rawHeight > 0) {
        m_impl->animTimer += dt;
        float dur = m_impl->animFrames[m_impl->currentAnimFrame].duration;
        if (m_impl->animTimer >= dur) {
            m_impl->animTimer = std::fmod(m_impl->animTimer, dur);
            m_impl->currentAnimFrame = (m_impl->currentAnimFrame + 1) % m_impl->animFrames.size();
            m_impl->uploadRgbaTexture(m_impl->animFrames[m_impl->currentAnimFrame].rgba.data(),
                                      m_impl->rawWidth,
                                      m_impl->rawHeight);
        }
    }
}

void MediaLayer::render(int canvasWidth,
                        int canvasHeight,
                        float effectiveScale,
                        float offsetX,
                        float offsetY,
                        float opacity) {
    if (!m_impl->mediaLoaded || !m_impl->texture || !m_impl->program || !m_impl->vao) return;
    if (canvasWidth <= 0 || canvasHeight <= 0 || opacity <= 0.001f) return;

    int dispW = m_impl->rawWidth;
    int dispH = m_impl->rawHeight;
    if (m_impl->rotationDeg == 90 || m_impl->rotationDeg == 270) {
        std::swap(dispW, dispH);
    }
    if (dispW <= 0 || dispH <= 0) return;

    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    glUseProgram(m_impl->program);
    glUniform2f(m_impl->uResolutionLoc, static_cast<float>(canvasWidth), static_cast<float>(canvasHeight));
    glUniform2f(m_impl->uMediaSizeLoc, static_cast<float>(dispW), static_cast<float>(dispH));
    glUniform2f(m_impl->uCenterOffsetLoc, offsetX, offsetY);
    glUniform1f(m_impl->uScaleLoc, effectiveScale);
    glUniform1f(m_impl->uOpacityLoc, std::clamp(opacity, 0.0f, 1.0f));
    glUniform1i(m_impl->uRotationDegLoc, m_impl->rotationDeg);

    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m_impl->texture);
    glUniform1i(m_impl->uTextureLoc, 0);

    glBindVertexArray(m_impl->vao);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    glBindVertexArray(0);

    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
    glDisable(GL_BLEND);
}

bool MediaLayer::hasMedia() const {
    return !m_impl->playlist.empty();
}

int MediaLayer::getItemCount() const {
    return static_cast<int>(m_impl->playlist.size());
}

int MediaLayer::getCurrentIndex() const {
    return m_impl->currentIndex;
}

int MediaLayer::getBeatCounter() const {
    return m_impl->cycleBeatCounter;
}

std::string MediaLayer::getCurrentFileName() const {
    if (m_impl->currentIndex >= 0 && m_impl->currentIndex < static_cast<int>(m_impl->playlist.size())) {
        return m_impl->playlist[static_cast<size_t>(m_impl->currentIndex)].fileName;
    }
    return "";
}

const std::vector<std::string>& MediaLayer::getSourcePaths() const {
    return m_impl->sourcePaths;
}

bool MediaLayer::isCurrentVideo() const {
    return m_impl->currentIsVideo;
}

std::string MediaLayer::getStatusText() const {
    return m_impl->statusText;
}

int MediaLayer::getMediaWidth() const {
    return (m_impl->rotationDeg == 90 || m_impl->rotationDeg == 270) ? m_impl->rawHeight : m_impl->rawWidth;
}

int MediaLayer::getMediaHeight() const {
    return (m_impl->rotationDeg == 90 || m_impl->rotationDeg == 270) ? m_impl->rawWidth : m_impl->rawHeight;
}

bool MediaLayer::hasExtractedPalette() const {
    return m_impl->hasPalette;
}

uint64_t MediaLayer::getPaletteGeneration() const {
    return m_impl->paletteGeneration;
}

void MediaLayer::copyExtractedColors(float outMainRgb[3], float outContrastRgb[3]) const {
    for (int i = 0; i < 3; ++i) {
        outMainRgb[i] = m_impl->extractedMainColor[i];
        outContrastRgb[i] = m_impl->extractedContrastColor[i];
    }
}

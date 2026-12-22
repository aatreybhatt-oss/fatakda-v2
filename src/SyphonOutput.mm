#include "VideoOutput.h"

#import <Cocoa/Cocoa.h>
#import <OpenGL/OpenGL.h>
#import <Syphon/SyphonOpenGLServer.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>

namespace {

struct ResolutionPreset {
    const char* label;
    int width;
    int height;
};

constexpr std::array<ResolutionPreset, VideoOutput::kResolutionModeCount> kResolutionPresets = {{
    { "Match Window",        0,    0    },
    { "1280 x 720 (720p)",   1280, 720  },
    { "1920 x 1080 (1080p)", 1920, 1080 },
    { "1024 x 768 (4:3)",    1024, 768  },
    { "1440 x 1080 (4:3)",   1440, 1080 },
}};

constexpr auto buildResolutionLabels() {
    std::array<const char*, VideoOutput::kResolutionModeCount> labels{};
    for (size_t i = 0; i < kResolutionPresets.size(); ++i) {
        labels[i] = kResolutionPresets[i].label;
    }
    return labels;
}

constexpr auto kResolutionLabels = buildResolutionLabels();

std::string sanitizeServerName(const std::string& raw) {
    size_t first = raw.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) {
        return "Fatakda v2";
    }
    size_t last = raw.find_last_not_of(" \t\r\n");
    return raw.substr(first, last - first + 1);
}

} // namespace

struct VideoOutput::Impl {
    SyphonOpenGLServer* server = nil;
    GLuint fbo = 0;
    GLuint tex = 0;
    int w = 0;
    int h = 0;
    std::string activeName;

    bool ensureFbo(int width, int height) {
        if (width <= 0 || height <= 0) return false;
        if (fbo && tex && w == width && h == height) {
            return true;
        }

        GLint prevDrawFbo = 0;
        GLint prevReadFbo = 0;
        GLint prevTex = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFbo);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);

        if (!fbo) glGenFramebuffers(1, &fbo);
        if (!tex) glGenTextures(1, &tex);

        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));

        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        if (status == GL_FRAMEBUFFER_COMPLETE) {
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
        }

        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDrawFbo));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));

        if (status != GL_FRAMEBUFFER_COMPLETE) {
            return false;
        }
        w = width;
        h = height;
        return true;
    }

    void destroyFbo() {
        if (fbo) {
            glDeleteFramebuffers(1, &fbo);
            fbo = 0;
        }
        if (tex) {
            glDeleteTextures(1, &tex);
            tex = 0;
        }
        w = 0;
        h = 0;
    }

    bool ensureServer(const std::string& name) {
        std::string cleanName = sanitizeServerName(name);
        NSString* nsName = [NSString stringWithUTF8String:cleanName.c_str()];
        if (!nsName) nsName = @"Fatakda v2";

        if (!server) {
            CGLContextObj cglCtx = CGLGetCurrentContext();
            if (!cglCtx) {
                std::cerr << "[SyphonOutput] No current CGL context when starting server." << std::endl;
                return false;
            }
            server = [[SyphonOpenGLServer alloc] initWithName:nsName context:cglCtx options:nil];
            if (!server) {
                std::cerr << "[SyphonOutput] Failed to initialize SyphonOpenGLServer." << std::endl;
                return false;
            }
            activeName = cleanName;
        } else if (cleanName != activeName) {
            server.name = nsName;
            activeName = cleanName;
        }
        return true;
    }
};

VideoOutput::VideoOutput()
    : m_impl(std::make_unique<Impl>()) {}

VideoOutput::~VideoOutput() {
    cleanup();
}

const char* VideoOutput::backendName() {
    return "Syphon";
}

bool VideoOutput::supportsClientTracking() {
    return true;
}

bool VideoOutput::init() {
    return true;
}

void VideoOutput::cleanup() {
    stopServer();
    if (m_impl) {
        m_impl->destroyFbo();
    }
}

void VideoOutput::stopServer() {
    if (!m_impl || !m_impl->server) return;
    @autoreleasepool {
        // Detach caller's CGL context around SyphonOpenGLServer teardown: under SYPHON_CORE_SHARE,
        // -stop calls -destroySizedResources without switching to the private shared context, so
        // keeping the caller's context bound would collide on FBO IDs. Releasing server then lets
        // SyphonServerRendererGL -dealloc cleanly switch to its own shared context and free FBOs.
        CGLContextObj prevCtx = CGLGetCurrentContext();
        if (prevCtx) {
            CGLRetainContext(prevCtx);
            CGLSetCurrentContext(nullptr);
        }
        [m_impl->server stop];
        m_impl->server = nil;
        if (prevCtx) {
            CGLSetCurrentContext(prevCtx);
            CGLReleaseContext(prevCtx);
        }
        m_impl->activeName.clear();
    }
}

bool VideoOutput::beginCapture(int width, int height, const VideoOutputParams& params) {
    if (!m_impl) return false;
    if (!params.enabled) {
        stopServer();
        return false;
    }

    @autoreleasepool {
        if (!m_impl->ensureServer(params.serverName)) {
            return false;
        }
        if (!m_impl->ensureFbo(width, height)) {
            return false;
        }

        glBindFramebuffer(GL_FRAMEBUFFER, m_impl->fbo);
        glViewport(0, 0, m_impl->w, m_impl->h);
        return true;
    }
}

void VideoOutput::endCaptureAndPublish(GLuint targetDrawFbo, int targetW, int targetH, bool blitToTarget) {
    if (!m_impl) return;
    if (!m_impl->server || !m_impl->fbo || !m_impl->tex || m_impl->w <= 0 || m_impl->h <= 0) {
        glBindFramebuffer(GL_FRAMEBUFFER, targetDrawFbo);
        return;
    }

    if (blitToTarget && targetW > 0 && targetH > 0) {
        int dstX0 = 0;
        int dstY0 = 0;
        int dstX1 = targetW;
        int dstY1 = targetH;

        if (m_impl->w != targetW || m_impl->h != targetH) {
            float scale = std::min(static_cast<float>(targetW) / static_cast<float>(m_impl->w),
                                   static_cast<float>(targetH) / static_cast<float>(m_impl->h));
            int fitW = std::max(1, static_cast<int>(std::lround(m_impl->w * scale)));
            int fitH = std::max(1, static_cast<int>(std::lround(m_impl->h * scale)));
            dstX0 = (targetW - fitW) / 2;
            dstY0 = (targetH - fitH) / 2;
            dstX1 = dstX0 + fitW;
            dstY1 = dstY0 + fitH;

            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, targetDrawFbo);
            glViewport(0, 0, targetW, targetH);
            glDisable(GL_SCISSOR_TEST);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
        }

        glBindFramebuffer(GL_READ_FRAMEBUFFER, m_impl->fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, targetDrawFbo);
        glBlitFramebuffer(0, 0, m_impl->w, m_impl->h,
                          dstX0, dstY0, dstX1, dstY1,
                          GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }

    glBindFramebuffer(GL_FRAMEBUFFER, targetDrawFbo);
    // Commit offscreen FBO texture writes on this CGL context before Syphon's shared CGL context samples it.
    glFlush();

    @autoreleasepool {
        [m_impl->server publishFrameTexture:m_impl->tex
                              textureTarget:GL_TEXTURE_2D
                                imageRegion:NSMakeRect(0, 0, m_impl->w, m_impl->h)
                          textureDimensions:NSMakeSize(m_impl->w, m_impl->h)
                                    flipped:NO];
    }
}

bool VideoOutput::isActive() const {
    return m_impl && m_impl->server != nil;
}

bool VideoOutput::hasClients() const {
    if (!m_impl || !m_impl->server) return false;
    @autoreleasepool {
        return m_impl->server.hasClients ? true : false;
    }
}

int VideoOutput::captureWidth() const {
    return m_impl ? m_impl->w : 0;
}

int VideoOutput::captureHeight() const {
    return m_impl ? m_impl->h : 0;
}

std::string VideoOutput::activeServerName() const {
    return m_impl ? m_impl->activeName : "";
}

const char* const* VideoOutput::resolutionLabels() {
    return kResolutionLabels.data();
}

void VideoOutput::resolveCaptureSize(int mode,
                                      int windowFbW,
                                      int windowFbH,
                                      int fallbackW,
                                      int fallbackH,
                                      int& outW,
                                      int& outH) {
    if (mode > 0 && mode < kResolutionModeCount) {
        outW = kResolutionPresets[static_cast<size_t>(mode)].width;
        outH = kResolutionPresets[static_cast<size_t>(mode)].height;
    } else if (windowFbW > 0 && windowFbH > 0) {
        outW = windowFbW;
        outH = windowFbH;
    } else if (fallbackW > 0 && fallbackH > 0) {
        outW = fallbackW;
        outH = fallbackH;
    } else {
        outW = 1920;
        outH = 1080;
    }
    outW = std::max(16, outW);
    outH = std::max(16, outH);
}

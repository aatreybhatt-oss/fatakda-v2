#include "MediaRecorder.h"
#include "MediaRecorderCommon.h"
#include "AudioEngine.h"
#include "PlatformPaths.h"

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <iostream>
#include <mutex>
#include <thread>
#include <vector>

namespace {

const char* kCapFlipVertShader = R"(
#version 150
in vec2 inPos;
out vec2 vUV;
void main() {
    gl_Position = vec4(inPos, 0.0, 1.0);
    // Flip Y for top-down CVPixelBuffer layout
    vec2 uv = inPos * 0.5 + 0.5;
    vUV = vec2(uv.x, 1.0 - uv.y);
}
)";

const char* kCapFlipFragShader = R"(
#version 150
in vec2 vUV;
out vec4 fragColor;
uniform sampler2D uSrcTex;
void main() {
    vec3 rgb = texture(uSrcTex, vUV).rgb;
    // Output BGRA byte order into GL_RGBA8 readback buffer to match kCVPixelFormatType_32BGRA directly
    fragColor = vec4(rgb.b, rgb.g, rgb.r, 1.0);
}
)";

struct QueuedVideoFrame {
    CVPixelBufferRef pixelBuffer = nullptr;
    double captureSec = 0.0;
};

} // namespace

const char* const* MediaRecorder::resolutionLabels() {
    return MediaRecorderCommon::resolutionLabels();
}

const char* const* MediaRecorder::fpsLabels() {
    return MediaRecorderCommon::fpsLabels();
}

const char* const* MediaRecorder::qualityLabels() {
    return MediaRecorderCommon::qualityLabels();
}

int MediaRecorder::targetFpsForMode(int fpsMode) {
    return MediaRecorderCommon::targetFpsForMode(fpsMode);
}

int MediaRecorder::bitrateForQuality(int qualityMode) {
    return MediaRecorderCommon::bitrateForQuality(qualityMode);
}

void MediaRecorder::resolveRecordingSize(int mode,
                                         int windowFbW,
                                         int windowFbH,
                                         int fallbackW,
                                         int fallbackH,
                                         int& outW,
                                         int& outH) {
    MediaRecorderCommon::resolveRecordingSize(mode, windowFbW, windowFbH, fallbackW, fallbackH, outW, outH);
}

struct MediaRecorder::Impl {
    // OpenGL resources (visualWindow GL context thread only)
    bool glInitialized = false;
    GLuint program = 0;
    GLuint vao = 0;
    GLuint vbo = 0;
    GLint uSrcTexLoc = -1;

    GLuint renderFbo = 0;
    GLuint renderTex = 0;
    int renderW = 0;
    int renderH = 0;

    GLuint capFbo = 0;
    GLuint capRbo = 0;
    int capW = 0;
    int capH = 0;

    GLuint pbos[2] = {0, 0};
    int pboW = 0;
    int pboH = 0;
    int writeIdx = 0;
    bool slotValid[2] = {false, false};
    double slotCaptureSec[2] = {0.0, 0.0};

    // Saved GL state during beginOffscreenRender / endOffscreenRenderAndCapture
    GLint offPrevReadFbo = 0;
    GLint offPrevDrawFbo = 0;
    GLint offPrevReadBuf = GL_BACK;

    // Pacing state (GL thread)
    double nextCaptureDueSec = 0.0;
    bool hasNextCaptureDue = false;

    // AVAssetWriter state (encoder thread once started)
    AVAssetWriter* writer = nil;
    AVAssetWriterInput* videoInput = nil;
    AVAssetWriterInputPixelBufferAdaptor* adaptor = nil;
    AVAssetWriterInput* audioInput = nil;
    CMAudioFormatDescriptionRef audioFormatDesc = nullptr;

    std::atomic<bool> recordingActive{false};
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> finalizing{false};
    bool sessionStarted = false;
    double sessionStartHostSec = 0.0;
    int64_t prevVideoPtsTicks = -1;

    int activeW = 0;
    int activeH = 0;
    int activeFps = 60;
    bool activeRecordAudio = true;
    double inputSampleRate = 48000.0;
    int targetAudioRate = 48000;
    double resamplePhase = 0.0;
    int64_t totalAudioFramesWritten = 0;

    std::vector<float> resampledAudioBuf;
    AudioEngine* audioEngine = nullptr;

    std::mutex queueMutex;
    std::condition_variable queueCv;
    std::deque<QueuedVideoFrame> videoQueue;
    static constexpr size_t kMaxQueuedFrames = 8;

    std::thread encoderThread;

    mutable std::mutex statsMutex;
    std::string currentFilePath;
    std::string lastCompletedPath;
    std::string lastError;
    std::atomic<uint64_t> writtenFrames{0};
    std::atomic<uint64_t> droppedFrames{0};
    std::atomic<uint64_t> fileBytes{0};
    double startSteadySec = 0.0;

    static double hostNowSec() {
        return CMTimeGetSeconds(CMClockGetTime(CMClockGetHostTimeClock()));
    }

    static GLuint compileShader(GLenum type, const char* src) {
        GLuint sh = glCreateShader(type);
        glShaderSource(sh, 1, &src, nullptr);
        glCompileShader(sh);
        GLint ok = 0;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[512];
            glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
            std::cerr << "[MediaRecorder] Shader error: " << log << std::endl;
            glDeleteShader(sh);
            return 0;
        }
        return sh;
    }

    bool initGL() {
        if (glInitialized) return true;
        GLuint vs = compileShader(GL_VERTEX_SHADER, kCapFlipVertShader);
        if (!vs) return false;
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, kCapFlipFragShader);
        if (!fs) {
            glDeleteShader(vs);
            return false;
        }
        program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glLinkProgram(program);
        glDeleteShader(vs);
        glDeleteShader(fs);

        GLint ok = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (!ok) {
            glDeleteProgram(program);
            program = 0;
            return false;
        }
        uSrcTexLoc = glGetUniformLocation(program, "uSrcTex");

        const float verts[] = { -1.0f, -1.0f,  3.0f, -1.0f,  -1.0f, 3.0f };
        glGenVertexArrays(1, &vao);
        glBindVertexArray(vao);
        glGenBuffers(1, &vbo);
        glBindBuffer(GL_ARRAY_BUFFER, vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
        GLint posLoc = glGetAttribLocation(program, "inPos");
        if (posLoc >= 0) {
            glEnableVertexAttribArray(posLoc);
            glVertexAttribPointer(posLoc, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
        }
        glBindBuffer(GL_ARRAY_BUFFER, 0);
        glBindVertexArray(0);

        glGenFramebuffers(1, &renderFbo);
        glGenTextures(1, &renderTex);
        glGenFramebuffers(1, &capFbo);
        glGenRenderbuffers(1, &capRbo);
        glGenBuffers(2, pbos);

        glInitialized = (program && vao && vbo && renderFbo && renderTex && capFbo && capRbo && pbos[0] && pbos[1]);
        return glInitialized;
    }

    void cleanupGL() {
        if (pbos[0] || pbos[1]) {
            glDeleteBuffers(2, pbos);
            pbos[0] = pbos[1] = 0;
        }
        if (capRbo) { glDeleteRenderbuffers(1, &capRbo); capRbo = 0; }
        if (capFbo) { glDeleteFramebuffers(1, &capFbo); capFbo = 0; }
        if (renderTex) { glDeleteTextures(1, &renderTex); renderTex = 0; }
        if (renderFbo) { glDeleteFramebuffers(1, &renderFbo); renderFbo = 0; }
        if (vbo) { glDeleteBuffers(1, &vbo); vbo = 0; }
        if (vao) { glDeleteVertexArrays(1, &vao); vao = 0; }
        if (program) { glDeleteProgram(program); program = 0; }
        renderW = renderH = capW = capH = pboW = pboH = 0;
        slotValid[0] = slotValid[1] = false;
        glInitialized = false;
    }

    bool ensureRenderTarget(int w, int h) {
        if (!glInitialized || w <= 0 || h <= 0) return false;
        if (renderW == w && renderH == h) return true;

        GLint prevDrawFbo = 0, prevReadFbo = 0, prevTex = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFbo);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &prevTex);

        glBindTexture(GL_TEXTURE_2D, renderTex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindTexture(GL_TEXTURE_2D, static_cast<GLuint>(prevTex));

        glBindFramebuffer(GL_FRAMEBUFFER, renderFbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, renderTex, 0);
        GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDrawFbo));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));
        if (status != GL_FRAMEBUFFER_COMPLETE) return false;

        renderW = w;
        renderH = h;
        return true;
    }

    bool ensureCaptureStorage(int w, int h) {
        if (!glInitialized || w <= 0 || h <= 0) return false;
        if (capW != w || capH != h) {
            GLint prevDrawFbo = 0, prevReadFbo = 0, prevRbo = 0;
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFbo);
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
            glGetIntegerv(GL_RENDERBUFFER_BINDING, &prevRbo);

            glBindFramebuffer(GL_FRAMEBUFFER, capFbo);
            glBindRenderbuffer(GL_RENDERBUFFER, capRbo);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, capRbo);
            GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);

            glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(prevRbo));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDrawFbo));
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));
            if (status != GL_FRAMEBUFFER_COMPLETE) return false;

            capW = w;
            capH = h;
        }

        if (pboW != w || pboH != h) {
            GLint prevPackBuf = 0;
            glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPackBuf);
            const GLsizeiptr bytes = static_cast<GLsizeiptr>(w) * static_cast<GLsizeiptr>(h) * 4;
            for (int i = 0; i < 2; ++i) {
                glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos[i]);
                glBufferData(GL_PIXEL_PACK_BUFFER, bytes, nullptr, GL_STREAM_READ);
                slotValid[i] = false;
            }
            glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(prevPackBuf));
            pboW = w;
            pboH = h;
            writeIdx = 0;
        }
        return true;
    }

    bool shouldCaptureFrame(double nowSteadySec) {
        const double interval = 1.0 / static_cast<double>(std::max(1, activeFps));
        if (!hasNextCaptureDue) {
            hasNextCaptureDue = true;
            nextCaptureDueSec = nowSteadySec + interval;
            return true;
        }
        if (nowSteadySec + 0.002 < nextCaptureDueSec) {
            return false;
        }
        nextCaptureDueSec += interval;
        if (nowSteadySec - nextCaptureDueSec > interval * 2.0) {
            nextCaptureDueSec = nowSteadySec + interval;
        }
        return true;
    }

    void captureFromRenderTexture(double nowSteadySec, bool skipPaceCheck = false) {
        if (!recordingActive.load(std::memory_order_acquire)) return;
        if (!skipPaceCheck && !shouldCaptureFrame(nowSteadySec)) return;
        if (!ensureCaptureStorage(activeW, activeH)) return;

        GLint prevDrawFbo = 0, prevReadFbo = 0, prevReadBuf = GL_BACK;
        GLint prevPackBuf = 0, prevPackAlign = 4, prevProg = 0, prevVao = 0, prevActiveTex = GL_TEXTURE0;
        GLint prevViewport[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFbo);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
        glGetIntegerv(GL_READ_BUFFER, &prevReadBuf);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPackBuf);
        glGetIntegerv(GL_PACK_ALIGNMENT, &prevPackAlign);
        glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &prevActiveTex);
        glGetIntegerv(GL_VIEWPORT, prevViewport);
        const GLboolean prevBlend = glIsEnabled(GL_BLEND);
        const GLboolean prevDepth = glIsEnabled(GL_DEPTH_TEST);
        const GLboolean prevScissor = glIsEnabled(GL_SCISSOR_TEST);

        // GPU pass: flip Y + swizzle RGBA -> BGRA into capFbo
        glBindFramebuffer(GL_FRAMEBUFFER, capFbo);
        glViewport(0, 0, capW, capH);
        glDisable(GL_BLEND);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_SCISSOR_TEST);

        glUseProgram(program);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, renderTex);
        glUniform1i(uSrcTexLoc, 0);
        glBindVertexArray(vao);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D, 0);

        // Async PBO readback for current slot
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, capFbo);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos[writeIdx]);
        glReadPixels(0, 0, capW, capH, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        slotValid[writeIdx] = true;
        slotCaptureSec[writeIdx] = hostNowSec();

        // Map and enqueue previous frame's completed PBO
        const int readIdx = 1 - writeIdx;
        if (slotValid[readIdx] && adaptor && adaptor.pixelBufferPool) {
            glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos[readIdx]);
            const void* mapped = glMapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY);
            if (mapped) {
                CVPixelBufferRef pb = nullptr;
                CVReturn cvErr = CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault,
                                                                   adaptor.pixelBufferPool,
                                                                   &pb);
                if (cvErr == kCVReturnSuccess && pb) {
                    CVPixelBufferLockBaseAddress(pb, 0);
                    uint8_t* dstBase = static_cast<uint8_t*>(CVPixelBufferGetBaseAddress(pb));
                    const size_t dstStride = CVPixelBufferGetBytesPerRow(pb);
                    const size_t srcStride = static_cast<size_t>(capW) * 4u;
                    if (dstBase) {
                        if (dstStride == srcStride) {
                            std::memcpy(dstBase, mapped, srcStride * static_cast<size_t>(capH));
                        } else {
                            const uint8_t* srcPtr = static_cast<const uint8_t*>(mapped);
                            const size_t copyBytes = std::min(dstStride, srcStride);
                            for (int y = 0; y < capH; ++y) {
                                std::memcpy(dstBase + static_cast<size_t>(y) * dstStride,
                                            srcPtr + static_cast<size_t>(y) * srcStride,
                                            copyBytes);
                            }
                        }
                    }
                    CVPixelBufferUnlockBaseAddress(pb, 0);

                    bool queued = false;
                    {
                        std::lock_guard<std::mutex> lock(queueMutex);
                        if (videoQueue.size() < kMaxQueuedFrames) {
                            videoQueue.push_back({pb, slotCaptureSec[readIdx]});
                            queued = true;
                        }
                    }
                    if (queued) {
                        queueCv.notify_one();
                    } else {
                        CVPixelBufferRelease(pb);
                        droppedFrames.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                glUnmapBuffer(GL_PIXEL_PACK_BUFFER);
            }
        }
        writeIdx = 1 - writeIdx;

        // Restore GL state
        glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(prevPackBuf));
        glPixelStorei(GL_PACK_ALIGNMENT, prevPackAlign);
        glUseProgram(static_cast<GLuint>(prevProg));
        glBindVertexArray(static_cast<GLuint>(prevVao));
        glActiveTexture(static_cast<GLenum>(prevActiveTex));
        if (prevBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        if (prevDepth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        if (prevScissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));
        glReadBuffer(static_cast<GLenum>(prevReadBuf));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDrawFbo));
        glViewport(prevViewport[0], prevViewport[1], prevViewport[2], prevViewport[3]);
    }

    void appendAudioFrames(const float* interleavedStereo, size_t frameCount) {
        if (!activeRecordAudio || !audioInput || !audioFormatDesc || !interleavedStereo || frameCount == 0) {
            return;
        }
        if (!sessionStarted) return;

        MediaRecorderCommon::resampleStereoLinear(interleavedStereo,
                                                  frameCount,
                                                  inputSampleRate,
                                                  targetAudioRate,
                                                  resamplePhase,
                                                  resampledAudioBuf);
        const size_t totalOutFrames = resampledAudioBuf.size() / 2u;
        if (totalOutFrames == 0) return;

        size_t offset = 0;
        while (offset < totalOutFrames) {
            if (![audioInput isReadyForMoreMediaData]) {
                break;
            }
            const size_t chunkFrames = std::min<size_t>(1024, totalOutFrames - offset);
            const size_t dataBytes = chunkFrames * 2u * sizeof(float);

            CMBlockBufferRef blockBuf = nullptr;
            OSStatus status = CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault,
                                                                 nullptr,
                                                                 dataBytes,
                                                                 kCFAllocatorDefault,
                                                                 nullptr,
                                                                 0,
                                                                 dataBytes,
                                                                 kCMBlockBufferAssureMemoryNowFlag,
                                                                 &blockBuf);
            if (status != noErr || !blockBuf) {
                break;
            }

            status = CMBlockBufferReplaceDataBytes(resampledAudioBuf.data() + offset * 2u,
                                                   blockBuf,
                                                   0,
                                                   dataBytes);
            if (status != noErr) {
                CFRelease(blockBuf);
                break;
            }

            // Re-anchor sample clock if PortAudio paused/resumed (> 80 ms gap)
            const double expectedAudioSec = std::max(0.0, hostNowSec() - sessionStartHostSec);
            const double writtenSec = static_cast<double>(totalAudioFramesWritten) / static_cast<double>(targetAudioRate);
            const double chunkSec = static_cast<double>(chunkFrames) / static_cast<double>(targetAudioRate);
            if (totalAudioFramesWritten == 0 && expectedAudioSec > chunkSec) {
                totalAudioFramesWritten = static_cast<int64_t>(std::llround(
                    std::max(0.0, expectedAudioSec - chunkSec) * static_cast<double>(targetAudioRate)));
            } else if (std::fabs((expectedAudioSec - chunkSec) - writtenSec) > 0.080) {
                const int64_t alignedFrames = static_cast<int64_t>(std::llround(
                    std::max(0.0, expectedAudioSec - chunkSec) * static_cast<double>(targetAudioRate)));
                if (alignedFrames > totalAudioFramesWritten) {
                    totalAudioFramesWritten = alignedFrames;
                }
            }

            CMSampleTimingInfo timing{};
            timing.duration = CMTimeMake(static_cast<int64_t>(chunkFrames), targetAudioRate);
            timing.presentationTimeStamp = CMTimeMake(totalAudioFramesWritten, targetAudioRate);
            timing.decodeTimeStamp = kCMTimeInvalid;

            CMSampleBufferRef sbuf = nullptr;
            const size_t sampleSize = sizeof(float) * 2u;
            status = CMSampleBufferCreate(kCFAllocatorDefault,
                                          blockBuf,
                                          true,
                                          nullptr,
                                          nullptr,
                                          audioFormatDesc,
                                          static_cast<CMItemCount>(chunkFrames),
                                          1,
                                          &timing,
                                          1,
                                          &sampleSize,
                                          &sbuf);
            CFRelease(blockBuf);
            if (status != noErr || !sbuf) {
                break;
            }

            if ([audioInput appendSampleBuffer:sbuf]) {
                totalAudioFramesWritten += static_cast<int64_t>(chunkFrames);
            }
            CFRelease(sbuf);
            offset += chunkFrames;
        }
    }

    void encoderLoop() {
        std::vector<float> audioChunk(16384 * 2, 0.0f);

        while (true) {
            QueuedVideoFrame vFrame{};
            bool hasVideo = false;
            bool shouldExit = false;

            {
                std::unique_lock<std::mutex> lock(queueMutex);
                queueCv.wait_for(lock, std::chrono::milliseconds(8), [&]() {
                    return !videoQueue.empty() || stopRequested.load(std::memory_order_acquire);
                });

                if (!videoQueue.empty()) {
                    vFrame = videoQueue.front();
                    videoQueue.pop_front();
                    hasVideo = true;
                } else if (stopRequested.load(std::memory_order_acquire)) {
                    shouldExit = true;
                }
            }

            if (hasVideo && vFrame.pixelBuffer) {
                @autoreleasepool {
                    if (!sessionStarted && writer.status == AVAssetWriterStatusWriting) {
                        [writer startSessionAtSourceTime:kCMTimeZero];
                        sessionStarted = true;
                        sessionStartHostSec = vFrame.captureSec;
                        prevVideoPtsTicks = -1;
                        if (activeRecordAudio && audioEngine) {
                            audioEngine->setRecordingCaptureEnabled(true);
                        }
                    }

                    if (sessionStarted && writer.status == AVAssetWriterStatusWriting) {
                        double relSec = std::max(0.0, vFrame.captureSec - sessionStartHostSec);
                        int64_t ptsTicks = static_cast<int64_t>(std::llround(relSec * 60000.0));
                        if (ptsTicks <= prevVideoPtsTicks) {
                            ptsTicks = prevVideoPtsTicks + 1;
                        }
                        CMTime pts = CMTimeMake(ptsTicks, 60000);

                        if ([videoInput isReadyForMoreMediaData]) {
                            if ([adaptor appendPixelBuffer:vFrame.pixelBuffer withPresentationTime:pts]) {
                                prevVideoPtsTicks = ptsTicks;
                                writtenFrames.fetch_add(1, std::memory_order_relaxed);
                            } else {
                                droppedFrames.fetch_add(1, std::memory_order_relaxed);
                            }
                        } else {
                            droppedFrames.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }
                CVPixelBufferRelease(vFrame.pixelBuffer);
            }

            if (sessionStarted && activeRecordAudio && audioEngine &&
                writer.status == AVAssetWriterStatusWriting) {
                @autoreleasepool {
                    const size_t got = audioEngine->consumeRecordingStereoPcm(audioChunk.data(), 16384);
                    if (got > 0) {
                        appendAudioFrames(audioChunk.data(), got);
                    }
                }
            }

            if (writer && sessionStarted) {
                std::error_code ec;
                std::string pathCopy;
                {
                    std::lock_guard<std::mutex> lock(statsMutex);
                    pathCopy = currentFilePath;
                }
                if (!pathCopy.empty()) {
                    const auto sz = std::filesystem::file_size(pathCopy, ec);
                    if (!ec) {
                        fileBytes.store(static_cast<uint64_t>(sz), std::memory_order_relaxed);
                    }
                }
            }

            if (shouldExit) {
                break;
            }
        }

        // Finalize AVAssetWriter cleanly
        @autoreleasepool {
            if (activeRecordAudio && audioEngine && sessionStarted && writer.status == AVAssetWriterStatusWriting) {
                const size_t tail = audioEngine->consumeRecordingStereoPcm(audioChunk.data(), 16384);
                if (tail > 0) {
                    appendAudioFrames(audioChunk.data(), tail);
                }
            }

            if (writer) {
                if (sessionStarted && writer.status == AVAssetWriterStatusWriting) {
                    [videoInput markAsFinished];
                    if (audioInput) {
                        [audioInput markAsFinished];
                    }
                    dispatch_semaphore_t doneSem = dispatch_semaphore_create(0);
                    [writer finishWritingWithCompletionHandler:^{
                        dispatch_semaphore_signal(doneSem);
                    }];
                    dispatch_semaphore_wait(doneSem, DISPATCH_TIME_FOREVER);
                } else {
                    [writer cancelWriting];
                }

                std::string finishedPath;
                {
                    std::lock_guard<std::mutex> lock(statsMutex);
                    if (writer.status == AVAssetWriterStatusCompleted) {
                        lastCompletedPath = currentFilePath;
                        finishedPath = currentFilePath;
                        lastError.clear();
                    } else if (writer.status == AVAssetWriterStatusFailed && writer.error) {
                        lastError = writer.error.localizedDescription.UTF8String
                            ? writer.error.localizedDescription.UTF8String
                            : "Recording failed";
                    } else if (!sessionStarted) {
                        lastError = "No video frames captured";
                    }
                    currentFilePath.clear();
                }
                if (!finishedPath.empty()) {
                    std::error_code ec;
                    const auto sz = std::filesystem::file_size(finishedPath, ec);
                    if (!ec) {
                        fileBytes.store(static_cast<uint64_t>(sz), std::memory_order_relaxed);
                    }
                }
            }

            if (audioFormatDesc) {
                CFRelease(audioFormatDesc);
                audioFormatDesc = nullptr;
            }
            adaptor = nil;
            videoInput = nil;
            audioInput = nil;
            writer = nil;
            sessionStarted = false;
        }

        finalizing.store(false, std::memory_order_release);
    }
};

MediaRecorder::MediaRecorder()
    : m_impl(std::make_unique<Impl>()) {}

MediaRecorder::~MediaRecorder() {
    cleanup();
}

bool MediaRecorder::init() {
    return m_impl && m_impl->initGL();
}

void MediaRecorder::cleanup() {
    if (!m_impl) return;
    if (m_impl->encoderThread.joinable()) {
        m_impl->recordingActive.store(false, std::memory_order_release);
        m_impl->stopRequested.store(true, std::memory_order_release);
        m_impl->queueCv.notify_all();
        m_impl->encoderThread.join();
    }
    if (m_impl->audioEngine) {
        m_impl->audioEngine->setRecordingCaptureEnabled(false);
        m_impl->audioEngine = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(m_impl->queueMutex);
        while (!m_impl->videoQueue.empty()) {
            if (m_impl->videoQueue.front().pixelBuffer) {
                CVPixelBufferRelease(m_impl->videoQueue.front().pixelBuffer);
            }
            m_impl->videoQueue.pop_front();
        }
    }
    m_impl->cleanupGL();
}

bool MediaRecorder::start(const RecordingParams& params,
                          int width,
                          int height,
                          AudioEngine& audioEngine) {
    if (!m_impl) return false;
    if (m_impl->recordingActive.load(std::memory_order_acquire) || m_impl->encoderThread.joinable()) {
        return false;
    }
    if (!m_impl->glInitialized && !m_impl->initGL()) {
        std::lock_guard<std::mutex> lock(m_impl->statsMutex);
        m_impl->lastError = "Failed to initialize OpenGL recording buffers";
        return false;
    }

    const int recW = std::max(64, width & ~1);
    const int recH = std::max(64, height & ~1);
    const int targetFps = targetFpsForMode(params.fpsMode);
    const int bitrate = bitrateForQuality(params.qualityMode);

    std::string outDir = params.outputDir;
    if (outDir.empty()) {
        outDir = PlatformPaths::defaultRecordingsDir().string();
    }
    std::string pathErr;
    std::string outPath = MediaRecorderCommon::buildUniqueOutputPath(outDir, params.filePrefix, pathErr);
    if (outPath.empty()) {
        std::lock_guard<std::mutex> lock(m_impl->statsMutex);
        m_impl->lastError = pathErr;
        return false;
    }

    @autoreleasepool {
        NSString* nsPath = [NSString stringWithUTF8String:outPath.c_str()];
        if (!nsPath) {
            std::lock_guard<std::mutex> lock(m_impl->statsMutex);
            m_impl->lastError = "Invalid output file path";
            return false;
        }
        NSURL* fileUrl = [NSURL fileURLWithPath:nsPath];
        [[NSFileManager defaultManager] removeItemAtURL:fileUrl error:nil];

        NSError* err = nil;
        AVAssetWriter* writer = [[AVAssetWriter alloc] initWithURL:fileUrl
                                                          fileType:AVFileTypeMPEG4
                                                             error:&err];
        if (!writer || err) {
            std::lock_guard<std::mutex> lock(m_impl->statsMutex);
            m_impl->lastError = err ? err.localizedDescription.UTF8String : "Failed to create AVAssetWriter";
            return false;
        }

        NSDictionary* compressionProps = @{
            AVVideoAverageBitRateKey: @(bitrate),
            AVVideoProfileLevelKey: AVVideoProfileLevelH264HighAutoLevel,
            AVVideoMaxKeyFrameIntervalKey: @(targetFps * 2),
            AVVideoAllowFrameReorderingKey: @NO
        };
        NSDictionary* videoSettings = @{
            AVVideoCodecKey: AVVideoCodecTypeH264,
            AVVideoWidthKey: @(recW),
            AVVideoHeightKey: @(recH),
            AVVideoCompressionPropertiesKey: compressionProps
        };
        AVAssetWriterInput* videoInput = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo
                                                                            outputSettings:videoSettings];
        videoInput.expectsMediaDataInRealTime = YES;

        NSDictionary* pbAttrs = @{
            (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
            (id)kCVPixelBufferWidthKey: @(recW),
            (id)kCVPixelBufferHeightKey: @(recH)
        };
        AVAssetWriterInputPixelBufferAdaptor* adaptor =
            [AVAssetWriterInputPixelBufferAdaptor assetWriterInputPixelBufferAdaptorWithAssetWriterInput:videoInput
                                                                             sourcePixelBufferAttributes:pbAttrs];

        if (![writer canAddInput:videoInput]) {
            std::lock_guard<std::mutex> lock(m_impl->statsMutex);
            m_impl->lastError = "Cannot configure H.264 video track";
            return false;
        }
        [writer addInput:videoInput];

        AVAssetWriterInput* audioInput = nil;
        CMAudioFormatDescriptionRef audioFmt = nullptr;
        const double inSR = audioEngine.getSampleRate();
        const int targetSR = MediaRecorderCommon::chooseAacSampleRate(inSR);

        if (params.recordAudio) {
            AudioChannelLayout acl{};
            acl.mChannelLayoutTag = kAudioChannelLayoutTag_Stereo;
            NSDictionary* audioSettings = @{
                AVFormatIDKey: @(kAudioFormatMPEG4AAC),
                AVSampleRateKey: @(targetSR),
                AVNumberOfChannelsKey: @(2),
                AVEncoderBitRateKey: @(256000),
                AVChannelLayoutKey: [NSData dataWithBytes:&acl length:sizeof(acl)]
            };
            audioInput = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio
                                                            outputSettings:audioSettings];
            audioInput.expectsMediaDataInRealTime = YES;
            if ([writer canAddInput:audioInput]) {
                [writer addInput:audioInput];

                AudioStreamBasicDescription asbd{};
                asbd.mSampleRate = static_cast<Float64>(targetSR);
                asbd.mFormatID = kAudioFormatLinearPCM;
                asbd.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
                asbd.mFramesPerPacket = 1;
                asbd.mChannelsPerFrame = 2;
                asbd.mBitsPerChannel = 32;
                asbd.mBytesPerFrame = 8;
                asbd.mBytesPerPacket = 8;
                OSStatus fmtErr = CMAudioFormatDescriptionCreate(kCFAllocatorDefault,
                                                                 &asbd,
                                                                 0, nullptr,
                                                                 0, nullptr,
                                                                 nullptr,
                                                                 &audioFmt);
                if (fmtErr != noErr || !audioFmt) {
                    if (audioFmt) CFRelease(audioFmt);
                    std::lock_guard<std::mutex> lock(m_impl->statsMutex);
                    m_impl->lastError = "Failed to create audio format description";
                    return false;
                }
            } else {
                audioInput = nil;
            }
        }

        if (![writer startWriting]) {
            if (audioFmt) CFRelease(audioFmt);
            std::lock_guard<std::mutex> lock(m_impl->statsMutex);
            m_impl->lastError = writer.error && writer.error.localizedDescription.UTF8String
                ? writer.error.localizedDescription.UTF8String
                : "Failed to start MP4 writer";
            return false;
        }

        m_impl->writer = writer;
        m_impl->videoInput = videoInput;
        m_impl->adaptor = adaptor;
        m_impl->audioInput = audioInput;
        m_impl->audioFormatDesc = audioFmt;
        m_impl->activeW = recW;
        m_impl->activeH = recH;
        m_impl->activeFps = targetFps;
        m_impl->activeRecordAudio = (audioInput != nil);
        m_impl->inputSampleRate = inSR;
        m_impl->targetAudioRate = targetSR;
        m_impl->resamplePhase = 0.0;
        m_impl->totalAudioFramesWritten = 0;
        m_impl->sessionStarted = false;
        m_impl->prevVideoPtsTicks = -1;
        m_impl->audioEngine = &audioEngine;
        m_impl->slotValid[0] = false;
        m_impl->slotValid[1] = false;
        m_impl->writeIdx = 0;
        m_impl->hasNextCaptureDue = false;
        m_impl->writtenFrames.store(0, std::memory_order_relaxed);
        m_impl->droppedFrames.store(0, std::memory_order_relaxed);
        m_impl->fileBytes.store(0, std::memory_order_relaxed);
        m_impl->startSteadySec = Impl::hostNowSec();
        m_impl->stopRequested.store(false, std::memory_order_relaxed);
        m_impl->finalizing.store(false, std::memory_order_relaxed);

        {
            std::lock_guard<std::mutex> lock(m_impl->statsMutex);
            m_impl->currentFilePath = outPath;
            m_impl->lastError.clear();
        }

        // Wait for first captured video frame before enabling audio capture so t0 aligns cleanly
        audioEngine.setRecordingCaptureEnabled(false);

        m_impl->recordingActive.store(true, std::memory_order_release);
        m_impl->encoderThread = std::thread([impl = m_impl.get()]() {
            impl->encoderLoop();
        });
        return true;
    }
}

bool MediaRecorder::stop(AudioEngine& audioEngine) {
    if (!m_impl) return false;
    const bool wasActive = m_impl->recordingActive.exchange(false, std::memory_order_release);
    if (!wasActive && !m_impl->encoderThread.joinable()) {
        return false;
    }

    audioEngine.setRecordingCaptureEnabled(false);
    m_impl->finalizing.store(true, std::memory_order_release);
    m_impl->stopRequested.store(true, std::memory_order_release);
    m_impl->queueCv.notify_all();

    if (m_impl->encoderThread.joinable()) {
        m_impl->encoderThread.join();
    }
    m_impl->audioEngine = nullptr;
    m_impl->slotValid[0] = false;
    m_impl->slotValid[1] = false;
    m_impl->hasNextCaptureDue = false;
    return true;
}

bool MediaRecorder::isRecording() const {
    return m_impl && m_impl->recordingActive.load(std::memory_order_acquire);
}

int MediaRecorder::captureWidth() const {
    return m_impl ? m_impl->activeW : 0;
}

int MediaRecorder::captureHeight() const {
    return m_impl ? m_impl->activeH : 0;
}

RecordingStats MediaRecorder::stats() const {
    RecordingStats s;
    if (!m_impl) return s;

    s.isRecording = m_impl->recordingActive.load(std::memory_order_acquire);
    s.isFinalizing = m_impl->finalizing.load(std::memory_order_acquire);
    s.writtenFrames = m_impl->writtenFrames.load(std::memory_order_relaxed);
    s.droppedFrames = m_impl->droppedFrames.load(std::memory_order_relaxed);
    s.fileBytes = m_impl->fileBytes.load(std::memory_order_relaxed);
    s.width = m_impl->activeW;
    s.height = m_impl->activeH;
    s.targetFps = m_impl->activeFps;
    s.audioActive = m_impl->activeRecordAudio;
    if (s.isRecording) {
        s.elapsedSeconds = std::max(0.0, Impl::hostNowSec() - m_impl->startSteadySec);
    }

    std::lock_guard<std::mutex> lock(m_impl->statsMutex);
    s.currentFilePath = m_impl->currentFilePath;
    s.lastCompletedPath = m_impl->lastCompletedPath;
    s.lastError = m_impl->lastError;
    return s;
}

bool MediaRecorder::beginOffscreenRender(int& outW, int& outH) {
    if (!m_impl || !m_impl->recordingActive.load(std::memory_order_acquire)) return false;
    if (!m_impl->ensureRenderTarget(m_impl->activeW, m_impl->activeH)) return false;

    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &m_impl->offPrevReadFbo);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &m_impl->offPrevDrawFbo);
    glGetIntegerv(GL_READ_BUFFER, &m_impl->offPrevReadBuf);

    glBindFramebuffer(GL_FRAMEBUFFER, m_impl->renderFbo);
    glViewport(0, 0, m_impl->renderW, m_impl->renderH);
    outW = m_impl->renderW;
    outH = m_impl->renderH;
    return true;
}

void MediaRecorder::endOffscreenRenderAndCapture(GLuint targetDrawFbo,
                                                 int targetW,
                                                 int targetH,
                                                 bool blitToTarget,
                                                 double nowSteadySec) {
    if (!m_impl) return;

    m_impl->captureFromRenderTexture(nowSteadySec);

    if (blitToTarget && targetW > 0 && targetH > 0 && m_impl->renderFbo) {
        int dstX0 = 0, dstY0 = 0, dstX1 = targetW, dstY1 = targetH;
        if (m_impl->renderW != targetW || m_impl->renderH != targetH) {
            const float scale = std::min(static_cast<float>(targetW) / static_cast<float>(m_impl->renderW),
                                         static_cast<float>(targetH) / static_cast<float>(m_impl->renderH));
            const int fitW = std::max(1, static_cast<int>(std::lround(m_impl->renderW * scale)));
            const int fitH = std::max(1, static_cast<int>(std::lround(m_impl->renderH * scale)));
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

        glBindFramebuffer(GL_READ_FRAMEBUFFER, m_impl->renderFbo);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, targetDrawFbo);
        glBlitFramebuffer(0, 0, m_impl->renderW, m_impl->renderH,
                          dstX0, dstY0, dstX1, dstY1,
                          GL_COLOR_BUFFER_BIT, GL_LINEAR);
    }

    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(m_impl->offPrevReadFbo));
    glReadBuffer(static_cast<GLenum>(m_impl->offPrevReadBuf));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(m_impl->offPrevDrawFbo));
}

void MediaRecorder::captureFromFramebuffer(GLint srcFbo, int srcW, int srcH, double nowSteadySec) {
    if (!m_impl || !m_impl->recordingActive.load(std::memory_order_acquire)) return;
    if (srcW <= 0 || srcH <= 0) return;
    if (!m_impl->shouldCaptureFrame(nowSteadySec)) return;
    if (!m_impl->ensureRenderTarget(m_impl->activeW, m_impl->activeH)) return;

    GLint prevDrawFbo = 0, prevReadFbo = 0, prevReadBuf = GL_BACK;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDrawFbo);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);
    glGetIntegerv(GL_READ_BUFFER, &prevReadBuf);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(srcFbo));
    glReadBuffer(srcFbo == 0 ? GL_BACK : GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_impl->renderFbo);
    glBlitFramebuffer(0, 0, srcW, srcH,
                      0, 0, m_impl->renderW, m_impl->renderH,
                      GL_COLOR_BUFFER_BIT, GL_LINEAR);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));
    glReadBuffer(static_cast<GLenum>(prevReadBuf));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDrawFbo));

    m_impl->captureFromRenderTexture(nowSteadySec, /*skipPaceCheck=*/true);
}

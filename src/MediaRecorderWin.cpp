#ifdef _WIN32

#include "MediaRecorder.h"
#include "MediaRecorderCommon.h"
#include "AudioEngine.h"
#include "PlatformPaths.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>

#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <mutex>
#include <thread>
#include <vector>

namespace {

const char* kCapFlipVertShaderWin = R"(
#version 150
in vec2 inPos;
out vec2 vUV;
void main() {
    gl_Position = vec4(inPos, 0.0, 1.0);
    vec2 uv = inPos * 0.5 + 0.5;
    vUV = vec2(uv.x, 1.0 - uv.y);
}
)";

const char* kCapFlipFragShaderWin = R"(
#version 150
in vec2 vUV;
out vec4 fragColor;
uniform sampler2D uSrcTex;
void main() {
    vec3 rgb = texture(uSrcTex, vUV).rgb;
    fragColor = vec4(rgb.b, rgb.g, rgb.r, 1.0);
}
)";

struct QueuedVideoFrameWin {
    std::vector<uint8_t> bgra;
    double captureSec = 0.0;
};

std::string formatHresultError(const char* stage, HRESULT hr) {
    char buf[160];
    std::snprintf(buf, sizeof(buf), "%s (HRESULT 0x%08lX)", stage, static_cast<unsigned long>(hr));
    return std::string(buf);
}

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

    GLint offPrevReadFbo = 0;
    GLint offPrevDrawFbo = 0;
    GLint offPrevReadBuf = GL_BACK;

    double nextCaptureDueSec = 0.0;
    bool hasNextCaptureDue = false;

    IMFSinkWriter* sinkWriter = nullptr;
    DWORD videoStreamIndex = 0;
    DWORD audioStreamIndex = 0;
    bool mfStarted = false;

    std::atomic<bool> recordingActive{false};
    std::atomic<bool> stopRequested{false};
    std::atomic<bool> finalizing{false};
    bool sessionStarted = false;
    double sessionStartSec = 0.0;
    LONGLONG prevVideoHns = -1;

    int activeW = 0;
    int activeH = 0;
    int activeFps = 60;
    bool activeRecordAudio = true;
    double inputSampleRate = 48000.0;
    int targetAudioRate = 48000;
    double resamplePhase = 0.0;
    int64_t totalAudioFramesWritten = 0;
    std::vector<float> resampledBuf;
    std::vector<int16_t> pcm16Buf;

    AudioEngine* audioEngine = nullptr;
    std::mutex queueMutex;
    std::condition_variable queueCv;
    std::deque<QueuedVideoFrameWin> videoQueue;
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

    static double steadyNowSec() {
        return std::chrono::duration<double>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
    }

    static std::wstring utf8ToWide(const std::string& s) {
        if (s.empty()) return L"";
        int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
        if (len <= 1) return L"";
        std::wstring w(static_cast<size_t>(len - 1), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), len);
        return w;
    }

    static GLuint compileShader(GLenum type, const char* src) {
        GLuint sh = glCreateShader(type);
        glShaderSource(sh, 1, &src, nullptr);
        glCompileShader(sh);
        GLint ok = 0;
        glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
        if (!ok) { glDeleteShader(sh); return 0; }
        return sh;
    }

    bool initGL() {
        if (glInitialized) return true;
        GLuint vs = compileShader(GL_VERTEX_SHADER, kCapFlipVertShaderWin);
        if (!vs) return false;
        GLuint fs = compileShader(GL_FRAGMENT_SHADER, kCapFlipFragShaderWin);
        if (!fs) { glDeleteShader(vs); return false; }
        program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glLinkProgram(program);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint ok = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (!ok) { glDeleteProgram(program); program = 0; return false; }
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
        if (pbos[0] || pbos[1]) { glDeleteBuffers(2, pbos); pbos[0] = pbos[1] = 0; }
        if (capRbo) { glDeleteRenderbuffers(1, &capRbo); capRbo = 0; }
        if (capFbo) { glDeleteFramebuffers(1, &capFbo); capFbo = 0; }
        if (renderTex) { glDeleteTextures(1, &renderTex); renderTex = 0; }
        if (renderFbo) { glDeleteFramebuffers(1, &renderFbo); renderFbo = 0; }
        if (vbo) { glDeleteBuffers(1, &vbo); vbo = 0; }
        if (vao) { glDeleteVertexArrays(1, &vao); vao = 0; }
        if (program) { glDeleteProgram(program); program = 0; }
        renderW = renderH = capW = capH = pboW = pboH = 0;
        slotValid[0] = slotValid[1] = false;
        slotCaptureSec[0] = slotCaptureSec[1] = 0.0;
        writeIdx = 0;
        hasNextCaptureDue = false;
        glInitialized = false;
    }

    bool ensureRenderTarget(int w, int h) {
        if (!glInitialized || w <= 0 || h <= 0) return false;
        if (renderW == w && renderH == h) return true;
        GLint prevDraw = 0, prevRead = 0, prevTex = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevRead);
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
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDraw));
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevRead));
        if (status != GL_FRAMEBUFFER_COMPLETE) return false;
        renderW = w; renderH = h;
        return true;
    }

    bool ensureCaptureStorage(int w, int h) {
        if (!glInitialized || w <= 0 || h <= 0) return false;
        if (capW != w || capH != h) {
            GLint prevDraw = 0, prevRead = 0, prevRbo = 0;
            glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw);
            glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevRead);
            glGetIntegerv(GL_RENDERBUFFER_BINDING, &prevRbo);
            glBindFramebuffer(GL_FRAMEBUFFER, capFbo);
            glBindRenderbuffer(GL_RENDERBUFFER, capRbo);
            glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, capRbo);
            GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
            glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(prevRbo));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDraw));
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevRead));
            if (status != GL_FRAMEBUFFER_COMPLETE) return false;
            capW = w; capH = h;
        }
        if (pboW != w || pboH != h) {
            GLint prevPack = 0;
            glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPack);
            const GLsizeiptr bytes = static_cast<GLsizeiptr>(w) * static_cast<GLsizeiptr>(h) * 4;
            for (int i = 0; i < 2; ++i) {
                glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos[i]);
                glBufferData(GL_PIXEL_PACK_BUFFER, bytes, nullptr, GL_STREAM_READ);
                slotValid[i] = false;
            }
            glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(prevPack));
            pboW = w; pboH = h; writeIdx = 0;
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
        if (nowSteadySec + 0.002 < nextCaptureDueSec) return false;
        nextCaptureDueSec += interval;
        if (nowSteadySec - nextCaptureDueSec > interval * 2.0) nextCaptureDueSec = nowSteadySec + interval;
        return true;
    }

    void captureFromRenderTexture(double nowSteadySec, bool skipPaceCheck = false) {
        if (!recordingActive.load(std::memory_order_acquire)) return;
        if (!skipPaceCheck && !shouldCaptureFrame(nowSteadySec)) return;
        if (!ensureCaptureStorage(activeW, activeH)) return;

        GLint prevDraw = 0, prevRead = 0, prevReadBuf = GL_BACK, prevPack = 0, prevAlign = 4;
        GLint prevProg = 0, prevVao = 0, prevTexUnit = GL_TEXTURE0, prevVp[4] = {};
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw);
        glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevRead);
        glGetIntegerv(GL_READ_BUFFER, &prevReadBuf);
        glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prevPack);
        glGetIntegerv(GL_PACK_ALIGNMENT, &prevAlign);
        glGetIntegerv(GL_CURRENT_PROGRAM, &prevProg);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGetIntegerv(GL_ACTIVE_TEXTURE, &prevTexUnit);
        glGetIntegerv(GL_VIEWPORT, prevVp);
        const GLboolean prevBlend = glIsEnabled(GL_BLEND);
        const GLboolean prevDepth = glIsEnabled(GL_DEPTH_TEST);
        const GLboolean prevScissor = glIsEnabled(GL_SCISSOR_TEST);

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

        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, capFbo);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
        glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos[writeIdx]);
        glReadPixels(0, 0, capW, capH, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        slotValid[writeIdx] = true;
        slotCaptureSec[writeIdx] = steadyNowSec();

        const int readIdx = 1 - writeIdx;
        if (slotValid[readIdx]) {
            glBindBuffer(GL_PIXEL_PACK_BUFFER, pbos[readIdx]);
            const void* mapped = glMapBuffer(GL_PIXEL_PACK_BUFFER, GL_READ_ONLY);
            if (mapped) {
                const size_t bytes = static_cast<size_t>(capW) * static_cast<size_t>(capH) * 4u;
                QueuedVideoFrameWin frame;
                frame.bgra.resize(bytes);
                std::memcpy(frame.bgra.data(), mapped, bytes);
                frame.captureSec = slotCaptureSec[readIdx];
                glUnmapBuffer(GL_PIXEL_PACK_BUFFER);

                bool queued = false;
                {
                    std::lock_guard<std::mutex> lock(queueMutex);
                    if (videoQueue.size() < kMaxQueuedFrames) {
                        videoQueue.push_back(std::move(frame));
                        queued = true;
                    }
                }
                if (queued) queueCv.notify_one();
                else droppedFrames.fetch_add(1, std::memory_order_relaxed);
            }
        }
        writeIdx = 1 - writeIdx;

        glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(prevPack));
        glPixelStorei(GL_PACK_ALIGNMENT, prevAlign);
        glUseProgram(static_cast<GLuint>(prevProg));
        glBindVertexArray(static_cast<GLuint>(prevVao));
        glActiveTexture(static_cast<GLenum>(prevTexUnit));
        if (prevBlend) glEnable(GL_BLEND); else glDisable(GL_BLEND);
        if (prevDepth) glEnable(GL_DEPTH_TEST); else glDisable(GL_DEPTH_TEST);
        if (prevScissor) glEnable(GL_SCISSOR_TEST); else glDisable(GL_SCISSOR_TEST);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevRead));
        glReadBuffer(static_cast<GLenum>(prevReadBuf));
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDraw));
        glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
    }

    void appendAudioFrames(const float* interleavedStereo, size_t frameCount) {
        if (!sessionStarted || !activeRecordAudio || !sinkWriter || !interleavedStereo || frameCount == 0) {
            return;
        }

        MediaRecorderCommon::resampleStereoLinear(interleavedStereo,
                                                  frameCount,
                                                  inputSampleRate,
                                                  targetAudioRate,
                                                  resamplePhase,
                                                  resampledBuf);
        const size_t totalOut = resampledBuf.size() / 2u;
        if (totalOut == 0) return;

        // Re-anchor sample clock if PortAudio paused/resumed (> 80 ms gap)
        const double expectedSec = std::max(0.0, steadyNowSec() - sessionStartSec);
        const double writtenSec = static_cast<double>(totalAudioFramesWritten) / static_cast<double>(targetAudioRate);
        const double chunkSec = static_cast<double>(totalOut) / static_cast<double>(targetAudioRate);
        if (totalAudioFramesWritten == 0 && expectedSec > chunkSec) {
            totalAudioFramesWritten = static_cast<int64_t>(std::llround(
                std::max(0.0, expectedSec - chunkSec) * static_cast<double>(targetAudioRate)));
        } else if (std::fabs((expectedSec - chunkSec) - writtenSec) > 0.080) {
            const int64_t aligned = static_cast<int64_t>(std::llround(
                std::max(0.0, expectedSec - chunkSec) * static_cast<double>(targetAudioRate)));
            if (aligned > totalAudioFramesWritten) {
                totalAudioFramesWritten = aligned;
            }
        }

        // Media Foundation's AAC encoder MFT requires 16-bit signed integer PCM input
        const size_t sampleCount = totalOut * 2u;
        pcm16Buf.resize(sampleCount);
        for (size_t i = 0; i < sampleCount; ++i) {
            const float clamped = std::clamp(resampledBuf[i], -1.0f, 1.0f);
            pcm16Buf[i] = static_cast<int16_t>(std::lrintf(clamped * 32767.0f));
        }

        const DWORD aBytes = static_cast<DWORD>(sampleCount * sizeof(int16_t));
        IMFMediaBuffer* aBuf = nullptr;
        IMFSample* aSample = nullptr;
        if (SUCCEEDED(MFCreateMemoryBuffer(aBytes, &aBuf))) {
            BYTE* dst = nullptr;
            if (SUCCEEDED(aBuf->Lock(&dst, nullptr, nullptr))) {
                std::memcpy(dst, pcm16Buf.data(), aBytes);
                aBuf->Unlock();
                aBuf->SetCurrentLength(aBytes);
            }
            if (SUCCEEDED(MFCreateSample(&aSample))) {
                aSample->AddBuffer(aBuf);
                const LONGLONG aHns = (totalAudioFramesWritten * 10000000LL) / targetAudioRate;
                const LONGLONG aDur = (static_cast<LONGLONG>(totalOut) * 10000000LL) / targetAudioRate;
                aSample->SetSampleTime(aHns);
                aSample->SetSampleDuration(aDur);
                if (SUCCEEDED(sinkWriter->WriteSample(audioStreamIndex, aSample))) {
                    totalAudioFramesWritten += static_cast<int64_t>(totalOut);
                }
                aSample->Release();
            }
            aBuf->Release();
        }
    }

    void encoderLoop() {
        const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool comInitialized = SUCCEEDED(comHr);
        std::vector<float> audioChunk(16384 * 2, 0.0f);
        bool writerFailed = false;
        std::string failureMessage;

        while (true) {
            QueuedVideoFrameWin vFrame;
            bool hasVideo = false;
            bool shouldExit = false;

            {
                std::unique_lock<std::mutex> lock(queueMutex);
                queueCv.wait_for(lock, std::chrono::milliseconds(8), [&]() {
                    return !videoQueue.empty() || stopRequested.load(std::memory_order_acquire);
                });
                if (!videoQueue.empty()) {
                    vFrame = std::move(videoQueue.front());
                    videoQueue.pop_front();
                    hasVideo = true;
                } else if (stopRequested.load(std::memory_order_acquire)) {
                    shouldExit = true;
                }
            }

            if (hasVideo && sinkWriter && !writerFailed) {
                if (!sessionStarted) {
                    const HRESULT beginHr = sinkWriter->BeginWriting();
                    if (FAILED(beginHr)) {
                        writerFailed = true;
                        failureMessage = formatHresultError("Failed to begin MP4 writing", beginHr);
                        recordingActive.store(false, std::memory_order_release);
                    } else {
                        sessionStarted = true;
                        sessionStartSec = vFrame.captureSec;
                        prevVideoHns = -1;
                        if (activeRecordAudio && audioEngine) {
                            audioEngine->setRecordingCaptureEnabled(true);
                        }
                    }
                }

                if (sessionStarted && !writerFailed) {
                    const double relSec = std::max(0.0, vFrame.captureSec - sessionStartSec);
                    LONGLONG hns = static_cast<LONGLONG>(std::llround(relSec * 10000000.0));
                    if (hns <= prevVideoHns) hns = prevVideoHns + 10000;
                    const LONGLONG durHns = 10000000LL / std::max(1, activeFps);

                    IMFSample* sample = nullptr;
                    IMFMediaBuffer* buffer = nullptr;
                    const DWORD bytes = static_cast<DWORD>(vFrame.bgra.size());
                    if (SUCCEEDED(MFCreateMemoryBuffer(bytes, &buffer))) {
                        BYTE* dst = nullptr;
                        if (SUCCEEDED(buffer->Lock(&dst, nullptr, nullptr))) {
                            std::memcpy(dst, vFrame.bgra.data(), bytes);
                            buffer->Unlock();
                            buffer->SetCurrentLength(bytes);
                        }
                        if (SUCCEEDED(MFCreateSample(&sample))) {
                            sample->AddBuffer(buffer);
                            sample->SetSampleTime(hns);
                            sample->SetSampleDuration(durHns);
                            if (SUCCEEDED(sinkWriter->WriteSample(videoStreamIndex, sample))) {
                                prevVideoHns = hns;
                                writtenFrames.fetch_add(1, std::memory_order_relaxed);
                            } else {
                                droppedFrames.fetch_add(1, std::memory_order_relaxed);
                            }
                            sample->Release();
                        }
                        buffer->Release();
                    }
                }
            }

            if (sessionStarted && !writerFailed && activeRecordAudio && audioEngine && sinkWriter) {
                const size_t got = audioEngine->consumeRecordingStereoPcm(audioChunk.data(), 16384);
                if (got > 0) {
                    appendAudioFrames(audioChunk.data(), got);
                }
            }

            if (sinkWriter && sessionStarted && !writerFailed) {
                std::error_code ec;
                std::string pathCopy;
                { std::lock_guard<std::mutex> lock(statsMutex); pathCopy = currentFilePath; }
                if (!pathCopy.empty()) {
                    const auto sz = std::filesystem::file_size(PlatformPaths::pathFromUtf8(pathCopy), ec);
                    if (!ec) fileBytes.store(static_cast<uint64_t>(sz), std::memory_order_relaxed);
                }
            }

            if (shouldExit || writerFailed) break;
        }

        // Drain any remaining buffered audio before finalizing
        if (sessionStarted && !writerFailed && activeRecordAudio && audioEngine && sinkWriter) {
            const size_t tail = audioEngine->consumeRecordingStereoPcm(audioChunk.data(), 16384);
            if (tail > 0) {
                appendAudioFrames(audioChunk.data(), tail);
            }
        }

        HRESULT finalizeHr = S_OK;
        if (sinkWriter) {
            if (sessionStarted && !writerFailed) {
                finalizeHr = sinkWriter->Finalize();
                if (FAILED(finalizeHr)) {
                    writerFailed = true;
                    failureMessage = formatHresultError("Failed to finalize MP4 recording", finalizeHr);
                }
            }
            sinkWriter->Release();
            sinkWriter = nullptr;
        }

        std::string finishedPath;
        {
            std::lock_guard<std::mutex> lock(statsMutex);
            if (sessionStarted && !writerFailed && SUCCEEDED(finalizeHr)) {
                lastCompletedPath = currentFilePath;
                finishedPath = currentFilePath;
                lastError.clear();
            } else if (!failureMessage.empty()) {
                lastError = failureMessage;
            } else if (!sessionStarted) {
                lastError = "No video frames captured";
            }
            currentFilePath.clear();
        }
        if (!finishedPath.empty()) {
            std::error_code ec;
            const auto sz = std::filesystem::file_size(PlatformPaths::pathFromUtf8(finishedPath), ec);
            if (!ec) fileBytes.store(static_cast<uint64_t>(sz), std::memory_order_relaxed);
        }

        sessionStarted = false;
        if (comInitialized) {
            CoUninitialize();
        }
        finalizing.store(false, std::memory_order_release);
    }
};

MediaRecorder::MediaRecorder() : m_impl(std::make_unique<Impl>()) {}
MediaRecorder::~MediaRecorder() { cleanup(); }
bool MediaRecorder::init() { return m_impl && m_impl->initGL(); }

void MediaRecorder::cleanup() {
    if (!m_impl) return;
    if (m_impl->encoderThread.joinable()) {
        m_impl->recordingActive.store(false, std::memory_order_release);
        m_impl->stopRequested.store(true, std::memory_order_release);
        m_impl->queueCv.notify_all();
        m_impl->encoderThread.join();
    }
    if (m_impl->mfStarted) {
        MFShutdown();
        m_impl->mfStarted = false;
    }
    if (m_impl->audioEngine) {
        m_impl->audioEngine->setRecordingCaptureEnabled(false);
        m_impl->audioEngine = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(m_impl->queueMutex);
        m_impl->videoQueue.clear();
    }
    m_impl->cleanupGL();
}

bool MediaRecorder::start(const RecordingParams& params, int width, int height, AudioEngine& audioEngine) {
    if (!m_impl) return false;
    if (m_impl->recordingActive.load(std::memory_order_acquire) || m_impl->encoderThread.joinable()) return false;
    if (!m_impl->glInitialized && !m_impl->initGL()) {
        std::lock_guard<std::mutex> lock(m_impl->statsMutex);
        m_impl->lastError = "Failed to initialize OpenGL recording buffers";
        return false;
    }

    const int recW = std::max(64, width & ~1);
    const int recH = std::max(64, height & ~1);
    const int targetFps = targetFpsForMode(params.fpsMode);
    const int bitrate = bitrateForQuality(params.qualityMode);

    std::string outDir = params.outputDir.empty() ? PlatformPaths::pathToUtf8(PlatformPaths::defaultRecordingsDir()) : params.outputDir;
    std::string pathErr;
    std::string outPath = MediaRecorderCommon::buildUniqueOutputPath(outDir, params.filePrefix, pathErr);
    if (outPath.empty()) {
        std::lock_guard<std::mutex> lock(m_impl->statsMutex);
        m_impl->lastError = pathErr;
        return false;
    }

    auto failStart = [&](const std::string& msg) {
        if (m_impl->sinkWriter) {
            m_impl->sinkWriter->Release();
            m_impl->sinkWriter = nullptr;
        }
        if (m_impl->mfStarted) {
            MFShutdown();
            m_impl->mfStarted = false;
        }
        std::lock_guard<std::mutex> lock(m_impl->statsMutex);
        m_impl->lastError = msg;
        return false;
    };

    if (!m_impl->mfStarted) {
        const HRESULT mfHr = MFStartup(MF_VERSION);
        if (FAILED(mfHr)) {
            return failStart(formatHresultError("MFStartup failed", mfHr));
        }
        m_impl->mfStarted = true;
    }

    IMFAttributes* attrs = nullptr;
    MFCreateAttributes(&attrs, 1);
    if (attrs) attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);

    std::wstring wPath = Impl::utf8ToWide(outPath);
    HRESULT hr = MFCreateSinkWriterFromURL(wPath.c_str(), nullptr, attrs, &m_impl->sinkWriter);
    if (attrs) attrs->Release();
    if (FAILED(hr) || !m_impl->sinkWriter) {
        return failStart(formatHresultError("Failed to create MP4 sink writer", hr));
    }

    IMFMediaType* vOut = nullptr;
    hr = MFCreateMediaType(&vOut);
    if (FAILED(hr) || !vOut) return failStart(formatHresultError("Failed to create video output type", hr));
    vOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    vOut->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    vOut->SetUINT32(MF_MT_AVG_BITRATE, static_cast<UINT32>(bitrate));
    vOut->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(vOut, MF_MT_FRAME_SIZE, static_cast<UINT32>(recW), static_cast<UINT32>(recH));
    MFSetAttributeRatio(vOut, MF_MT_FRAME_RATE, static_cast<UINT32>(targetFps), 1);
    MFSetAttributeRatio(vOut, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    hr = m_impl->sinkWriter->AddStream(vOut, &m_impl->videoStreamIndex);
    vOut->Release();
    if (FAILED(hr)) return failStart(formatHresultError("Failed to add H.264 video stream", hr));

    IMFMediaType* vIn = nullptr;
    hr = MFCreateMediaType(&vIn);
    if (FAILED(hr) || !vIn) return failStart(formatHresultError("Failed to create video input type", hr));
    vIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    vIn->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    vIn->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(vIn, MF_MT_FRAME_SIZE, static_cast<UINT32>(recW), static_cast<UINT32>(recH));
    MFSetAttributeRatio(vIn, MF_MT_FRAME_RATE, static_cast<UINT32>(targetFps), 1);
    MFSetAttributeRatio(vIn, MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    vIn->SetUINT32(MF_MT_DEFAULT_STRIDE, static_cast<UINT32>(recW * 4));
    hr = m_impl->sinkWriter->SetInputMediaType(m_impl->videoStreamIndex, vIn, nullptr);
    vIn->Release();
    if (FAILED(hr)) return failStart(formatHresultError("Failed to set RGB32 video input type", hr));

    const double inSR = audioEngine.getSampleRate();
    const int targetSR = MediaRecorderCommon::chooseAacSampleRate(inSR);
    bool audioReady = false;
    if (params.recordAudio) {
        IMFMediaType* aOut = nullptr;
        hr = MFCreateMediaType(&aOut);
        if (FAILED(hr) || !aOut) return failStart(formatHresultError("Failed to create audio output type", hr));
        aOut->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        aOut->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
        aOut->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        aOut->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, static_cast<UINT32>(targetSR));
        aOut->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        aOut->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, 32000);
        hr = m_impl->sinkWriter->AddStream(aOut, &m_impl->audioStreamIndex);
        aOut->Release();
        if (FAILED(hr)) return failStart(formatHresultError("Failed to add AAC audio stream", hr));

        IMFMediaType* aIn = nullptr;
        hr = MFCreateMediaType(&aIn);
        if (FAILED(hr) || !aIn) return failStart(formatHresultError("Failed to create audio input type", hr));
        aIn->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        aIn->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
        aIn->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        aIn->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, static_cast<UINT32>(targetSR));
        aIn->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        aIn->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
        aIn->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, static_cast<UINT32>(targetSR * 4));
        hr = m_impl->sinkWriter->SetInputMediaType(m_impl->audioStreamIndex, aIn, nullptr);
        aIn->Release();
        if (FAILED(hr)) return failStart(formatHresultError("Failed to set 16-bit PCM audio input type", hr));
        audioReady = true;
    }

    {
        std::lock_guard<std::mutex> lock(m_impl->queueMutex);
        m_impl->videoQueue.clear();
    }
    m_impl->slotValid[0] = false;
    m_impl->slotValid[1] = false;
    m_impl->slotCaptureSec[0] = 0.0;
    m_impl->slotCaptureSec[1] = 0.0;
    m_impl->writeIdx = 0;
    m_impl->hasNextCaptureDue = false;
    m_impl->nextCaptureDueSec = 0.0;

    m_impl->activeW = recW;
    m_impl->activeH = recH;
    m_impl->activeFps = targetFps;
    m_impl->activeRecordAudio = audioReady;
    m_impl->inputSampleRate = inSR;
    m_impl->targetAudioRate = targetSR;
    m_impl->resamplePhase = 0.0;
    m_impl->totalAudioFramesWritten = 0;
    m_impl->sessionStarted = false;
    m_impl->prevVideoHns = -1;
    m_impl->audioEngine = &audioEngine;
    m_impl->startSteadySec = Impl::steadyNowSec();
    m_impl->stopRequested.store(false, std::memory_order_relaxed);
    m_impl->finalizing.store(false, std::memory_order_relaxed);
    m_impl->writtenFrames.store(0, std::memory_order_relaxed);
    m_impl->droppedFrames.store(0, std::memory_order_relaxed);
    m_impl->fileBytes.store(0, std::memory_order_relaxed);
    { std::lock_guard<std::mutex> lock(m_impl->statsMutex); m_impl->currentFilePath = outPath; m_impl->lastError.clear(); }

    audioEngine.setRecordingCaptureEnabled(false);
    m_impl->recordingActive.store(true, std::memory_order_release);
    m_impl->encoderThread = std::thread([impl = m_impl.get()]() { impl->encoderLoop(); });
    return true;
}

bool MediaRecorder::stop(AudioEngine& audioEngine) {
    if (!m_impl) return false;
    const bool wasActive = m_impl->recordingActive.exchange(false, std::memory_order_release);
    if (!wasActive && !m_impl->encoderThread.joinable()) return false;
    audioEngine.setRecordingCaptureEnabled(false);
    m_impl->finalizing.store(true, std::memory_order_release);
    m_impl->stopRequested.store(true, std::memory_order_release);
    m_impl->queueCv.notify_all();
    if (m_impl->encoderThread.joinable()) m_impl->encoderThread.join();
    if (m_impl->mfStarted) {
        MFShutdown();
        m_impl->mfStarted = false;
    }
    {
        std::lock_guard<std::mutex> lock(m_impl->queueMutex);
        m_impl->videoQueue.clear();
    }
    m_impl->audioEngine = nullptr;
    m_impl->slotValid[0] = false;
    m_impl->slotValid[1] = false;
    m_impl->hasNextCaptureDue = false;
    return true;
}

bool MediaRecorder::isRecording() const { return m_impl && m_impl->recordingActive.load(std::memory_order_acquire); }
int MediaRecorder::captureWidth() const { return m_impl ? m_impl->activeW : 0; }
int MediaRecorder::captureHeight() const { return m_impl ? m_impl->activeH : 0; }

RecordingStats MediaRecorder::stats() const {
    RecordingStats s;
    if (!m_impl) return s;
    s.isRecording = m_impl->recordingActive.load(std::memory_order_acquire);
    s.isFinalizing = m_impl->finalizing.load(std::memory_order_acquire);
    s.writtenFrames = m_impl->writtenFrames.load(std::memory_order_relaxed);
    s.droppedFrames = m_impl->droppedFrames.load(std::memory_order_relaxed);
    s.fileBytes = m_impl->fileBytes.load(std::memory_order_relaxed);
    s.width = m_impl->activeW; s.height = m_impl->activeH; s.targetFps = m_impl->activeFps;
    s.audioActive = m_impl->activeRecordAudio;
    if (s.isRecording) s.elapsedSeconds = std::max(0.0, Impl::steadyNowSec() - m_impl->startSteadySec);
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
    outW = m_impl->renderW; outH = m_impl->renderH;
    return true;
}

void MediaRecorder::endOffscreenRenderAndCapture(GLuint targetDrawFbo, int targetW, int targetH, bool blitToTarget, double nowSteadySec) {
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

            const GLboolean prevScissor = glIsEnabled(GL_SCISSOR_TEST);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, targetDrawFbo);
            glViewport(0, 0, targetW, targetH);
            glDisable(GL_SCISSOR_TEST);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
            if (prevScissor) glEnable(GL_SCISSOR_TEST);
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
    if (!m_impl || !m_impl->recordingActive.load(std::memory_order_acquire) || srcW <= 0 || srcH <= 0) return;
    if (!m_impl->shouldCaptureFrame(nowSteadySec)) return;
    if (!m_impl->ensureRenderTarget(m_impl->activeW, m_impl->activeH)) return;
    GLint prevDraw = 0, prevRead = 0, prevReadBuf = GL_BACK;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &prevDraw);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevRead);
    glGetIntegerv(GL_READ_BUFFER, &prevReadBuf);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(srcFbo));
    glReadBuffer(srcFbo == 0 ? GL_BACK : GL_COLOR_ATTACHMENT0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, m_impl->renderFbo);
    glBlitFramebuffer(0, 0, srcW, srcH, 0, 0, m_impl->renderW, m_impl->renderH, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevRead));
    glReadBuffer(static_cast<GLenum>(prevReadBuf));
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(prevDraw));
    m_impl->captureFromRenderTexture(nowSteadySec, /*skipPaceCheck=*/true);
}

#endif // _WIN32

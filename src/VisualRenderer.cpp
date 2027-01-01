#include "VisualRenderer.h"
#include <iostream>
#include <vector>

static const char* vertexShaderSource = R"(
#version 150
in vec2 inPos;
out vec2 vUV;

void main() {
    vUV = inPos * 0.5 + 0.5;
    gl_Position = vec4(inPos, 0.0, 1.0);
}
)";

static const char* fragmentShaderSource = R"(
#version 150
in vec2 vUV;
out vec4 fragColor;

uniform vec2 uResolution;

// vz.bfgener8r 1 uniforms
uniform float uTime1;
uniform int   uBasis1;
uniform float uZoom1;
uniform float uSpeed1;
uniform int   uOctaves1;
uniform float uLacunarity1;
uniform float uGain1;
uniform float uSeed1;

// vz.bfgener8r 2 uniforms
uniform float uTime2;
uniform int   uBasis2;
uniform float uZoom2;
uniform float uSpeed2;
uniform int   uOctaves2;
uniform float uLacunarity2;
uniform float uGain2;
uniform float uSeed2;

// vz.modemixr uniforms
uniform int   uMixMode;
uniform float uMixAmount;

// vz.2tonr uniforms
uniform vec3  uColor1;
uniform vec3  uColor2;
uniform float uMidpoint;
uniform float uThreshold;
uniform float uInvert;
uniform float uFlash;
uniform float uAlpha;

// --- Clean 3D Continuous Gradient Noise Math (Smooth Omnidirectional Evolution) ---

// Pseudo-random 3D unit gradient vector on sphere
vec3 grad3D(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973) + vec3(0.113, 0.227, 0.331));
    p += dot(p, p.yzx + 33.33);
    float theta = fract((p.x + p.y) * p.z) * 6.2831853;
    float z = fract((p.y + p.z) * p.x) * 2.0 - 1.0;
    float r = sqrt(max(0.0, 1.0 - z * z));
    return vec3(r * cos(theta), r * sin(theta), z);
}

// 3D Continuous Gradient Noise (C2 continuous, non-zero derivatives along all axes)
float gradientNoise3D(vec3 x) {
    vec3 p = floor(x);
    vec3 f = fract(x);
    // Quintic Hermite interpolant: f^3 * (f * (f * 6 - 15) + 10)
    vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);

    float d000 = dot(grad3D(p + vec3(0.0, 0.0, 0.0)), f - vec3(0.0, 0.0, 0.0));
    float d100 = dot(grad3D(p + vec3(1.0, 0.0, 0.0)), f - vec3(1.0, 0.0, 0.0));
    float d010 = dot(grad3D(p + vec3(0.0, 1.0, 0.0)), f - vec3(0.0, 1.0, 0.0));
    float d110 = dot(grad3D(p + vec3(1.0, 1.0, 0.0)), f - vec3(1.0, 1.0, 0.0));
    float d001 = dot(grad3D(p + vec3(0.0, 0.0, 1.0)), f - vec3(0.0, 0.0, 1.0));
    float d101 = dot(grad3D(p + vec3(1.0, 0.0, 1.0)), f - vec3(1.0, 0.0, 1.0));
    float d011 = dot(grad3D(p + vec3(0.0, 1.0, 1.0)), f - vec3(0.0, 1.0, 1.0));
    float d111 = dot(grad3D(p + vec3(1.0, 1.0, 1.0)), f - vec3(1.0, 1.0, 1.0));

    float x00 = mix(d000, d100, u.x);
    float x10 = mix(d010, d110, u.x);
    float x01 = mix(d001, d101, u.x);
    float x11 = mix(d011, d111, u.x);

    float y0 = mix(x00, x10, u.y);
    float y1 = mix(x01, x11, u.y);

    return clamp(mix(y0, y1, u.z) * 0.95 + 0.5, 0.0, 1.0);
}

// Multi-directional orbital Voronoi (decorrelated by seed)
vec2 voronoiOrbital(vec2 uv, float t, float seedVal) {
    vec2 n = floor(uv);
    vec2 f = fract(uv);
    float d1 = 8.0;
    float d2 = 8.0;

    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            vec2 g = vec2(float(i), float(j));
            vec3 seedP = fract(vec3(n + g, 13.0 + seedVal * 11.7) * vec3(0.1031, 0.1030, 0.0973) + vec3(0.1, 0.2, 0.3));
            seedP += dot(seedP, seedP.yzx + 33.33);
            float seed = fract((seedP.x + seedP.y) * seedP.z);

            float angle = t * 1.1 + seed * 6.2831853;
            float radius = 0.32 + 0.15 * sin(t * 0.7 + seed * 9.0);
            vec2 o = vec2(0.5) + vec2(cos(angle), sin(angle)) * radius;

            vec2 r = g + o - f;
            float d = dot(r, r);
            if (d < d1) {
                d2 = d1;
                d1 = d;
            } else if (d < d2) {
                d2 = d;
            }
        }
    }
    return vec2(sqrt(d1), sqrt(d2));
}

// Smooth Voronoi with multi-directional phase (decorrelated by seed)
float voronoiSmoothOrbital(vec2 uv, float t, float seedVal) {
    vec2 n = floor(uv);
    vec2 f = fract(uv);
    float d = 0.0;
    float w = 0.0;

    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            vec2 g = vec2(float(i), float(j));
            vec3 seedP = fract(vec3(n + g, 27.0 + seedVal * 17.3) * vec3(0.1031, 0.1030, 0.0973) + vec3(0.1, 0.2, 0.3));
            seedP += dot(seedP, seedP.yzx + 33.33);
            float seed = fract((seedP.x + seedP.y) * seedP.z);

            float angle = t * 1.1 + seed * 6.2831853;
            float radius = 0.32 + 0.15 * sin(t * 0.7 + seed * 9.0);
            vec2 o = vec2(0.5) + vec2(cos(angle), sin(angle)) * radius;

            vec2 r = g + o - f;
            float dist = length(r);
            float weight = exp(-7.0 * dist);
            d += dist * weight;
            w += weight;
        }
    }
    return d / (w + 0.0001);
}

// 3D Fractal Brownian Motion with 3D octave decorrelation & seed offset
float evalFbm(vec2 p, float t, vec3 seedOffset, int octaves, float lacunarity, float gain) {
    float val = 0.0;
    float amp = 0.5;
    float total = 0.0;
    vec3 pos = vec3(p, t * 0.35) + seedOffset;

    const mat3 rot = mat3(
         0.00,  0.80,  0.60,
        -0.80,  0.36, -0.48,
        -0.60, -0.48,  0.64
    );

    for (int i = 0; i < 6; ++i) {
        if (i >= octaves) break;
        val += amp * gradientNoise3D(pos);
        total += amp;
        pos = rot * pos * lacunarity;
        amp *= gain;
    }
    return val / (total > 0.0 ? total : 1.0);
}

// 3D Ridged Multifractal & seed offset
float evalRigid(vec2 p, float t, vec3 seedOffset, int octaves, float lacunarity, float gain) {
    float val = 0.0;
    float amp = 0.5;
    float total = 0.0;
    vec3 pos = vec3(p, t * 0.35) + seedOffset;

    const mat3 rot = mat3(
         0.00,  0.80,  0.60,
        -0.80,  0.36, -0.48,
        -0.60, -0.48,  0.64
    );

    for (int i = 0; i < 6; ++i) {
        if (i >= octaves) break;
        float n = gradientNoise3D(pos);
        float ridge = 1.0 - abs(n * 2.0 - 1.0);
        ridge = ridge * ridge;
        val += ridge * amp;
        total += amp;
        pos = rot * pos * lacunarity;
        amp *= gain;
    }
    return val / (total > 0.0 ? total : 1.0);
}

// Robust hash without sine for decorrelated cell random values
float hashCell(vec2 cell, float step) {
    vec3 p3 = fract(vec3(cell, step) * 0.1031 + vec3(0.113, 0.227, 0.331));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// Vizzie noise.checker: Grid of squares where each cell's value changes randomly and independently
float evalChecker(vec2 p, float t, float seedVal) {
    vec2 cell = floor(p);

    // Independent pseudo-random phase offset for each individual square cell decorrelated by seedVal
    float cellPhase = hashCell(cell + vec2(seedVal * 13.1, seedVal * 29.7), 0.0);

    // Each cell advances on its own timeline independently of the others
    float localT = t * 1.5 + cellPhase * 43.17;
    float step0 = floor(localT);
    float step1 = step0 + 1.0;
    float f = fract(localT);

    // Smooth transition curve: holds steady for 15% of the step, transitions smoothly for 70%, holds for 15%
    float u = smoothstep(0.15, 0.85, f);

    // Independent random values for this cell across time steps
    float v0 = hashCell(cell + vec2(seedVal * 13.1, seedVal * 29.7), step0 + 13.7);
    float v1 = hashCell(cell + vec2(seedVal * 13.1, seedVal * 29.7), step1 + 13.7);

    return mix(v0, v1, u);
}

// Core Vizzie vz.bfgener8r evaluation (Evolving smoothly along 3rd dimension with unique seed)
float evalBFGener8r(int basis, vec2 uv, float zoom, float seedVal, float speed, int octaves, float lacunarity, float gain, float time) {
    vec2 coord = uv * zoom;
    float t = time;

    // Decorrelated 3D seed offset derived from seedVal
    vec3 seedOffset = vec3(
        fract(seedVal * 0.1031) * 100.0 + seedVal * 17.13,
        fract(seedVal * 0.1030) * 100.0 + seedVal * 31.41,
        fract(seedVal * 0.0973) * 100.0 + seedVal * 47.79
    );

    if (basis == 0) {
        // noise.simplex: triangular lattice skewed coordinate space for isotropic 3D flow
        vec2 sCoord = coord + (coord.x + coord.y) * 0.3660254;
        return gradientNoise3D(vec3(sCoord, t * 0.4) + seedOffset);
    } else if (basis == 1) {
        // noise.perlin: Cartesian 3D gradient noise
        return gradientNoise3D(vec3(coord, t * 0.4) + seedOffset);
    } else if (basis == 2) {
        // fractal.fbm
        return evalFbm(coord, t, seedOffset, octaves, lacunarity, gain);
    } else if (basis == 3) {
        // fractal.multi.rigid
        return evalRigid(coord, t, seedOffset, octaves, lacunarity, gain);
    } else if (basis == 4) {
        // noise.voronoi (Omnidirectional orbital cell breathing)
        vec2 vd = voronoiOrbital(coord, t, seedVal);
        return clamp(vd.x, 0.0, 1.0);
    } else if (basis == 5) {
        // noise.voronoi.smooth
        return clamp(voronoiSmoothOrbital(coord, t, seedVal), 0.0, 1.0);
    } else if (basis == 6) {
        // noise.voronoi.crackle (F2 - F1)
        vec2 vd = voronoiOrbital(coord, t, seedVal);
        return clamp((vd.y - vd.x) * 1.6, 0.0, 1.0);
    } else if (basis == 7) {
        // noise.checker
        return evalChecker(coord, t, seedVal);
    }
    return 0.5;
}

void main() {
    // Aspect-ratio-corrected centered coordinates
    vec2 aspect = vec2(uResolution.x / uResolution.y, 1.0);
    vec2 uv = (vUV - 0.5) * aspect;

    // Evaluate vz.bfgener8r 1 (with uSeed1)
    float b1 = evalBFGener8r(uBasis1, uv, uZoom1, uSeed1, uSpeed1, uOctaves1, uLacunarity1, uGain1, uTime1);
    float comp = 0.0;

    // --- vz.modemixr (Mode Mixer / Compositing) ---
    if (uMixMode == 0) {
        // Domain Warp (Distorted): Full 360-degree vector warp without linear drift
        float angle = b1 * 6.2831853;
        vec2 warp = vec2(cos(angle), sin(angle)) * (0.35 * uMixAmount);
        comp = evalBFGener8r(uBasis2, uv + warp, uZoom2, uSeed2, uSpeed2, uOctaves2, uLacunarity2, uGain2, uTime2);
    } else {
        // Evaluate vz.bfgener8r 2 (with uSeed2)
        float b2 = evalBFGener8r(uBasis2, uv, uZoom2, uSeed2, uSpeed2, uOctaves2, uLacunarity2, uGain2, uTime2);

        if (uMixMode == 1) {
            // Crossfade
            comp = mix(b1, b2, uMixAmount);
        } else {
            float blended = b2;
            if (uMixMode == 2) {
                // Add
                blended = clamp(b1 + b2, 0.0, 1.0);
            } else if (uMixMode == 3) {
                // Multiply
                blended = b1 * b2;
            } else if (uMixMode == 4) {
                // Screen
                blended = 1.0 - (1.0 - b1) * (1.0 - b2);
            } else if (uMixMode == 5) {
                // Overlay
                blended = (b1 < 0.5) ? (2.0 * b1 * b2) : (1.0 - 2.0 * (1.0 - b1) * (1.0 - b2));
            } else if (uMixMode == 6) {
                // Difference
                blended = abs(b1 - b2);
            } else if (uMixMode == 7) {
                // Darken / Min
                blended = min(b1, b2);
            } else if (uMixMode == 8) {
                // Lighten / Max
                blended = max(b1, b2);
            }
            comp = mix(b1, blended, uMixAmount);
        }
    }

    // --- vz.2tonr (Two-Tone Color Mapper) ---
    float halfWidth = max(0.001, (1.0 - uThreshold) * 0.5);
    float edge0 = clamp(uMidpoint - halfWidth, 0.0, 1.0);
    float edge1 = clamp(uMidpoint + halfWidth, 0.0, 1.0);

    float tVal = (edge1 > edge0) ? smoothstep(edge0, edge1, comp) : step(uMidpoint, comp);

    if (uInvert > 0.5) {
        tVal = 1.0 - tVal;
    }

    vec3 toneColor = mix(uColor1, uColor2, tVal);

    // Audio transient & beat brightness flare
    toneColor += vec3(uFlash * 0.35);

    fragColor = vec4(clamp(toneColor, 0.0, 1.0), clamp(uAlpha, 0.0, 1.0));
}
)";

static const char* blitVertexShaderSource = R"(
#version 150
in vec2 inPos;
out vec2 vUV;

void main() {
    gl_Position = vec4(inPos, 0.0, 1.0);
    vUV = inPos * 0.5 + 0.5;
}
)";

static const char* blitFragmentShaderSource = R"(
#version 150
in vec2 vUV;
out vec4 fragColor;

uniform sampler2D uTex;
uniform float uAlpha;

void main() {
    vec3 rgb = texture(uTex, vUV).rgb;
    fragColor = vec4(rgb, clamp(uAlpha, 0.0, 1.0));
}
)";

VisualRenderer::VisualRenderer() {}

VisualRenderer::~VisualRenderer() {
    cleanup();
}

bool VisualRenderer::init() {
    if (!createProgram()) return false;

    // Fullscreen single triangle covering clip space [-1, 1]
    const float vertices[] = {
        -1.0f, -1.0f,
         3.0f, -1.0f,
        -1.0f,  3.0f
    };

    glGenVertexArrays(1, &m_vao);
    glBindVertexArray(m_vao);

    glGenBuffers(1, &m_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, m_vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);

    GLint posAttrib = glGetAttribLocation(m_program, "inPos");
    if (posAttrib >= 0) {
        glEnableVertexAttribArray(posAttrib);
        glVertexAttribPointer(posAttrib, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), (void*)0);
    }

    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindVertexArray(0);

    return true;
}

void VisualRenderer::cleanup() {
    if (m_fbo) {
        glDeleteFramebuffers(1, &m_fbo);
        m_fbo = 0;
    }
    if (m_fboTex) {
        glDeleteTextures(1, &m_fboTex);
        m_fboTex = 0;
    }
    m_fboWidth = 0;
    m_fboHeight = 0;

    if (m_program) {
        glDeleteProgram(m_program);
        m_program = 0;
    }
    if (m_blitProgram) {
        glDeleteProgram(m_blitProgram);
        m_blitProgram = 0;
    }
    if (m_vbo) {
        glDeleteBuffers(1, &m_vbo);
        m_vbo = 0;
    }
    if (m_vao) {
        glDeleteVertexArrays(1, &m_vao);
        m_vao = 0;
    }
}

bool VisualRenderer::ensureRenderFbo(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (m_fbo && m_fboTex && m_fboWidth == width && m_fboHeight == height) {
        return true;
    }

    GLint prevFbo = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prevFbo);

    if (!m_fbo) {
        glGenFramebuffers(1, &m_fbo);
    }
    if (!m_fboTex) {
        glGenTextures(1, &m_fboTex);
    }

    glBindTexture(GL_TEXTURE_2D, m_fboTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);

    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_fboTex, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prevFbo));

    if (status != GL_FRAMEBUFFER_COMPLETE) {
        return false;
    }

    m_fboWidth = width;
    m_fboHeight = height;
    return true;
}

GLuint VisualRenderer::compileShader(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);

    GLint success;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success) {
        char infoLog[1024];
        glGetShaderInfoLog(shader, sizeof(infoLog), nullptr, infoLog);
        std::cerr << "[VisualRenderer] Shader compilation failed: " << infoLog << std::endl;
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

bool VisualRenderer::createProgram() {
    GLuint vs = compileShader(GL_VERTEX_SHADER, vertexShaderSource);
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, fragmentShaderSource);

    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return false;
    }

    m_program = glCreateProgram();
    glAttachShader(m_program, vs);
    glAttachShader(m_program, fs);
    glBindAttribLocation(m_program, 0, "inPos");
    glLinkProgram(m_program);

    GLint linked;
    glGetProgramiv(m_program, GL_LINK_STATUS, &linked);
    if (!linked) {
        char infoLog[1024];
        glGetProgramInfoLog(m_program, sizeof(infoLog), nullptr, infoLog);
        std::cerr << "[VisualRenderer] Program link failed: " << infoLog << std::endl;
        glDeleteProgram(m_program);
        m_program = 0;
        return false;
    }

    glDeleteShader(vs);
    glDeleteShader(fs);

    // Uniforms for vz.bfgener8r 1
    uResolutionLoc = glGetUniformLocation(m_program, "uResolution");
    uTime1Loc      = glGetUniformLocation(m_program, "uTime1");
    uBasis1Loc     = glGetUniformLocation(m_program, "uBasis1");
    uZoom1Loc      = glGetUniformLocation(m_program, "uZoom1");
    uSpeed1Loc     = glGetUniformLocation(m_program, "uSpeed1");
    uOctaves1Loc   = glGetUniformLocation(m_program, "uOctaves1");
    uLacunarity1Loc= glGetUniformLocation(m_program, "uLacunarity1");
    uGain1Loc      = glGetUniformLocation(m_program, "uGain1");
    uSeed1Loc      = glGetUniformLocation(m_program, "uSeed1");

    // Uniforms for vz.bfgener8r 2
    uTime2Loc      = glGetUniformLocation(m_program, "uTime2");
    uBasis2Loc     = glGetUniformLocation(m_program, "uBasis2");
    uZoom2Loc      = glGetUniformLocation(m_program, "uZoom2");
    uSpeed2Loc     = glGetUniformLocation(m_program, "uSpeed2");
    uOctaves2Loc   = glGetUniformLocation(m_program, "uOctaves2");
    uLacunarity2Loc= glGetUniformLocation(m_program, "uLacunarity2");
    uGain2Loc      = glGetUniformLocation(m_program, "uGain2");
    uSeed2Loc      = glGetUniformLocation(m_program, "uSeed2");

    // Uniforms for vz.modemixr
    uMixModeLoc    = glGetUniformLocation(m_program, "uMixMode");
    uMixAmountLoc  = glGetUniformLocation(m_program, "uMixAmount");

    // Uniforms for vz.2tonr
    uColor1Loc     = glGetUniformLocation(m_program, "uColor1");
    uColor2Loc     = glGetUniformLocation(m_program, "uColor2");
    uMidpointLoc   = glGetUniformLocation(m_program, "uMidpoint");
    uThresholdLoc  = glGetUniformLocation(m_program, "uThreshold");
    uInvertLoc     = glGetUniformLocation(m_program, "uInvert");
    uFlashLoc      = glGetUniformLocation(m_program, "uFlash");
    uAlphaLoc      = glGetUniformLocation(m_program, "uAlpha");

    // Build blit program for alpha-blending the capped-resolution FBO when needed
    GLuint bvs = compileShader(GL_VERTEX_SHADER, blitVertexShaderSource);
    GLuint bfs = compileShader(GL_FRAGMENT_SHADER, blitFragmentShaderSource);
    if (!bvs || !bfs) {
        if (bvs) glDeleteShader(bvs);
        if (bfs) glDeleteShader(bfs);
        return false;
    }
    m_blitProgram = glCreateProgram();
    glAttachShader(m_blitProgram, bvs);
    glAttachShader(m_blitProgram, bfs);
    glBindAttribLocation(m_blitProgram, 0, "inPos");
    glLinkProgram(m_blitProgram);

    GLint blitLinked = 0;
    glGetProgramiv(m_blitProgram, GL_LINK_STATUS, &blitLinked);
    glDeleteShader(bvs);
    glDeleteShader(bfs);
    if (!blitLinked) {
        char infoLog[1024];
        glGetProgramInfoLog(m_blitProgram, sizeof(infoLog), nullptr, infoLog);
        std::cerr << "[VisualRenderer] Blit program link failed: " << infoLog << std::endl;
        glDeleteProgram(m_blitProgram);
        m_blitProgram = 0;
        return false;
    }
    uBlitTexLoc   = glGetUniformLocation(m_blitProgram, "uTex");
    uBlitAlphaLoc = glGetUniformLocation(m_blitProgram, "uAlpha");

    return true;
}

void VisualRenderer::render(int width, int height, const VisualParams& params, float time1, float time2, float flash, float alpha) {
    if (!m_program || !m_vao || width <= 0 || height <= 0) return;

    float clampedAlpha = std::clamp(alpha, 0.0f, 1.0f);
    if (clampedAlpha <= 0.001f) return;

    GLint targetDrawFbo = 0;
    GLint prevReadFbo = 0;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &targetDrawFbo);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prevReadFbo);

    // Cap procedural noise shader resolution to 1920x1080 max (keeping exact aspect ratio)
    // so Retina / 4K / 5K fullscreen transitions and playback stay smooth and stall-free.
    constexpr int kMaxNoiseWidth = 1920;
    constexpr int kMaxNoiseHeight = 1080;
    int renderW = width;
    int renderH = height;
    bool useScaledFbo = false;

    if (width > kMaxNoiseWidth || height > kMaxNoiseHeight) {
        float scale = std::min(static_cast<float>(kMaxNoiseWidth) / static_cast<float>(width),
                               static_cast<float>(kMaxNoiseHeight) / static_cast<float>(height));
        renderW = std::max(1, static_cast<int>(std::lround(width * scale)));
        renderH = std::max(1, static_cast<int>(std::lround(height * scale)));
        useScaledFbo = ensureRenderFbo(renderW, renderH);
    }

    if (useScaledFbo) {
        glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
        glViewport(0, 0, renderW, renderH);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_SCISSOR_TEST);
        glDisable(GL_BLEND);
    } else {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(targetDrawFbo));
        glViewport(0, 0, width, height);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_SCISSOR_TEST);
        renderW = width;
        renderH = height;
        if (clampedAlpha < 0.999f) {
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);
        } else {
            glDisable(GL_BLEND);
        }
    }

    glUseProgram(m_program);

    glUniform2f(uResolutionLoc, static_cast<float>(renderW), static_cast<float>(renderH));

    // vz.bfgener8r 1
    glUniform1f(uTime1Loc, time1);
    glUniform1i(uBasis1Loc, params.bfg1.basis);
    glUniform1f(uZoom1Loc, params.bfg1.zoom);
    glUniform1f(uSpeed1Loc, params.bfg1.speed);
    glUniform1i(uOctaves1Loc, params.bfg1.octaves);
    glUniform1f(uLacunarity1Loc, params.bfg1.lacunarity);
    glUniform1f(uGain1Loc, params.bfg1.gain);
    glUniform1f(uSeed1Loc, params.bfg1.seed);

    // vz.bfgener8r 2
    glUniform1f(uTime2Loc, time2);
    glUniform1i(uBasis2Loc, params.bfg2.basis);
    glUniform1f(uZoom2Loc, params.bfg2.zoom);
    glUniform1f(uSpeed2Loc, params.bfg2.speed);
    glUniform1i(uOctaves2Loc, params.bfg2.octaves);
    glUniform1f(uLacunarity2Loc, params.bfg2.lacunarity);
    glUniform1f(uGain2Loc, params.bfg2.gain);
    glUniform1f(uSeed2Loc, params.bfg2.seed);

    // vz.modemixr
    glUniform1i(uMixModeLoc, params.modemixr.mode);
    glUniform1f(uMixAmountLoc, params.modemixr.mixAmount);

    // vz.2tonr
    glUniform3fv(uColor1Loc, 1, params.twoTonr.color1);
    glUniform3fv(uColor2Loc, 1, params.twoTonr.color2);
    glUniform1f(uMidpointLoc, params.twoTonr.midpoint);
    glUniform1f(uThresholdLoc, params.twoTonr.threshold);
    glUniform1f(uInvertLoc, params.twoTonr.invert ? 1.0f : 0.0f);
    glUniform1f(uFlashLoc, flash);
    glUniform1f(uAlphaLoc, useScaledFbo ? 1.0f : clampedAlpha);

    glBindVertexArray(m_vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);

    glUseProgram(0);
    glDisable(GL_BLEND);

    if (useScaledFbo) {
        if (clampedAlpha < 0.999f && m_blitProgram) {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(targetDrawFbo));
            glViewport(0, 0, width, height);
            glDisable(GL_DEPTH_TEST);
            glDisable(GL_SCISSOR_TEST);
            glEnable(GL_BLEND);
            glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE);

            glUseProgram(m_blitProgram);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, m_fboTex);
            glUniform1i(uBlitTexLoc, 0);
            glUniform1f(uBlitAlphaLoc, clampedAlpha);

            glBindVertexArray(m_vao);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glBindVertexArray(0);

            glBindTexture(GL_TEXTURE_2D, 0);
            glUseProgram(0);
            glDisable(GL_BLEND);
        } else {
            glBindFramebuffer(GL_READ_FRAMEBUFFER, m_fbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(targetDrawFbo));
            glBlitFramebuffer(0, 0, renderW, renderH, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_LINEAR);
            glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prevReadFbo));
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, static_cast<GLuint>(targetDrawFbo));
            glViewport(0, 0, width, height);
        }
    }
}

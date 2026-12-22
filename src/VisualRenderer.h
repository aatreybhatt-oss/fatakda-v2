#pragma once

#include "GLHeaders.h"
#include <string>

// Vizzie vz.bfgener8r parameter set
struct BFGener8rParams {
    int basis = 2;                  // 0: noise.simplex, 1: noise.perlin, 2: fractal.fbm, 3: fractal.multi.rigid, 4: noise.voronoi, 5: noise.voronoi.smooth, 6: noise.voronoi.crackle, 7: noise.checker
    float zoom = 3.5f;              // Spatial zoom / frequency
    float speed = 0.6f;             // Rate of evolution over time
    int octaves = 4;                // Detail layers (1 to 6)
    float lacunarity = 2.0f;        // Frequency jump between octaves
    float gain = 0.5f;              // Amplitude decay per octave
    float seed = 0.0f;              // Random seed / phase offset for generator
};

// Vizzie vz.modemixr parameter set
struct ModeMixerParams {
    int mode = 0;                   // 0: Domain Warp (Distorted), 1: Crossfade, 2: Add, 3: Multiply, 4: Screen, 5: Overlay, 6: Difference, 7: Darken, 8: Lighten
    float mixAmount = 0.75f;        // 0.0 to 1.0 mix amount
};

// Vizzie vz.2tonr parameter set
struct TwoTonrParams {
    float color1[3] = { 0.06f, 0.02f, 0.22f }; // Color 1 (Shadows / Lows)
    float color2[3] = { 1.00f, 0.48f, 0.08f }; // Color 2 (Highlights / Highs)
    float midpoint = 0.5f;                     // Transition midpoint threshold (0..1)
    float threshold = 0.35f;                   // Hardness / Posterization (0 = soft gradient, 1 = hard posterize)
    bool invert = false;                       // Invert tone mapping
};

struct VisualParams {
    BFGener8rParams bfg1;
    BFGener8rParams bfg2;

    ModeMixerParams modemixr;
    TwoTonrParams twoTonr;

    // Audio modulation
    float baseDrift = 0.25f;
    float audioRmsMod = 4.0f;       // RMS time acceleration factor
    bool transientFlashEnabled = false; // Default OFF
    float transientFlash = 0.6f;    // Brightness flash intensity when enabled on percussion hits

    VisualParams() {
        bfg1.seed = 0.0f;
        bfg2.seed = 42.0f; // BFG 1 and BFG 2 have different seeds by default!
    }
};

class VisualRenderer {
public:
    VisualRenderer();
    ~VisualRenderer();

    bool init();
    void cleanup();

    void render(int width, int height, const VisualParams& params, float time1, float time2, float flash, float alpha = 1.0f);

private:
    GLuint compileShader(GLenum type, const char* source);
    bool createProgram();
    bool ensureRenderFbo(int width, int height);

    GLuint m_program = 0;
    GLuint m_blitProgram = 0;
    GLuint m_vao = 0;
    GLuint m_vbo = 0;
    GLuint m_fbo = 0;
    GLuint m_fboTex = 0;
    int m_fboWidth = 0;
    int m_fboHeight = 0;

    // Uniform locations for vz.bfgener8r 1
    GLint uResolutionLoc = -1;
    GLint uTime1Loc = -1;
    GLint uBasis1Loc = -1;
    GLint uZoom1Loc = -1;
    GLint uSpeed1Loc = -1;
    GLint uOctaves1Loc = -1;
    GLint uLacunarity1Loc = -1;
    GLint uGain1Loc = -1;
    GLint uSeed1Loc = -1;

    // Uniform locations for vz.bfgener8r 2
    GLint uTime2Loc = -1;
    GLint uBasis2Loc = -1;
    GLint uZoom2Loc = -1;
    GLint uSpeed2Loc = -1;
    GLint uOctaves2Loc = -1;
    GLint uLacunarity2Loc = -1;
    GLint uGain2Loc = -1;
    GLint uSeed2Loc = -1;

    // vz.modemixr
    GLint uMixModeLoc = -1;
    GLint uMixAmountLoc = -1;

    // vz.2tonr
    GLint uColor1Loc = -1;
    GLint uColor2Loc = -1;
    GLint uMidpointLoc = -1;
    GLint uThresholdLoc = -1;
    GLint uInvertLoc = -1;
    GLint uFlashLoc = -1;
    GLint uAlphaLoc = -1;

    // Scaled FBO alpha blit
    GLint uBlitTexLoc = -1;
    GLint uBlitAlphaLoc = -1;
};

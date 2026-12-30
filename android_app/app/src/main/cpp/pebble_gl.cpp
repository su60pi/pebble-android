#include <jni.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <cmath>
#include <cstring>
#include <cstdint>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <string>

#define LOG_TAG "PebbleGL"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

extern "C" {
    void pb_init(const char* supportDir);
    const uint8_t* pb_get_atlas(int32_t* outCols, int32_t* outRows, int32_t* outCell, int32_t* outCount);
    int32_t pb_get_item_icon(int32_t itemId, uint8_t* outRgba1024);
    int32_t pb_get_item_id_by_name(const char* name);
    int32_t pb_get_all_item_count();
    int32_t pb_get_block_face_layers(int32_t itemId, int32_t* outLayers6, float* outTint3);
    int32_t pb_get_item_meta(int32_t itemId, int32_t* outIsFood, int32_t* outIsBlock, char* outName, int32_t nameLen);
    int32_t pb_get_item_category(int32_t itemId);
    void pb_create_world(const char* name, const char* seed, int32_t mode, int32_t difficulty);
    void pb_set_settings(int32_t renderDist, int32_t fov, int32_t autoJump, float gamma, float sensitivity);
    void pb_set_screen_open(int32_t open, int32_t pauses);
    double pb_frame(double dtMs);
    void pb_get_cam_and_sky(float* out18);
    void pb_get_hud(int32_t* out16);
    void pb_get_hand_state(float* out8);
    int32_t pb_pop_screen();
    int32_t pb_pop_sound(float* outVol, float* outPitch);
    int32_t pb_pop_clear();
    int32_t pb_pop_remove(int32_t* outCx, int32_t* outCz, int32_t* outSec);
    int32_t pb_pop_mesh(int32_t* outHeader10);
    void pb_copy_mesh_layer(int32_t layerKind, uint32_t* dstData, uint32_t* dstIdx);
    void pb_release_mesh();
    int32_t pb_get_mob_type_name(int32_t idx, char* dst, int32_t maxLen);
    int32_t pb_build_mob_model(int32_t typeIdx, int32_t* outHeader6);
    void pb_copy_mob_model(float* dstVerts, uint8_t* dstSkin, float* dstPivots, float* dstRots, int32_t* dstRoles);
    int32_t pb_get_entities(float* outFloats, int32_t maxCount);
    int32_t pb_get_slot_info(int32_t slot, int32_t* outCount, char* outName, int32_t maxLen);
    void pb_craft_clear_grid();
    int32_t pb_craft_put_from_inv(int32_t craftCell, int32_t invSlot);
    void pb_craft_take_cell(int32_t craftCell);
    int32_t pb_craft_get_cell(int32_t craftCell, int32_t* outCount);
    int32_t pb_craft_match(int32_t gw, int32_t gh, int32_t* outCount);
    int32_t pb_craft_execute(int32_t gw, int32_t gh);
    int32_t pb_recipe_count();
    int32_t pb_recipe_info(int32_t idx, int32_t* outGrid9, int32_t* outCount);
    int32_t pb_recipe_autofill(int32_t idx, int32_t gw, int32_t gh);
    int32_t pb_run_command(const char* cmd, char* outBuf, int32_t maxLen);
    void pb_key_down(const char* code, double nowMs);
    void pb_key_up(const char* code);
    void pb_mouse_down(int32_t btn);
    void pb_mouse_up(int32_t btn);
    void pb_mouse_delta(double dx, double dy);
    void pb_select_slot(int32_t slot);
    void pb_respawn();
    void pb_save_exit();
    void pb_save_world();
    int32_t pb_get_world_count();
    int32_t pb_get_world_info(int32_t index, char* outId, int32_t idLen, char* outName, int32_t nameLen, int32_t* outMode, int32_t* outSeed);
    void pb_load_world(const char* id);
    void pb_delete_world(const char* id);
    void pb_swap_slots(int32_t slotA, int32_t slotB);
    int32_t pb_give_item(const char* name, int32_t count);
    void pb_set_gamemode(int32_t mode);
    int32_t pb_is_sleeping();
    void pb_leave_bed();
    void pb_sleep_skip_morning();
    int32_t pb_get_world_sync_info(int32_t* outInts3, float* outPos3);
    void pb_join_synced_world(int32_t seedInt, int32_t mode, int32_t dayTime, float x, float y, float z);
    int32_t pb_pop_local_block_edit(int32_t* outXYZ3, char* outName, int32_t maxLen);
    void pb_apply_remote_block(int32_t x, int32_t y, int32_t z, const char* name);
}

namespace {

struct SectionKey {
    int32_t cx, sy, cz;
    bool operator==(const SectionKey& o) const {
        return cx == o.cx && sy == o.sy && cz == o.cz;
    }
};

struct SectionKeyHash {
    size_t operator()(const SectionKey& k) const {
        size_t h = static_cast<size_t>(k.cx) * 73856093u;
        h ^= static_cast<size_t>(k.sy) * 19349663u;
        h ^= static_cast<size_t>(k.cz) * 83492791u;
        return h;
    }
};

struct LayerGPU {
    GLuint vbo = 0;
    GLuint ibo = 0;
    GLsizei indexCount = 0;
    void destroy() {
        if (vbo) { glDeleteBuffers(1, &vbo); vbo = 0; }
        if (ibo) { glDeleteBuffers(1, &ibo); ibo = 0; }
        indexCount = 0;
    }
};

struct SectionGPU {
    int32_t cx = 0, sy = 0, cz = 0, minY = -64;
    LayerGPU opaque, cutout, translucent;
    void destroy() { opaque.destroy(); cutout.destroy(); translucent.destroy(); }
};

struct MobModelGPU {
    GLuint vbo = 0;
    GLuint tex = 0;
    GLsizei vertCount = 0;
    int32_t partCount = 0;
    int32_t animKind = 0;
    float scale = 1.0f;
    float pivots[24 * 3] = {};
    float rots[24 * 3] = {};
    int32_t roles[24] = {};
    void destroy() {
        if (vbo) { glDeleteBuffers(1, &vbo); vbo = 0; }
        if (tex) { glDeleteTextures(1, &tex); tex = 0; }
        vertCount = 0;
    }
};

struct BlockFaceInfo {
    bool isCube = false;
    int32_t layers[6] = {};
    float tint[3] = {1.0f, 1.0f, 1.0f};
};

struct RemotePlayer {
    float x, y, z, yaw;
    float headR, headG, headB;
    float bodyR, bodyG, bodyB;
    float armR, armG, armB;
    float legR, legG, legB;
};

// State
std::unordered_map<SectionKey, SectionGPU, SectionKeyHash> g_sections;
std::unordered_map<int32_t, MobModelGPU> g_mobModels;
std::unordered_map<int32_t, GLuint> g_iconTextures;
std::unordered_map<int32_t, BlockFaceInfo> g_blockFaceCache;
std::vector<uint32_t> g_tmpData;
std::vector<uint32_t> g_tmpIdx;
std::vector<RemotePlayer> g_remotePlayers;
std::vector<float> g_boxVerts;
std::vector<float> g_handBoxVerts;
float g_entityBuf[128 * 12];

GLuint g_chunkProg = 0, g_boxProg = 0, g_entProg = 0, g_iconProg = 0, g_skyProg = 0;
GLuint g_cloudProg = 0, g_miniCubeProg = 0;
GLuint g_atlasTex = 0, g_cloudTex = 0;
GLuint g_boxVbo = 0, g_iconVbo = 0, g_skyVbo = 0, g_starVbo = 0, g_cloudVbo = 0, g_miniCubeVbo = 0;
GLsizei g_starCount = 0;

int32_t g_atlasCols = 32, g_atlasCell = 18, g_atlasW = 576, g_atlasH = 18;
int32_t g_viewW = 1280, g_viewH = 720;
bool g_worldActive = false;

// Uniform locations
GLint uC_mvp = -1, uC_origin = -1, uC_light = -1, uC_fog = -1, uC_fogColor = -1;
GLint uC_time = -1, uC_atlas = -1, uC_atlasCols = -1, uC_atlasCell = -1, uC_atlasSize = -1;
GLint uB_mvp = -1, uB_fogColor = -1, uB_fog = -1;
GLint uE_vp = -1, uE_model = -1, uE_parts = -1, uE_tex = -1, uE_light = -1, uE_hurt = -1;
GLint uE_fogColor = -1, uE_fog = -1;
GLint uI_mvp = -1, uI_tex = -1, uI_light = -1;
GLint uS_mvp = -1, uS_zenith = -1, uS_horizon = -1;
GLint uCl_mvp = -1, uCl_offset = -1, uCl_scroll = -1, uCl_tex = -1;
GLint uM_mvp = -1, uM_atlas = -1, uM_atlasCols = -1, uM_atlasCell = -1, uM_atlasSize = -1;
GLint uM_faces = -1, uM_tint = -1, uM_light = -1;

// Exact port of Pebble Shaders.swift chunk_vs + chunk_fs to GLSL ES 3.00
const char* kChunkVS = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in uint aWordA;
layout(location = 3) in uint aWordB;

uniform mat4 uViewProj;
uniform vec4 uOrigin;
uniform vec4 uLight;

out vec2 vUV;
out vec3 vColor;
out float vFogDist;
flat out uint vLayer;
flat out uint vAnim;
out vec3 vWorldPos;

const float FACE_SHADE[6] = float[6](0.55, 1.0, 0.80, 0.80, 0.62, 0.62);

void main() {
    uint layer = aWordA & 4095u;
    uint normal = min((aWordA >> 12u) & 7u, 5u);
    float ao = float((aWordA >> 15u) & 3u) / 3.0;
    float sky = float((aWordA >> 17u) & 15u) / 15.0;
    float blk = float((aWordA >> 21u) & 15u) / 15.0;
    float emissive = float((aWordA >> 25u) & 1u);
    vec3 tint = vec3(float((aWordB >> 16u) & 255u), float((aWordB >> 8u) & 255u), float(aWordB & 255u)) / 255.0;
    uint anim = (aWordB >> 24u) & 7u;
    float time = uOrigin.w;

    vec3 pos = aPos;
    vec3 rel = pos + uOrigin.xyz;
    if (anim == 5u || anim == 6u) {
        float amp = (anim == 6u) ? 0.05 : 0.022;
        float topF = (anim == 6u) ? clamp(1.0 - aUV.y, 0.0, 1.0) : 1.0;
        float ph = dot(floor(pos.xz + 0.5), vec2(0.7, 1.3));
        pos.x += sin(time * 1.1 + ph) * amp * topF;
        pos.z += cos(time * 0.9 + ph * 1.7) * amp * topF;
        rel = pos + uOrigin.xyz;
    } else if (anim == 1u) {
        pos.y += sin(time * 1.6 + (pos.x + pos.z) * 0.7) * 0.022 - 0.015;
        rel = pos + uOrigin.xyz;
    }

    float dayLight = uLight.x;
    float gamma = uLight.y;
    float ambient = max(uLight.z, 0.05);
    float skyBright = sky * dayLight;
    float lightLevel = max(max(skyBright, blk), ambient);
    float l = lightLevel / (4.0 - 3.0 * lightLevel);
    l = mix(l, 1.0, gamma * 0.35);

    vec3 skyCol = mix(vec3(0.45, 0.55, 0.90), vec3(1.0), clamp(dayLight, 0.0, 1.0));
    vec3 blockCol = vec3(1.0, 0.85, 0.62);
    vec3 lightCol = (skyBright + blk < 0.001) ? vec3(1.0) : (skyCol * skyBright + blockCol * blk) / (skyBright + blk);
    float aoF = mix(0.42, 1.0, ao);

    vColor = tint * FACE_SHADE[normal] * aoF * max(l, emissive) * mix(lightCol, vec3(1.0), emissive);
    vFogDist = length(rel.xz);
    vUV = aUV;
    vLayer = layer;
    vAnim = anim;
    vWorldPos = pos;
    gl_Position = uViewProj * vec4(rel, 1.0);
}
)";

const char* kChunkFS = R"(#version 300 es
precision highp float;
in vec2 vUV;
in vec3 vColor;
in float vFogDist;
flat in uint vLayer;
flat in uint vAnim;
in vec3 vWorldPos;

uniform sampler2D uAtlas;
uniform int uAtlasCols;
uniform int uAtlasCell;
uniform vec2 uAtlasSize;
uniform vec4 uFog;
uniform vec3 uFogColor;
uniform float uTime;

out vec4 fragColor;

void main() {
    vec2 uv = vUV;
    if (vAnim == 1u) {
        uv += vec2(uTime * 0.03, uTime * 0.045);
    } else if (vAnim == 2u) {
        uv += vec2(sin(uTime * 0.22 + vWorldPos.z * 0.5) * 0.3 + uTime * 0.01, uTime * 0.018);
    } else if (vAnim == 3u) {
        float a = uTime * 0.5 + vWorldPos.y * 0.8;
        uv += vec2(sin(a) * 0.25, cos(a * 0.8) * 0.25 + uTime * 0.05);
    } else if (vAnim == 4u) {
        uv.y = fract(uv.y - uTime * 1.2);
    }

    vec2 localUV = fract(uv);
    float col = float(vLayer % uint(uAtlasCols));
    float row = float(vLayer / uint(uAtlasCols));
    vec2 px = vec2(col * float(uAtlasCell) + 1.0 + localUV.x * 16.0,
                   row * float(uAtlasCell) + 1.0 + localUV.y * 16.0);
    vec4 tex = texture(uAtlas, px / uAtlasSize);
    if (uFog.z > 0.0 && tex.a < uFog.z) discard;

    vec3 colRgb = tex.rgb * vColor;
    float f = clamp((vFogDist - uFog.x) / max(1.0, uFog.y - uFog.x), 0.0, 1.0);
    f = f * f;
    fragColor = vec4(mix(colRgb, uFogColor, f), tex.a * uFog.w);
}
)";

// True 3D Textured Mini-Cube shader sampling Pebble's EXACT 6-face atlas textures!
const char* kMiniCubeVS = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
layout(location = 2) in float aFace;
uniform mat4 uMVP;
out vec2 vUV;
flat out int vFace;
void main() {
    vUV = aUV;
    vFace = int(aFace + 0.5);
    gl_Position = uMVP * vec4(aPos, 1.0);
}
)";

const char* kMiniCubeFS = R"(#version 300 es
precision mediump float;
in vec2 vUV;
flat in int vFace;
uniform sampler2D uAtlas;
uniform int uAtlasCols;
uniform int uAtlasCell;
uniform vec2 uAtlasSize;
uniform int uFaces[6];
uniform vec3 uTint;
uniform float uLight;
out vec4 fragColor;
const float FACE_SHADE[6] = float[6](0.55, 1.0, 0.82, 0.82, 0.68, 0.68);
void main() {
    int f = clamp(vFace, 0, 5);
    int layer = uFaces[f];
    float col = float(layer % uAtlasCols);
    float row = float(layer / uAtlasCols);
    vec2 px = vec2(col * float(uAtlasCell) + 1.0 + vUV.x * 16.0,
                   row * float(uAtlasCell) + 1.0 + vUV.y * 16.0);
    vec4 tex = texture(uAtlas, px / uAtlasSize);
    if (tex.a < 0.25) discard;
    vec3 tint = (f == 1 || uTint.g > uTint.r + 0.1) ? uTint : vec3(1.0);
    fragColor = vec4(tex.rgb * tint * FACE_SHADE[f] * max(0.32, uLight), tex.a);
}
)";

// Organic multi-octave drifting clouds (exact match to Pebble Shaders.swift cloud_vs/cloud_fs!)
const char* kCloudVS = R"(#version 300 es
layout(location = 0) in vec2 aCorner;
uniform mat4 uMVP;
uniform vec4 uOffset; // xyz = center relative to cam, w = half size
out vec2 vUV;
out float vDist;
void main() {
    vec3 p = vec3(aCorner.x * uOffset.w, 0.0, aCorner.y * uOffset.w) + uOffset.xyz;
    gl_Position = uMVP * vec4(p, 1.0);
    vUV = aCorner * 0.5 + 0.5;
    vDist = length(p.xz);
}
)";

const char* kCloudFS = R"(#version 300 es
precision mediump float;
in vec2 vUV;
in float vDist;
uniform sampler2D uCloudTex;
uniform vec4 uScroll; // xy = scroll, z = brightness, w = fogEnd
out vec4 fragColor;
void main() {
    float c = texture(uCloudTex, vUV * 5.0 + uScroll.xy).r;
    if (c < 0.5) discard;
    float fade = 1.0 - clamp((vDist - uScroll.w * 0.65) / (uScroll.w * 0.55), 0.0, 1.0);
    fragColor = vec4(vec3(uScroll.z), 0.78 * fade);
}
)";

const char* kSkyVS = R"(#version 300 es
layout(location = 0) in vec3 aPos;
uniform mat4 uMVP;
out float vElev;
void main() {
    vElev = aPos.y;
    gl_Position = uMVP * vec4(aPos * 150.0, 1.0);
}
)";

const char* kSkyFS = R"(#version 300 es
precision mediump float;
in float vElev;
uniform vec3 uZenith;
uniform vec3 uHorizon;
out vec4 fragColor;
void main() {
    float t = clamp(pow(max(vElev, 0.0), 0.55), 0.0, 1.0);
    fragColor = vec4(mix(uHorizon, uZenith, t), 1.0);
}
)";

const char* kEntityVS = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNorm;
layout(location = 2) in vec2 aUV;
layout(location = 3) in float aPart;

uniform mat4 uViewProj;
uniform mat4 uModel;
uniform mat4 uParts[24];

out vec2 vUV;
out vec3 vNorm;
out float vDist;

void main() {
    int pi = clamp(int(aPart + 0.5), 0, 23);
    mat4 M = uModel * uParts[pi];
    vec4 wp = M * vec4(aPos, 1.0);
    vNorm = normalize(mat3(M) * aNorm);
    vUV = aUV;
    vDist = length(wp.xz);
    gl_Position = uViewProj * wp;
}
)";

const char* kEntityFS = R"(#version 300 es
precision mediump float;
in vec2 vUV;
in vec3 vNorm;
in float vDist;

uniform sampler2D uTex;
uniform float uLight;
uniform float uHurt;
uniform vec3 uFogColor;
uniform vec2 uFogRange;

out vec4 fragColor;

void main() {
    vec4 tex = texture(uTex, vUV);
    if (tex.a < 0.25) discard;
    float dir = 0.65 + 0.35 * max(dot(normalize(vNorm), normalize(vec3(0.4, 0.9, 0.35))), 0.0);
    vec3 col = tex.rgb * (dir * max(0.24, uLight));
    col = mix(col, vec3(0.95, 0.16, 0.16), uHurt * 0.65);
    float f = clamp((vDist - uFogRange.x) / max(1.0, uFogRange.y - uFogRange.x), 0.0, 1.0);
    f = f * f;
    fragColor = vec4(mix(col, uFogColor, f), tex.a);
}
)";

const char* kIconVS = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec2 aUV;
uniform mat4 uMVP;
out vec2 vUV;
void main() {
    vUV = aUV;
    gl_Position = uMVP * vec4(aPos, 1.0);
}
)";

const char* kIconFS = R"(#version 300 es
precision mediump float;
in vec2 vUV;
uniform sampler2D uTex;
uniform float uLight;
out vec4 fragColor;
void main() {
    vec4 tex = texture(uTex, vUV);
    if (tex.a < 0.15) discard;
    fragColor = vec4(tex.rgb * max(0.32, uLight), tex.a);
}
)";

const char* kBoxVS = R"(#version 300 es
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec4 aCol;
uniform mat4 uMVP;
out vec4 vCol;
out float vDist;
void main() {
    vCol = aCol;
    vec4 p = uMVP * vec4(aPos, 1.0);
    vDist = p.w;
    gl_Position = p;
}
)";

const char* kBoxFS = R"(#version 300 es
precision mediump float;
in vec4 vCol;
in float vDist;
uniform vec3 uFogColor;
uniform vec2 uFogRange;
out vec4 fragColor;
void main() {
    float f = clamp((vDist - uFogRange.x) / max(1.0, uFogRange.y - uFogRange.x), 0.0, 1.0);
    f = f * f;
    fragColor = vec4(mix(vCol.rgb, uFogColor, f), vCol.a);
}
)";

GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(s, 512, nullptr, log);
        LOGE("Shader compile error: %s", log);
    }
    return s;
}

GLuint linkProgram(const char* vsSrc, const char* fsSrc) {
    GLuint vs = compileShader(GL_VERTEX_SHADER, vsSrc);
    GLuint fs = compileShader(GL_FRAGMENT_SHADER, fsSrc);
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    return p;
}

void mat4Identity(float* m) { std::memset(m, 0, 16 * sizeof(float)); m[0] = m[5] = m[10] = m[15] = 1.0f; }
void mat4Mul(float* out, const float* a, const float* b) {
    float r[16];
    for (int col = 0; col < 4; ++col) {
        for (int row = 0; row < 4; ++row) {
            r[col * 4 + row] =
                a[0 * 4 + row] * b[col * 4 + 0] +
                a[1 * 4 + row] * b[col * 4 + 1] +
                a[2 * 4 + row] * b[col * 4 + 2] +
                a[3 * 4 + row] * b[col * 4 + 3];
        }
    }
    std::memcpy(out, r, sizeof(r));
}
void mat4Translate(float* m, float x, float y, float z) { float t[16]; mat4Identity(t); t[12] = x; t[13] = y; t[14] = z; mat4Mul(m, m, t); }
void mat4Scale(float* m, float x, float y, float z) { float s[16]; mat4Identity(s); s[0] = x; s[5] = y; s[10] = z; mat4Mul(m, m, s); }
void mat4RotateX(float* m, float a) { float c = std::cos(a), s = std::sin(a), r[16]; mat4Identity(r); r[5] = c; r[6] = s; r[9] = -s; r[10] = c; mat4Mul(m, m, r); }
void mat4RotateY(float* m, float a) { float c = std::cos(a), s = std::sin(a), r[16]; mat4Identity(r); r[0] = c; r[2] = -s; r[8] = s; r[10] = c; mat4Mul(m, m, r); }
void mat4RotateZ(float* m, float a) { float c = std::cos(a), s = std::sin(a), r[16]; mat4Identity(r); r[0] = c; r[1] = s; r[4] = -s; r[5] = c; mat4Mul(m, m, r); }

void mat4Perspective(float* m, float fovRad, float aspect, float nearZ, float farZ) {
    std::memset(m, 0, 16 * sizeof(float));
    float f = 1.0f / std::tan(fovRad * 0.5f);
    m[0] = f / aspect; m[5] = f;
    m[10] = (farZ + nearZ) / (nearZ - farZ);
    m[11] = -1.0f;
    m[14] = (2.0f * farZ * nearZ) / (nearZ - farZ);
}

void mat4LookDir(float* m, float dirX, float dirY, float dirZ) {
    float zX = -dirX, zY = -dirY, zZ = -dirZ;
    float zLen = std::sqrt(zX * zX + zY * zY + zZ * zZ);
    if (zLen > 1e-6f) { zX /= zLen; zY /= zLen; zZ /= zLen; }
    float xX = zZ, xY = 0.0f, xZ = -zX;
    float xLen = std::sqrt(xX * xX + xZ * xZ);
    if (xLen < 1e-5f) { xX = 1.0f; xZ = 0.0f; } else { xX /= xLen; xZ /= xLen; }
    float yX = zY * xZ - zZ * xY;
    float yY = zZ * xX - zX * xZ;
    float yZ = zX * xY - zY * xX;
    m[0] = xX; m[4] = xY; m[8]  = xZ; m[12] = 0.0f;
    m[1] = yX; m[5] = yY; m[9]  = yZ; m[13] = 0.0f;
    m[2] = zX; m[6] = zY; m[10] = zZ; m[14] = 0.0f;
    m[3] = 0.0f; m[7] = 0.0f; m[11] = 0.0f; m[15] = 1.0f;
}

uint32_t hash2u(uint32_t seed, int x, int y, uint32_t salt) {
    uint32_t h = seed ^ (static_cast<uint32_t>(x) * 374761393u) ^ (static_cast<uint32_t>(y) * 668265263u) ^ (salt * 1442695041u);
    h = (h ^ (h >> 13u)) * 1274126177u;
    return h ^ (h >> 16u);
}

void pushBoxVertsTo(std::vector<float>& dst, float x, float y, float z, float w, float h, float d, float r, float g, float b, float a = 1.0f) {
    auto face = [&](float x0, float y0, float z0, float x1, float y1, float z1,
                    float x2, float y2, float z2, float x3, float y3, float z3, float s) {
        float cr = r * s, cg = g * s, cb = b * s;
        float tri[] = {
            x0,y0,z0, cr,cg,cb,a,  x1,y1,z1, cr,cg,cb,a,  x2,y2,z2, cr,cg,cb,a,
            x0,y0,z0, cr,cg,cb,a,  x2,y2,z2, cr,cg,cb,a,  x3,y3,z3, cr,cg,cb,a,
        };
        dst.insert(dst.end(), tri, tri + 42);
    };
    face(x, y+h, z+d, x+w, y+h, z+d, x+w, y+h, z,   x, y+h, z,   1.00f);
    face(x, y,   z,   x+w, y,   z,   x+w, y,   z+d, x, y,   z+d, 0.55f);
    face(x+w,y,  z+d, x+w, y,   z,   x+w, y+h, z,   x+w,y+h, z+d, 0.85f);
    face(x, y,   z,   x,   y,   z+d, x,   y+h, z+d, x, y+h, z,   0.72f);
    face(x, y,   z+d, x+w, y,   z+d, x+w, y+h, z+d, x, y+h, z+d, 0.90f);
    face(x+w,y,  z,   x,   y,   z,   x,   y+h, z,   x+w,y+h, z,   0.68f);
}

void pushBoxVerts(float x, float y, float z, float w, float h, float d, float r, float g, float b, float a = 1.0f) {
    pushBoxVertsTo(g_boxVerts, x, y, z, w, h, d, r, g, b, a);
}

void pushWireBox(float x, float y, float z, float s = 1.004f) {
    float pad = (s - 1.0f) * 0.5f;
    float x0 = x - pad, y0 = y - pad, z0 = z - pad;
    float x1 = x + 1.0f + pad, y1 = y + 1.0f + pad, z1 = z + 1.0f + pad;
    float t = 0.025f;
    pushBoxVerts(x0, y0, z0, x1-x0, t, t, 0.05f, 0.05f, 0.05f, 0.80f);
    pushBoxVerts(x0, y1-t, z0, x1-x0, t, t, 0.05f, 0.05f, 0.05f, 0.80f);
    pushBoxVerts(x0, y0, z1-t, x1-x0, t, t, 0.05f, 0.05f, 0.05f, 0.80f);
    pushBoxVerts(x0, y1-t, z1-t, x1-x0, t, t, 0.05f, 0.05f, 0.05f, 0.80f);
    pushBoxVerts(x0, y0, z0, t, y1-y0, t, 0.05f, 0.05f, 0.05f, 0.80f);
    pushBoxVerts(x1-t, y0, z0, t, y1-y0, t, 0.05f, 0.05f, 0.05f, 0.80f);
    pushBoxVerts(x0, y0, z1-t, t, y1-y0, t, 0.05f, 0.05f, 0.05f, 0.80f);
    pushBoxVerts(x1-t, y0, z1-t, t, y1-y0, t, 0.05f, 0.05f, 0.05f, 0.80f);
    pushBoxVerts(x0, y0, z0, t, t, z1-z0, 0.05f, 0.05f, 0.05f, 0.80f);
    pushBoxVerts(x1-t, y0, z0, t, t, z1-z0, 0.05f, 0.05f, 0.05f, 0.80f);
    pushBoxVerts(x0, y1-t, z0, t, t, z1-z0, 0.05f, 0.05f, 0.05f, 0.80f);
    pushBoxVerts(x1-t, y1-t, z0, t, t, z1-z0, 0.05f, 0.05f, 0.05f, 0.80f);
}

void buildSkyCloudsAndMiniCube() {
    // 1. Sky dome box
    std::vector<float> dome;
    auto pushQuad = [&](float x0, float y0, float z0, float x1, float y1, float z1,
                        float x2, float y2, float z2, float x3, float y3, float z3) {
        float q[] = { x0,y0,z0, x1,y1,z1, x2,y2,z2, x0,y0,z0, x2,y2,z2, x3,y3,z3 };
        dome.insert(dome.end(), q, q + 18);
    };
    pushQuad(-1, 1, -1,  1, 1, -1,  1, 1,  1, -1, 1,  1);
    pushQuad(-1,-1,  1,  1,-1,  1,  1,-1, -1, -1,-1, -1);
    pushQuad(-1,-1, -1,  1,-1, -1,  1, 1, -1, -1, 1, -1);
    pushQuad( 1,-1,  1, -1,-1,  1, -1, 1,  1,  1, 1,  1);
    pushQuad(-1,-1,  1, -1,-1, -1, -1, 1, -1, -1, 1,  1);
    pushQuad( 1,-1, -1,  1,-1,  1,  1, 1,  1,  1, 1, -1);
    if (g_skyVbo) glDeleteBuffers(1, &g_skyVbo);
    glGenBuffers(1, &g_skyVbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_skyVbo);
    glBufferData(GL_ARRAY_BUFFER, dome.size() * sizeof(float), dome.data(), GL_STATIC_DRAW);

    // 2. Stars
    std::vector<float> stars;
    uint32_t rng = 0x1337BEEFu;
    auto nextF = [&]() -> float { rng = rng * 1664525u + 1013904223u; return static_cast<float>(rng & 0xFFFFu) / 65535.0f; };
    for (int i = 0; i < 160; ++i) {
        float theta = nextF() * 6.283185f, phi = nextF() * 1.45f + 0.08f, r = 135.0f;
        float sx = std::cos(phi) * std::cos(theta) * r, sy = std::sin(phi) * r, sz = std::cos(phi) * std::sin(theta) * r;
        float szq = 0.35f + nextF() * 0.40f, br = 0.70f + nextF() * 0.30f;
        float tri[] = {
            sx - szq, sy, sz, br, br, br, 1.0f,  sx + szq, sy, sz, br, br, br, 1.0f,  sx, sy + szq, sz, br, br, br, 1.0f,
            sx - szq, sy, sz, br, br, br, 1.0f,  sx, sy - szq, sz, br, br, br, 1.0f,  sx + szq, sy, sz, br, br, br, 1.0f,
        };
        stars.insert(stars.end(), tri, tri + 42);
    }
    g_starCount = static_cast<GLsizei>(stars.size() / 7);
    if (g_starVbo) glDeleteBuffers(1, &g_starVbo);
    glGenBuffers(1, &g_starVbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_starVbo);
    glBufferData(GL_ARRAY_BUFFER, stars.size() * sizeof(float), stars.data(), GL_STATIC_DRAW);

    // 3. Exact Pebble wrapping multi-octave organic cloud texture (WorldRenderer.swift:625-655)!
    const int cSize = 128;
    std::vector<uint8_t> cpx(cSize * cSize * 4);
    const int scales[3] = {8, 16, 32};
    const float weights[3] = {0.55f, 0.30f, 0.15f};
    for (int y = 0; y < cSize; ++y) {
        for (int x = 0; x < cSize; ++x) {
            float v = 0.0f;
            for (int k = 0; k < 3; ++k) {
                int s = scales[k];
                int cw = cSize / s;
                int gx = x / cw, gy = y / cw;
                float fx = static_cast<float>(x % cw) / cw;
                float fy = static_cast<float>(y % cw) / cw;
                auto h = [&](int a, int b) {
                    return static_cast<float>(hash2u(31337u, ((a % s) + s) % s, ((b % s) + s) % s, s)) / 4294967296.0f;
                };
                float v00 = h(gx, gy), v10 = h(gx + 1, gy), v01 = h(gx, gy + 1), v11 = h(gx + 1, gy + 1);
                float sx = fx * fx * (3.0f - 2.0f * fx), sy = fy * fy * (3.0f - 2.0f * fy);
                v += ((v00 * (1.0f - sx) + v10 * sx) * (1.0f - sy) + (v01 * (1.0f - sx) + v11 * sx) * sy) * weights[k];
            }
            uint8_t on = v > 0.55f ? 255 : 0;
            int idx = (y * cSize + x) * 4;
            cpx[idx] = on; cpx[idx + 1] = on; cpx[idx + 2] = on; cpx[idx + 3] = 255;
        }
    }
    if (g_cloudTex) glDeleteTextures(1, &g_cloudTex);
    glGenTextures(1, &g_cloudTex);
    glBindTexture(GL_TEXTURE_2D, g_cloudTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cSize, cSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, cpx.data());

    float cloudQuad[] = { -1,-1, 1,-1, 1,1,  -1,-1, 1,1, -1,1 };
    if (g_cloudVbo) glDeleteBuffers(1, &g_cloudVbo);
    glGenBuffers(1, &g_cloudVbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_cloudVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(cloudQuad), cloudQuad, GL_STATIC_DRAW);

    // 4. Flat icon quad
    float q[] = {
        -0.5f, -0.5f, 0.0f, 0.0f, 1.0f,   0.5f, -0.5f, 0.0f, 1.0f, 1.0f,   0.5f,  0.5f, 0.0f, 1.0f, 0.0f,
        -0.5f, -0.5f, 0.0f, 0.0f, 1.0f,   0.5f,  0.5f, 0.0f, 1.0f, 0.0f,  -0.5f,  0.5f, 0.0f, 0.0f, 0.0f,
    };
    if (g_iconVbo) glDeleteBuffers(1, &g_iconVbo);
    glGenBuffers(1, &g_iconVbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_iconVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(q), q, GL_STATIC_DRAW);

    // 5. True 3D textured mini-cube (pos3, uv2, faceIdx) — face indices match Pebble: 0=down,1=up,2=north,3=south,4=west,5=east
    std::vector<float> mc;
    auto pushF = [&](float x0,float y0,float z0, float x1,float y1,float z1,
                     float x2,float y2,float z2, float x3,float y3,float z3, float f) {
        float tri[] = {
            x0,y0,z0, 0,1, f,  x1,y1,z1, 1,1, f,  x2,y2,z2, 1,0, f,
            x0,y0,z0, 0,1, f,  x2,y2,z2, 1,0, f,  x3,y3,z3, 0,0, f,
        };
        mc.insert(mc.end(), tri, tri + 36);
    };
    pushF(-0.5f,-0.5f,-0.5f,  0.5f,-0.5f,-0.5f,  0.5f,-0.5f, 0.5f, -0.5f,-0.5f, 0.5f, 0); // down
    pushF(-0.5f, 0.5f, 0.5f,  0.5f, 0.5f, 0.5f,  0.5f, 0.5f,-0.5f, -0.5f, 0.5f,-0.5f, 1); // up
    pushF( 0.5f,-0.5f,-0.5f, -0.5f,-0.5f,-0.5f, -0.5f, 0.5f,-0.5f,  0.5f, 0.5f,-0.5f, 2); // north
    pushF(-0.5f,-0.5f, 0.5f,  0.5f,-0.5f, 0.5f,  0.5f, 0.5f, 0.5f, -0.5f, 0.5f, 0.5f, 3); // south
    pushF(-0.5f,-0.5f,-0.5f, -0.5f,-0.5f, 0.5f, -0.5f, 0.5f, 0.5f, -0.5f, 0.5f,-0.5f, 4); // west
    pushF( 0.5f,-0.5f, 0.5f,  0.5f,-0.5f,-0.5f,  0.5f, 0.5f,-0.5f,  0.5f, 0.5f, 0.5f, 5); // east
    if (g_miniCubeVbo) glDeleteBuffers(1, &g_miniCubeVbo);
    glGenBuffers(1, &g_miniCubeVbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_miniCubeVbo);
    glBufferData(GL_ARRAY_BUFFER, mc.size() * sizeof(float), mc.data(), GL_STATIC_DRAW);
}

const BlockFaceInfo& getBlockFaces(int32_t itemId) {
    auto it = g_blockFaceCache.find(itemId);
    if (it != g_blockFaceCache.end()) return it->second;
    BlockFaceInfo info;
    if (itemId > 0 && pb_get_block_face_layers(itemId, info.layers, info.tint)) {
        info.isCube = true;
    }
    auto res = g_blockFaceCache.emplace(itemId, info);
    return res.first->second;
}

GLuint getItemIconTex(int32_t itemId) {
    if (itemId <= 0) return 0;
    auto it = g_iconTextures.find(itemId);
    if (it != g_iconTextures.end()) return it->second;
    uint8_t rgba[1024] = {};
    if (!pb_get_item_icon(itemId, rgba)) { g_iconTextures[itemId] = 0; return 0; }
    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 16, 16, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    g_iconTextures[itemId] = tex;
    return tex;
}

MobModelGPU* getMobModel(int32_t typeIdx) {
    auto it = g_mobModels.find(typeIdx);
    if (it != g_mobModels.end()) return it->second.vertCount > 0 ? &it->second : nullptr;
    int32_t hdr[6] = {};
    if (!pb_build_mob_model(typeIdx, hdr) || hdr[0] <= 0 || hdr[1] <= 0 || hdr[2] <= 0) {
        g_mobModels[typeIdx] = MobModelGPU{};
        return nullptr;
    }
    int32_t vCount = hdr[0], skinW = hdr[1], skinH = hdr[2];
    std::vector<float> verts(static_cast<size_t>(vCount) * 9);
    std::vector<uint8_t> skin(static_cast<size_t>(skinW) * static_cast<size_t>(skinH) * 4);
    MobModelGPU gpu;
    gpu.vertCount = vCount; gpu.partCount = hdr[3]; gpu.animKind = hdr[4]; gpu.scale = static_cast<float>(hdr[5]) / 1000.0f;
    pb_copy_mob_model(verts.data(), skin.data(), gpu.pivots, gpu.rots, gpu.roles);

    glGenBuffers(1, &gpu.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, gpu.vbo);
    glBufferData(GL_ARRAY_BUFFER, verts.size() * sizeof(float), verts.data(), GL_STATIC_DRAW);

    glGenTextures(1, &gpu.tex);
    glBindTexture(GL_TEXTURE_2D, gpu.tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, skinW, skinH, 0, GL_RGBA, GL_UNSIGNED_BYTE, skin.data());

    auto res = g_mobModels.emplace(typeIdx, gpu);
    return &res.first->second;
}

void poseMobParts(const MobModelGPU& gpu, float headYaw, float pitch, float swing, float amp, float timeSec, float entX, float outParts[24 * 16]) {
    float walkA = std::cos(swing * 0.6662f) * 1.2f * amp;
    float walkB = std::cos(swing * 0.6662f + 3.14159265f) * 1.2f * amp;
    float idle = std::sin(timeSec * 2.0f + entX) * 0.02f;
    int ak = gpu.animKind;

    for (int i = 0; i < 24; ++i) {
        float* m = &outParts[i * 16];
        mat4Identity(m);
        if (i >= gpu.partCount) continue;
        mat4Translate(m, gpu.pivots[i * 3 + 0], gpu.pivots[i * 3 + 1], gpu.pivots[i * 3 + 2]);
        float brx = gpu.rots[i * 3 + 0], bry = gpu.rots[i * 3 + 1], brz = gpu.rots[i * 3 + 2];
        if (brz != 0.0f) mat4RotateZ(m, brz);
        if (bry != 0.0f) mat4RotateY(m, bry);
        if (brx != 0.0f) mat4RotateX(m, brx);

        int role = gpu.roles[i];
        if (ak == 1 || ak == 2 || ak == 3) {
            if (role == 1) { mat4RotateY(m, headYaw); mat4RotateX(m, -pitch); }
            else if (role == 2) mat4RotateX(m, ak == 1 ? (1.570796f + idle * 4.0f) : (walkA * 0.8f));
            else if (role == 3) mat4RotateX(m, ak == 1 ? (1.570796f - idle * 4.0f) : (walkB * 0.8f));
            else if (role == 4) mat4RotateX(m, walkA);
            else if (role == 5) mat4RotateX(m, walkB);
            else if (role == 10) mat4RotateY(m, std::sin(timeSec * 18.0f) * 0.8f + 0.3f);
            else if (role == 11) mat4RotateY(m, -std::sin(timeSec * 18.0f) * 0.8f - 0.3f);
        } else if (ak == 4) {
            if (role == 1) { mat4RotateY(m, headYaw * 0.6f); mat4RotateX(m, -pitch * 0.6f); }
            else if (role == 6 || role == 9) mat4RotateX(m, walkA);
            else if (role == 7 || role == 8) mat4RotateX(m, walkB);
            else if (role == 12) mat4RotateX(m, -0.6f - std::sin(timeSec * 3.0f) * 0.15f * (1.0f + amp * 2.0f));
        } else if (ak == 5) {
            if (role == 1) { mat4RotateY(m, headYaw); mat4RotateX(m, -pitch); }
            else if (role == 6 || role == 9) mat4RotateX(m, walkA * 0.6f);
            else if (role == 7 || role == 8) mat4RotateX(m, walkB * 0.6f);
        } else if (ak == 6) {
            if (role == 1) mat4RotateY(m, headYaw * 0.4f);
            else if (role >= 4 && role <= 9) {
                float side = (role % 2 == 0) ? -1.0f : 1.0f;
                mat4RotateZ(m, -side * (0.45f + std::abs(walkA) * 0.2f));
            }
        } else if (ak == 7) {
            if (role == 1) { mat4RotateY(m, headYaw); mat4RotateX(m, -pitch); }
            else if (role == 4) mat4RotateX(m, walkA);
            else if (role == 5) mat4RotateX(m, walkB);
            else if (role == 10) mat4RotateZ(m, std::sin(timeSec * 12.0f) * 0.25f);
            else if (role == 11) mat4RotateZ(m, -std::sin(timeSec * 12.0f) * 0.25f);
        } else if (ak == 8) {
            float squish = 1.0f + std::sin(timeSec * 6.0f + entX) * 0.06f * (1.0f + amp);
            mat4Scale(m, squish, 1.0f / squish, squish);
        } else if (ak == 9) { // Squid / Glow Squid: 8 waving tentacles!
            if (role >= 20 && role <= 28) {
                float ti = static_cast<float>(role - 20);
                float ang = ti / 8.0f * 6.283185f;
                float sway = std::sin(timeSec * 4.5f + ti + entX) * 0.38f + 0.35f * amp;
                mat4RotateX(m, std::cos(ang) * sway);
                mat4RotateZ(m, -std::sin(ang) * sway);
            }
        } else if (ak == 10) { // Bat: rapid wing flapping!
            if (role == 10) mat4RotateY(m, std::sin(timeSec * 22.0f + entX) * 0.95f + 0.35f);
            else if (role == 11) mat4RotateY(m, -std::sin(timeSec * 22.0f + entX) * 0.95f - 0.35f);
        } else if (ak == 11) { // Fish / Dolphin
            if (role == 12) mat4RotateY(m, std::sin(timeSec * 8.0f + swing) * 0.5f);
            else if (role == 1) mat4RotateX(m, -pitch * 0.5f);
        } else if (ak == 12) { // Bee
            if (role == 10) mat4RotateY(m, std::sin(timeSec * 38.0f) * 0.9f + 0.3f);
            else if (role == 11) mat4RotateY(m, -std::sin(timeSec * 38.0f) * 0.9f - 0.3f);
        } else if (ak == 13) { // Parrot / Phantom
            if (role == 10) mat4RotateZ(m, std::sin(timeSec * 16.0f + entX) * 0.55f + 0.25f);
            else if (role == 11) mat4RotateZ(m, -std::sin(timeSec * 16.0f + entX) * 0.55f - 0.25f);
            else if (role == 1) { mat4RotateY(m, headYaw); mat4RotateX(m, -pitch); }
        } else if (ak == 14) { // Rabbit / Frog
            float hop = std::max(0.0f, std::sin(swing * 1.2f) * amp * 2.0f);
            if (role == 8 || role == 9) mat4RotateX(m, -hop * 0.8f);
            else if (role == 6 || role == 7) mat4RotateX(m, hop * 0.5f);
        } else if (ak == 15) { // Ghast tentacles
            if (role >= 20) mat4RotateX(m, std::sin(timeSec * 2.2f + static_cast<float>(role)) * 0.28f);
        } else if (ak == 16) { // Ender Dragon
            if (role == 10) mat4RotateZ(m, std::sin(timeSec * 2.0f) * 0.55f + 0.12f);
            else if (role == 11) mat4RotateZ(m, -std::sin(timeSec * 2.0f) * 0.55f - 0.12f);
            else if (role == 1) { mat4RotateY(m, headYaw * 0.5f); mat4RotateX(m, -pitch * 0.5f); }
        } else if (ak == 17) { // Snowman / Strider / Silverfish
            if (role == 1) mat4RotateY(m, headYaw);
            else if (role == 4) mat4RotateX(m, walkA);
            else if (role == 5) mat4RotateX(m, walkB);
        }
    }
}

void drawMiniCube(const BlockFaceInfo& bf, const float* mvp, float dayLight) {
    glUseProgram(g_miniCubeProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_atlasTex);
    glUniform1i(uM_atlas, 0);
    glUniform1i(uM_atlasCols, g_atlasCols);
    glUniform1i(uM_atlasCell, g_atlasCell);
    glUniform2f(uM_atlasSize, static_cast<float>(g_atlasW), static_cast<float>(g_atlasH));
    glUniform1iv(uM_faces, 6, bf.layers);
    glUniform3f(uM_tint, bf.tint[0], bf.tint[1], bf.tint[2]);
    glUniform1f(uM_light, dayLight);
    glUniformMatrix4fv(uM_mvp, 1, GL_FALSE, mvp);

    glBindBuffer(GL_ARRAY_BUFFER, g_miniCubeVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 24, reinterpret_cast<void*>(12));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 1, GL_FLOAT, GL_FALSE, 24, reinterpret_cast<void*>(20));
    glDisableVertexAttribArray(3);
    glDrawArrays(GL_TRIANGLES, 0, 36);
}

void uploadLayer(LayerGPU& out, int32_t layerKind, int32_t vCount, int32_t iCount) {
    out.destroy();
    if (vCount <= 0 || iCount <= 0) return;
    g_tmpData.resize(static_cast<size_t>(vCount) * 7);
    g_tmpIdx.resize(static_cast<size_t>(iCount));
    pb_copy_mesh_layer(layerKind, g_tmpData.data(), g_tmpIdx.data());

    glGenBuffers(1, &out.vbo);
    glBindBuffer(GL_ARRAY_BUFFER, out.vbo);
    glBufferData(GL_ARRAY_BUFFER, g_tmpData.size() * sizeof(uint32_t), g_tmpData.data(), GL_STATIC_DRAW);

    glGenBuffers(1, &out.ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out.ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, g_tmpIdx.size() * sizeof(uint32_t), g_tmpIdx.data(), GL_STATIC_DRAW);
    out.indexCount = iCount;
}

void drainMeshQueues(int maxUploadsPerFrame) {
    if (pb_pop_clear()) {
        for (auto& kv : g_sections) kv.second.destroy();
        g_sections.clear();
    }
    int32_t rcx = 0, rcz = 0, rsec = 0;
    while (pb_pop_remove(&rcx, &rcz, &rsec)) {
        for (int32_t sy = 0; sy < rsec; ++sy) {
            SectionKey k{rcx, sy, rcz};
            auto it = g_sections.find(k);
            if (it != g_sections.end()) { it->second.destroy(); g_sections.erase(it); }
        }
    }
    int32_t hdr[10];
    for (int n = 0; n < maxUploadsPerFrame; ++n) {
        if (!pb_pop_mesh(hdr)) break;
        SectionKey k{hdr[0], hdr[1], hdr[2]};
        auto& sec = g_sections[k];
        sec.cx = hdr[0]; sec.sy = hdr[1]; sec.cz = hdr[2]; sec.minY = hdr[3];
        uploadLayer(sec.opaque, 0, hdr[4], hdr[5]);
        uploadLayer(sec.cutout, 1, hdr[6], hdr[7]);
        uploadLayer(sec.translucent, 2, hdr[8], hdr[9]);
        pb_release_mesh();
    }
}

void drawLayer(const LayerGPU& l) {
    glBindBuffer(GL_ARRAY_BUFFER, l.vbo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, l.ibo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 28, reinterpret_cast<void*>(12));
    glEnableVertexAttribArray(2);
    glVertexAttribIPointer(2, 1, GL_UNSIGNED_INT, 28, reinterpret_cast<void*>(20));
    glEnableVertexAttribArray(3);
    glVertexAttribIPointer(3, 1, GL_UNSIGNED_INT, 28, reinterpret_cast<void*>(24));
    glDrawElements(GL_TRIANGLES, l.indexCount, GL_UNSIGNED_INT, nullptr);
}

void initAtlasTexture() {
    int32_t cols = 32, rows = 1, cell = 18, count = 0;
    const uint8_t* pixels = pb_get_atlas(&cols, &rows, &cell, &count);
    if (!pixels || count <= 0) { LOGE("pb_get_atlas returned null!"); return; }
    g_atlasCols = cols; g_atlasCell = cell; g_atlasW = cols * cell; g_atlasH = rows * cell;
    if (g_atlasTex) glDeleteTextures(1, &g_atlasTex);
    glGenTextures(1, &g_atlasTex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_atlasTex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, g_atlasW, g_atlasH, 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
}

void drawFirstPersonHands(float dayLight, float timeSec) {
    float h[8] = {};
    pb_get_hand_state(h);
    int32_t mainId = static_cast<int32_t>(h[0] + 0.5f);
    int32_t offId = static_cast<int32_t>(h[1] + 0.5f);
    float attack = h[2];
    bool usingItem = h[3] > 0.5f;
    float swing = h[4], amp = h[5];

    float handProj[16];
    mat4Perspective(handProj, 65.0f * 3.14159265f / 180.0f, static_cast<float>(g_viewW) / static_cast<float>(g_viewH), 0.05f, 10.0f);

    glClear(GL_DEPTH_BUFFER_BIT);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);

    float bobX = std::sin(swing * 0.6662f) * 0.025f * amp;
    float bobY = std::abs(std::cos(swing * 0.6662f)) * 0.025f * amp;
    float atkArc = std::sin(attack * 3.14159265f);
    float eatBob = usingItem ? std::sin(timeSec * 22.0f) * 0.04f : 0.0f;

    float sr = 0.86f * std::max(0.32f, dayLight), sg = 0.68f * std::max(0.32f, dayLight), sb = 0.54f * std::max(0.32f, dayLight);
    float slR = 0.24f * std::max(0.32f, dayLight), slG = 0.56f * std::max(0.32f, dayLight), slB = 0.68f * std::max(0.32f, dayLight);

    auto drawArm = [&](float side, float armSwing, float useLift, int32_t itemId) {
        float m[16]; mat4Identity(m);
        mat4Translate(m, side * 0.66f + bobX * side, -0.52f - bobY + useLift * 0.16f + eatBob, -0.92f - armSwing * 0.18f);
        mat4RotateY(m, side * -0.45f - side * armSwing * 0.4f);
        mat4RotateX(m, 0.35f - armSwing * 0.85f);
        mat4RotateZ(m, side * 0.18f);
        float mvp[16]; mat4Mul(mvp, handProj, m);

        g_handBoxVerts.clear();
        pushBoxVertsTo(g_handBoxVerts, -0.11f, -0.34f, -0.11f, 0.22f, 0.24f, 0.22f, slR, slG, slB, 1.0f);
        pushBoxVertsTo(g_handBoxVerts, -0.105f, -0.10f, -0.105f, 0.21f, 0.26f, 0.21f, sr, sg, sb, 1.0f);

        glUseProgram(g_boxProg);
        glUniformMatrix4fv(uB_mvp, 1, GL_FALSE, mvp);
        glUniform3f(uB_fogColor, 0.0f, 0.0f, 0.0f);
        glUniform2f(uB_fog, 999.0f, 1000.0f);
        glBindBuffer(GL_ARRAY_BUFFER, g_boxVbo);
        glBufferData(GL_ARRAY_BUFFER, g_handBoxVerts.size() * sizeof(float), g_handBoxVerts.data(), GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 28, reinterpret_cast<void*>(12));
        glDisableVertexAttribArray(2);
        glDisableVertexAttribArray(3);
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(g_handBoxVerts.size() / 7));

        if (itemId > 0) {
            const BlockFaceInfo& bf = getBlockFaces(itemId);
            if (bf.isCube) {
                // TRUE 3D textured cube in hand!
                float bm[16]; mat4Identity(bm);
                mat4Translate(bm, side * 0.56f + bobX * side, -0.22f - bobY + useLift * 0.22f + eatBob, -0.88f - armSwing * 0.22f);
                mat4RotateY(bm, side * 0.65f - side * armSwing * 0.55f);
                mat4RotateX(bm, 0.25f - armSwing * 0.65f);
                mat4Scale(bm, 0.30f, 0.30f, 0.30f);
                float bmvp[16]; mat4Mul(bmvp, handProj, bm);
                drawMiniCube(bf, bmvp, dayLight);
            } else {
                GLuint tex = getItemIconTex(itemId);
                if (tex) {
                    float im[16]; mat4Identity(im);
                    mat4Translate(im, side * 0.56f + bobX * side, -0.22f - bobY + useLift * 0.22f + eatBob, -0.86f - armSwing * 0.22f);
                    mat4RotateY(im, side * -0.18f - side * armSwing * 0.5f);
                    mat4RotateX(im, -armSwing * 0.7f);
                    mat4Scale(im, 0.36f, 0.36f, 0.36f);
                    float imvp[16]; mat4Mul(imvp, handProj, im);
                    glUseProgram(g_iconProg);
                    glActiveTexture(GL_TEXTURE0);
                    glBindTexture(GL_TEXTURE_2D, tex);
                    glUniform1i(uI_tex, 0);
                    glUniform1f(uI_light, dayLight);
                    glUniformMatrix4fv(uI_mvp, 1, GL_FALSE, imvp);
                    glBindBuffer(GL_ARRAY_BUFFER, g_iconVbo);
                    glEnableVertexAttribArray(0);
                    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<void*>(0));
                    glEnableVertexAttribArray(1);
                    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<void*>(12));
                    glDisableVertexAttribArray(2);
                    glDisableVertexAttribArray(3);
                    glDrawArrays(GL_TRIANGLES, 0, 6);
                }
            }
        }
    };

    drawArm(1.0f, atkArc, usingItem ? 1.0f : 0.0f, mainId);
    drawArm(-1.0f, 0.0f, offId > 0 ? 0.15f : -0.45f, offId);
}

void clearGpuCaches() {
    for (auto& kv : g_sections) { kv.second.opaque = {}; kv.second.cutout = {}; kv.second.translucent = {}; }
    g_sections.clear();
    g_mobModels.clear();
    g_iconTextures.clear();
    g_blockFaceCache.clear();
}

} // namespace

extern "C" {

JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeInit(JNIEnv* env, jobject, jstring supportDir) {
    const char* dir = env->GetStringUTFChars(supportDir, nullptr);
    pb_init(dir);
    env->ReleaseStringUTFChars(supportDir, dir);
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeCreateWorld(JNIEnv* env, jobject, jstring name, jstring seed, jint mode, jint diff) {
    const char* n = env->GetStringUTFChars(name, nullptr);
    const char* s = env->GetStringUTFChars(seed, nullptr);
    for (auto& kv : g_sections) kv.second.destroy();
    g_sections.clear();
    pb_create_world(n, s, mode, diff);
    g_worldActive = true;
    env->ReleaseStringUTFChars(name, n);
    env->ReleaseStringUTFChars(seed, s);
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeSetSettings(JNIEnv*, jobject, jint rd, jint fov, jboolean autoJump, jfloat gamma, jfloat sens) {
    pb_set_settings(rd, fov, autoJump ? 1 : 0, gamma, sens);
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeSetScreenOpen(JNIEnv*, jobject, jboolean open, jboolean pauses) {
    pb_set_screen_open(open ? 1 : 0, pauses ? 1 : 0);
}

JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeSurfaceCreated(JNIEnv*, jobject) {
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glFrontFace(GL_CW);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    g_chunkProg = linkProgram(kChunkVS, kChunkFS);
    uC_mvp = glGetUniformLocation(g_chunkProg, "uViewProj");
    uC_origin = glGetUniformLocation(g_chunkProg, "uOrigin");
    uC_light = glGetUniformLocation(g_chunkProg, "uLight");
    uC_fog = glGetUniformLocation(g_chunkProg, "uFog");
    uC_fogColor = glGetUniformLocation(g_chunkProg, "uFogColor");
    uC_time = glGetUniformLocation(g_chunkProg, "uTime");
    uC_atlas = glGetUniformLocation(g_chunkProg, "uAtlas");
    uC_atlasCols = glGetUniformLocation(g_chunkProg, "uAtlasCols");
    uC_atlasCell = glGetUniformLocation(g_chunkProg, "uAtlasCell");
    uC_atlasSize = glGetUniformLocation(g_chunkProg, "uAtlasSize");

    g_boxProg = linkProgram(kBoxVS, kBoxFS);
    uB_mvp = glGetUniformLocation(g_boxProg, "uMVP");
    uB_fogColor = glGetUniformLocation(g_boxProg, "uFogColor");
    uB_fog = glGetUniformLocation(g_boxProg, "uFogRange");

    g_entProg = linkProgram(kEntityVS, kEntityFS);
    uE_vp = glGetUniformLocation(g_entProg, "uViewProj");
    uE_model = glGetUniformLocation(g_entProg, "uModel");
    uE_parts = glGetUniformLocation(g_entProg, "uParts[0]");
    uE_tex = glGetUniformLocation(g_entProg, "uTex");
    uE_light = glGetUniformLocation(g_entProg, "uLight");
    uE_hurt = glGetUniformLocation(g_entProg, "uHurt");
    uE_fogColor = glGetUniformLocation(g_entProg, "uFogColor");
    uE_fog = glGetUniformLocation(g_entProg, "uFogRange");

    g_iconProg = linkProgram(kIconVS, kIconFS);
    uI_mvp = glGetUniformLocation(g_iconProg, "uMVP");
    uI_tex = glGetUniformLocation(g_iconProg, "uTex");
    uI_light = glGetUniformLocation(g_iconProg, "uLight");

    g_skyProg = linkProgram(kSkyVS, kSkyFS);
    uS_mvp = glGetUniformLocation(g_skyProg, "uMVP");
    uS_zenith = glGetUniformLocation(g_skyProg, "uZenith");
    uS_horizon = glGetUniformLocation(g_skyProg, "uHorizon");

    g_cloudProg = linkProgram(kCloudVS, kCloudFS);
    uCl_mvp = glGetUniformLocation(g_cloudProg, "uMVP");
    uCl_offset = glGetUniformLocation(g_cloudProg, "uOffset");
    uCl_scroll = glGetUniformLocation(g_cloudProg, "uScroll");
    uCl_tex = glGetUniformLocation(g_cloudProg, "uCloudTex");

    g_miniCubeProg = linkProgram(kMiniCubeVS, kMiniCubeFS);
    uM_mvp = glGetUniformLocation(g_miniCubeProg, "uMVP");
    uM_atlas = glGetUniformLocation(g_miniCubeProg, "uAtlas");
    uM_atlasCols = glGetUniformLocation(g_miniCubeProg, "uAtlasCols");
    uM_atlasCell = glGetUniformLocation(g_miniCubeProg, "uAtlasCell");
    uM_atlasSize = glGetUniformLocation(g_miniCubeProg, "uAtlasSize");
    uM_faces = glGetUniformLocation(g_miniCubeProg, "uFaces[0]");
    uM_tint = glGetUniformLocation(g_miniCubeProg, "uTint");
    uM_light = glGetUniformLocation(g_miniCubeProg, "uLight");

    glGenBuffers(1, &g_boxVbo);
    buildSkyCloudsAndMiniCube();
    initAtlasTexture();
    clearGpuCaches();
}

JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeSurfaceChanged(JNIEnv*, jobject, jint w, jint h) {
    g_viewW = std::max(1, static_cast<int32_t>(w));
    g_viewH = std::max(1, static_cast<int32_t>(h));
    glViewport(0, 0, g_viewW, g_viewH);
}

JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeClearRemotePlayers(JNIEnv*, jobject) { g_remotePlayers.clear(); }
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeAddRemotePlayer(
    JNIEnv*, jobject,
    jfloat x, jfloat y, jfloat z, jfloat yaw,
    jfloat hr, jfloat hg, jfloat hb, jfloat br, jfloat bg, jfloat bb,
    jfloat ar, jfloat ag, jfloat ab, jfloat lr, jfloat lg, jfloat lb
) {
    g_remotePlayers.push_back({x, y, z, yaw, hr, hg, hb, br, bg, bb, ar, ag, ab, lr, lg, lb});
}

JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeDrawFrame(JNIEnv* env, jobject, jfloat dtMs, jfloatArray outCam, jintArray outHud) {
    pb_frame(static_cast<double>(dtMs));
    drainMeshQueues(4); // low-end friendly upload cap (no frame hitching!)

    float cam[18] = {};
    pb_get_cam_and_sky(cam);
    int32_t hud[16] = {};
    pb_get_hud(hud);

    if (outCam) env->SetFloatArrayRegion(outCam, 0, 18, cam);
    if (outHud) env->SetIntArrayRegion(outHud, 0, 16, hud);

    float fogR = cam[9], fogG = cam[10], fogB = cam[11];
    float zenR = cam[12], zenG = cam[13], zenB = cam[14];
    float dayLight = cam[8], timeSec = cam[17];
    glClearColor(fogR, fogG, fogB, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    if (!g_worldActive || g_sections.empty()) return;

    float camX = cam[0], camY = cam[1], camZ = cam[2];
    float yaw = cam[3], pitch = cam[4], fovDeg = std::max(45.0f, cam[5]);
    float dirX = std::cos(pitch) * -std::sin(yaw);
    float dirY = std::sin(-pitch);
    float dirZ = std::cos(pitch) * std::cos(yaw);

    float proj[16], view[16], viewProj[16];
    mat4Perspective(proj, fovDeg * 3.14159265f / 180.0f, static_cast<float>(g_viewW) / static_cast<float>(g_viewH), 0.05f, 220.0f);
    mat4LookDir(view, dirX, dirY, dirZ);
    mat4Mul(viewProj, proj, view);

    float fogStart = 32.0f, fogEnd = 80.0f;
    if (cam[6] > 0.5f) { fogStart = 4.0f; fogEnd = 24.0f; }
    else if (cam[7] > 0.5f) { fogStart = 1.0f; fogEnd = 7.0f; }

    // 0. Sky Dome + Stars + Organic Drifting Pebble Clouds!
    if (cam[6] < 0.5f && cam[7] < 0.5f) {
        glDepthMask(GL_FALSE);
        glDisable(GL_CULL_FACE);
        glUseProgram(g_skyProg);
        glUniformMatrix4fv(uS_mvp, 1, GL_FALSE, viewProj);
        glUniform3f(uS_zenith, zenR, zenG, zenB);
        glUniform3f(uS_horizon, fogR, fogG, fogB);
        glBindBuffer(GL_ARRAY_BUFFER, g_skyVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, nullptr);
        glDisableVertexAttribArray(1);
        glDisableVertexAttribArray(2);
        glDisableVertexAttribArray(3);
        glDrawArrays(GL_TRIANGLES, 0, 36);

        if (dayLight < 0.55f && g_starCount > 0) {
            glUseProgram(g_boxProg);
            glUniformMatrix4fv(uB_mvp, 1, GL_FALSE, viewProj);
            glUniform3f(uB_fogColor, fogR, fogG, fogB);
            glUniform2f(uB_fog, 999.0f, 1000.0f);
            glBindBuffer(GL_ARRAY_BUFFER, g_starVbo);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, reinterpret_cast<void*>(0));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 28, reinterpret_cast<void*>(12));
            glDrawArrays(GL_TRIANGLES, 0, g_starCount);
        }

        // Organic irregular drifting Minecraft/Pebble cloud layer!
        glEnable(GL_BLEND);
        glUseProgram(g_cloudProg);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g_cloudTex);
        glUniform1i(uCl_tex, 0);
        glUniformMatrix4fv(uCl_mvp, 1, GL_FALSE, viewProj);
        glUniform4f(uCl_offset, 0.0f, 192.0f - camY, 0.0f, 180.0f);
        float cScrollX = std::fmod(camX * 0.0028f + timeSec * 0.006f, 1.0f);
        float cScrollZ = std::fmod(camZ * 0.0028f + timeSec * 0.0015f, 1.0f);
        glUniform4f(uCl_scroll, cScrollX, cScrollZ, 0.25f + 0.74f * dayLight, 175.0f);
        glBindBuffer(GL_ARRAY_BUFFER, g_cloudVbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, nullptr);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glDepthMask(GL_TRUE);
    }

    // Distance + behind-camera culling helper for huge low-end speedup!
    auto visibleSection = [&](const SectionGPU& s, float& ox, float& oy, float& oz) -> bool {
        ox = static_cast<float>(s.cx * 16) - camX;
        oy = static_cast<float>(s.minY + s.sy * 16) - camY;
        oz = static_cast<float>(s.cz * 16) - camZ;
        float mx = ox + 8.0f, my = oy + 8.0f, mz = oz + 8.0f;
        float distSq = mx * mx + mz * mz;
        if (distSq > (fogEnd + 24.0f) * (fogEnd + 24.0f)) return false;
        // Skip sections strictly behind camera (outside 18m sphere)
        if (distSq > 324.0f && (mx * dirX + my * dirY + mz * dirZ) < -18.0f) return false;
        return true;
    };

    glUseProgram(g_chunkProg);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_atlasTex);
    glUniform1i(uC_atlas, 0);
    glUniform1i(uC_atlasCols, g_atlasCols);
    glUniform1i(uC_atlasCell, g_atlasCell);
    glUniform2f(uC_atlasSize, static_cast<float>(g_atlasW), static_cast<float>(g_atlasH));
    glUniformMatrix4fv(uC_mvp, 1, GL_FALSE, viewProj);
    glUniform4f(uC_light, dayLight, 0.65f, 0.14f, 0.0f);
    glUniform3f(uC_fogColor, fogR, fogG, fogB);
    glUniform1f(uC_time, timeSec);

    float ox = 0, oy = 0, oz = 0;

    // 1. Opaque pass
    glEnable(GL_CULL_FACE);
    glFrontFace(GL_CW);
    glCullFace(GL_BACK);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glUniform4f(uC_fog, fogStart, fogEnd, 0.0f, 1.0f);
    for (const auto& kv : g_sections) {
        const auto& s = kv.second;
        if (s.opaque.indexCount <= 0 || !visibleSection(s, ox, oy, oz)) continue;
        glUniform4f(uC_origin, ox, oy, oz, timeSec);
        drawLayer(s.opaque);
    }

    // 2. Cutout pass
    glDisable(GL_CULL_FACE);
    glUniform4f(uC_fog, fogStart, fogEnd, 0.5f, 1.0f);
    for (const auto& kv : g_sections) {
        const auto& s = kv.second;
        if (s.cutout.indexCount <= 0 || !visibleSection(s, ox, oy, oz)) continue;
        glUniform4f(uC_origin, ox, oy, oz, timeSec);
        drawLayer(s.cutout);
    }

    // 3. Translucent pass (water, ice, stained glass)
    glEnable(GL_BLEND);
    glDepthMask(GL_FALSE);
    glUniform4f(uC_fog, fogStart, fogEnd, 0.0f, 0.85f);
    for (const auto& kv : g_sections) {
        const auto& s = kv.second;
        if (s.translucent.indexCount <= 0 || !visibleSection(s, ox, oy, oz)) continue;
        glUniform4f(uC_origin, ox, oy, oz, timeSec);
        drawLayer(s.translucent);
    }
    glDepthMask(GL_TRUE);

    // 4. Articulated 3D Mobs (FIXED facing: pi - entYaw, matching EntityRendererM.swift:393!)
    int32_t entCount = pb_get_entities(g_entityBuf, 128);
    glDisable(GL_CULL_FACE);
    float partMats[24 * 16];
    for (int i = 0; i < entCount; ++i) {
        const float* e = &g_entityBuf[i * 12];
        if (e[11] > 0.5f) continue;
        int32_t typeIdx = static_cast<int32_t>(e[10] + 0.5f);
        MobModelGPU* gpu = getMobModel(typeIdx);
        if (!gpu) continue;

        float ex = e[0] - camX, ey = e[1] - camY, ez = e[2] - camZ;
        if (ex * ex + ez * ez > fogEnd * fogEnd) continue;
        float entYaw = e[3], headYaw = e[4], entPitch = e[5];
        float swing = e[6], amp = e[7], hurt = e[8];

        float model[16]; mat4Identity(model);
        mat4Translate(model, ex, ey, ez);
        mat4RotateY(model, 3.14159265f - entYaw); // FIXED: models face -Z, rotate by pi - yaw!
        mat4Scale(model, gpu->scale, gpu->scale, gpu->scale);
        poseMobParts(*gpu, headYaw, entPitch, swing, amp, timeSec, e[0], partMats);

        glUseProgram(g_entProg);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, gpu->tex);
        glUniform1i(uE_tex, 0);
        glUniformMatrix4fv(uE_vp, 1, GL_FALSE, viewProj);
        glUniformMatrix4fv(uE_model, 1, GL_FALSE, model);
        glUniformMatrix4fv(uE_parts, 24, GL_FALSE, partMats);
        glUniform1f(uE_light, dayLight);
        glUniform1f(uE_hurt, hurt);
        glUniform3f(uE_fogColor, fogR, fogG, fogB);
        glUniform2f(uE_fog, fogStart, fogEnd * 1.4f);

        glBindBuffer(GL_ARRAY_BUFFER, gpu->vbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 36, reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 36, reinterpret_cast<void*>(12));
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 36, reinterpret_cast<void*>(24));
        glEnableVertexAttribArray(3);
        glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, 36, reinterpret_cast<void*>(32));
        glDrawArrays(GL_TRIANGLES, 0, gpu->vertCount);
    }

    // 4b. Spinning Dropped Blocks (TRUE 3D textured mini-cubes!) & Items (pixel-art icon quads!)
    for (int i = 0; i < entCount; ++i) {
        const float* e = &g_entityBuf[i * 12];
        if (e[11] < 0.5f) continue;
        int32_t itemId = static_cast<int32_t>(e[9] + 0.5f);
        float bob = std::sin(timeSec * 3.2f + e[0] + e[2]) * 0.08f;
        float spin = timeSec * 1.8f + e[6];
        const BlockFaceInfo& bf = getBlockFaces(itemId);
        if (bf.isCube) {
            float bm[16]; mat4Identity(bm);
            mat4Translate(bm, e[0] - camX, e[1] - camY + 0.25f + bob, e[2] - camZ);
            mat4RotateY(bm, spin);
            mat4Scale(bm, 0.28f, 0.28f, 0.28f);
            float bmvp[16]; mat4Mul(bmvp, viewProj, bm);
            drawMiniCube(bf, bmvp, dayLight);
        } else {
            GLuint tex = getItemIconTex(itemId);
            if (!tex) continue;
            float im[16]; mat4Identity(im);
            mat4Translate(im, e[0] - camX, e[1] - camY + 0.28f + bob, e[2] - camZ);
            mat4RotateY(im, spin);
            mat4Scale(im, 0.36f, 0.36f, 0.36f);
            float imvp[16]; mat4Mul(imvp, viewProj, im);
            glUseProgram(g_iconProg);
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, tex);
            glUniform1i(uI_tex, 0);
            glUniform1f(uI_light, dayLight);
            glUniformMatrix4fv(uI_mvp, 1, GL_FALSE, imvp);
            glBindBuffer(GL_ARRAY_BUFFER, g_iconVbo);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<void*>(0));
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, reinterpret_cast<void*>(12));
            glDisableVertexAttribArray(2);
            glDisableVertexAttribArray(3);
            glDrawArrays(GL_TRIANGLES, 0, 6);
        }
    }

    // 5. Sun, Moon, Wireframe & Remote LAN Players
    g_boxVerts.clear();
    float sunX = cam[15] * 105.0f, sunY = cam[16] * 105.0f, sunZ = -28.0f;
    if (sunY > -15.0f) pushBoxVerts(sunX - 7.0f, sunY - 7.0f, sunZ - 7.0f, 14.0f, 14.0f, 14.0f, 1.0f, 0.96f, 0.45f, 1.0f);
    float moonX = -sunX, moonY = -sunY, moonZ = -sunZ;
    if (moonY > -15.0f) pushBoxVerts(moonX - 5.5f, moonY - 5.5f, moonZ - 5.5f, 11.0f, 11.0f, 11.0f, 0.88f, 0.92f, 1.0f, 0.95f);
    if (hud[6] == 1) pushWireBox(static_cast<float>(hud[7]) - camX, static_cast<float>(hud[8]) - camY, static_cast<float>(hud[9]) - camZ);
    for (const auto& p : g_remotePlayers) {
        float px = p.x - camX, py = p.y - camY, pz = p.z - camZ;
        pushBoxVerts(px - 0.22f, py,         pz - 0.12f, 0.18f, 0.60f, 0.22f, p.legR, p.legG, p.legB);
        pushBoxVerts(px + 0.04f, py,         pz - 0.12f, 0.18f, 0.60f, 0.22f, p.legR, p.legG, p.legB);
        pushBoxVerts(px - 0.24f, py + 0.60f, pz - 0.14f, 0.48f, 0.65f, 0.28f, p.bodyR, p.bodyG, p.bodyB);
        pushBoxVerts(px - 0.40f, py + 0.65f, pz - 0.10f, 0.16f, 0.56f, 0.20f, p.armR, p.armG, p.armB);
        pushBoxVerts(px + 0.24f, py + 0.65f, pz - 0.10f, 0.16f, 0.56f, 0.20f, p.armR, p.armG, p.armB);
        pushBoxVerts(px - 0.22f, py + 1.25f, pz - 0.22f, 0.44f, 0.44f, 0.44f, p.headR, p.headG, p.headB);
    }
    if (!g_boxVerts.empty()) {
        glUseProgram(g_boxProg);
        glUniformMatrix4fv(uB_mvp, 1, GL_FALSE, viewProj);
        glUniform3f(uB_fogColor, fogR, fogG, fogB);
        glUniform2f(uB_fog, fogStart, fogEnd * 2.2f);
        glBindBuffer(GL_ARRAY_BUFFER, g_boxVbo);
        glBufferData(GL_ARRAY_BUFFER, g_boxVerts.size() * sizeof(float), g_boxVerts.data(), GL_DYNAMIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, reinterpret_cast<void*>(0));
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 28, reinterpret_cast<void*>(12));
        glDisableVertexAttribArray(2);
        glDisableVertexAttribArray(3);
        glDrawArrays(GL_TRIANGLES, 0, static_cast<GLsizei>(g_boxVerts.size() / 7));
    }

    // 6. First-person two hands with TRUE 3D held blocks!
    drawFirstPersonHands(dayLight, timeSec);
}

// ---- Icons, Categories, Metadata ----
JNIEXPORT jbyteArray JNICALL Java_com_pebble_android_PebbleNative_nativeGetItemIcon(JNIEnv* env, jobject, jint itemId) {
    uint8_t rgba[1024] = {};
    if (!pb_get_item_icon(itemId, rgba)) return nullptr;
    jbyteArray arr = env->NewByteArray(1024);
    env->SetByteArrayRegion(arr, 0, 1024, reinterpret_cast<const jbyte*>(rgba));
    return arr;
}
JNIEXPORT jint JNICALL Java_com_pebble_android_PebbleNative_nativeGetAllItemCount(JNIEnv*, jobject) { return pb_get_all_item_count(); }
JNIEXPORT jstring JNICALL Java_com_pebble_android_PebbleNative_nativeGetItemMeta(JNIEnv* env, jobject, jint itemId) {
    int32_t isFood = 0, isBlock = 0;
    char name[96] = {};
    if (!pb_get_item_meta(itemId, &isFood, &isBlock, name, 96)) return env->NewStringUTF("");
    int32_t cat = pb_get_item_category(itemId);
    std::string s = std::to_string(isFood) + "\t" + std::to_string(isBlock) + "\t" + name + "\t" + std::to_string(cat);
    return env->NewStringUTF(s.c_str());
}
JNIEXPORT jint JNICALL Java_com_pebble_android_PebbleNative_nativeGetSlotItemId(JNIEnv*, jobject, jint slot) { int32_t c = 0; return pb_get_slot_info(slot, &c, nullptr, 0); }
JNIEXPORT jint JNICALL Java_com_pebble_android_PebbleNative_nativeGetSlotCount(JNIEnv*, jobject, jint slot) { int32_t c = 0; int32_t id = pb_get_slot_info(slot, &c, nullptr, 0); return id > 0 ? c : 0; }

// ---- Crafting & Recipes ----
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeCraftClearGrid(JNIEnv*, jobject) { pb_craft_clear_grid(); }
JNIEXPORT jboolean JNICALL Java_com_pebble_android_PebbleNative_nativeCraftPutFromInv(JNIEnv*, jobject, jint cell, jint slot) { return pb_craft_put_from_inv(cell, slot) ? JNI_TRUE : JNI_FALSE; }
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeCraftTakeCell(JNIEnv*, jobject, jint cell) { pb_craft_take_cell(cell); }
JNIEXPORT jintArray JNICALL Java_com_pebble_android_PebbleNative_nativeCraftGetCell(JNIEnv* env, jobject, jint cell) {
    int32_t c = 0, id = pb_craft_get_cell(cell, &c);
    jint out[2] = {id, c}; jintArray arr = env->NewIntArray(2); env->SetIntArrayRegion(arr, 0, 2, out); return arr;
}
JNIEXPORT jintArray JNICALL Java_com_pebble_android_PebbleNative_nativeCraftMatch(JNIEnv* env, jobject, jint gw, jint gh) {
    int32_t c = 0, id = pb_craft_match(gw, gh, &c);
    jint out[2] = {id, c}; jintArray arr = env->NewIntArray(2); env->SetIntArrayRegion(arr, 0, 2, out); return arr;
}
JNIEXPORT jint JNICALL Java_com_pebble_android_PebbleNative_nativeCraftExecute(JNIEnv*, jobject, jint gw, jint gh) { return pb_craft_execute(gw, gh); }
JNIEXPORT jint JNICALL Java_com_pebble_android_PebbleNative_nativeRecipeCount(JNIEnv*, jobject) { return pb_recipe_count(); }
JNIEXPORT jintArray JNICALL Java_com_pebble_android_PebbleNative_nativeRecipeInfo(JNIEnv* env, jobject, jint idx) {
    int32_t grid[9] = {}, count = 0, outId = pb_recipe_info(idx, grid, &count);
    jint out[11]; out[0] = outId; out[1] = count;
    for (int i = 0; i < 9; ++i) out[2 + i] = grid[i];
    jintArray arr = env->NewIntArray(11); env->SetIntArrayRegion(arr, 0, 11, out); return arr;
}
JNIEXPORT jint JNICALL Java_com_pebble_android_PebbleNative_nativeRecipeAutofill(JNIEnv*, jobject, jint idx, jint gw, jint gh) { return pb_recipe_autofill(idx, gw, gh); }

// ---- Bed Sleep APIs ----
JNIEXPORT jint JNICALL Java_com_pebble_android_PebbleNative_nativeIsSleeping(JNIEnv*, jobject) { return pb_is_sleeping(); }
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeLeaveBed(JNIEnv*, jobject) { pb_leave_bed(); }
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeSleepSkipMorning(JNIEnv*, jobject) { pb_sleep_skip_morning(); }

// ---- LAN World & Block Sync ----
JNIEXPORT jintArray JNICALL Java_com_pebble_android_PebbleNative_nativeGetWorldSyncInfo(JNIEnv* env, jobject) {
    int32_t ints[3] = {}; float pos[3] = {};
    if (!pb_get_world_sync_info(ints, pos)) return env->NewIntArray(0);
    jint out[6] = {ints[0], ints[1], ints[2], static_cast<jint>(pos[0] * 100.0f), static_cast<jint>(pos[1] * 100.0f), static_cast<jint>(pos[2] * 100.0f)};
    jintArray arr = env->NewIntArray(6); env->SetIntArrayRegion(arr, 0, 6, out); return arr;
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeJoinSyncedWorld(JNIEnv*, jobject, jint seed, jint mode, jint dayTime, jfloat x, jfloat y, jfloat z) {
    for (auto& kv : g_sections) kv.second.destroy();
    g_sections.clear();
    pb_join_synced_world(seed, mode, dayTime, x, y, z);
    g_worldActive = true;
}
JNIEXPORT jstring JNICALL Java_com_pebble_android_PebbleNative_nativePopLocalBlockEdit(JNIEnv* env, jobject) {
    int32_t xyz[3] = {}; char name[96] = {};
    if (!pb_pop_local_block_edit(xyz, name, 96)) return env->NewStringUTF("");
    std::string s = std::to_string(xyz[0]) + "\t" + std::to_string(xyz[1]) + "\t" + std::to_string(xyz[2]) + "\t" + name;
    return env->NewStringUTF(s.c_str());
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeApplyRemoteBlock(JNIEnv* env, jobject, jint x, jint y, jint z, jstring name) {
    const char* n = env->GetStringUTFChars(name, nullptr);
    pb_apply_remote_block(x, y, z, n);
    env->ReleaseStringUTFChars(name, n);
}

// ---- Commands, Input, Save/Load ----
JNIEXPORT jstring JNICALL Java_com_pebble_android_PebbleNative_nativeRunCommand(JNIEnv* env, jobject, jstring cmd) {
    const char* c = env->GetStringUTFChars(cmd, nullptr);
    char buf[384] = {}; pb_run_command(c, buf, 384); env->ReleaseStringUTFChars(cmd, c);
    return env->NewStringUTF(buf);
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeKeyDown(JNIEnv* env, jobject, jstring code, jdouble nowMs) {
    const char* c = env->GetStringUTFChars(code, nullptr); pb_key_down(c, nowMs); env->ReleaseStringUTFChars(code, c);
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeKeyUp(JNIEnv* env, jobject, jstring code) {
    const char* c = env->GetStringUTFChars(code, nullptr); pb_key_up(c); env->ReleaseStringUTFChars(code, c);
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeMouseDown(JNIEnv*, jobject, jint btn) { pb_mouse_down(btn); }
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeMouseUp(JNIEnv*, jobject, jint btn) { pb_mouse_up(btn); }
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeMouseDelta(JNIEnv*, jobject, jdouble dx, jdouble dy) { pb_mouse_delta(dx, dy); }
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeSelectSlot(JNIEnv*, jobject, jint slot) { pb_select_slot(slot); }
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeRespawn(JNIEnv*, jobject) { pb_respawn(); }
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeSaveExit(JNIEnv*, jobject) {
    pb_save_exit(); g_worldActive = false;
    for (auto& kv : g_sections) kv.second.destroy(); g_sections.clear();
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeSaveWorld(JNIEnv*, jobject) { pb_save_world(); }
JNIEXPORT jint JNICALL Java_com_pebble_android_PebbleNative_nativeGetWorldCount(JNIEnv*, jobject) { return pb_get_world_count(); }
JNIEXPORT jstring JNICALL Java_com_pebble_android_PebbleNative_nativeGetWorldInfo(JNIEnv* env, jobject, jint index) {
    char id[64] = {}, name[128] = {}; int32_t mode = 0, seed = 0;
    if (!pb_get_world_info(index, id, 64, name, 128, &mode, &seed)) return env->NewStringUTF("");
    std::string out = std::string(id) + "\t" + std::string(name) + "\t" + std::to_string(mode) + "\t" + std::to_string(seed);
    return env->NewStringUTF(out.c_str());
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeLoadWorld(JNIEnv* env, jobject, jstring id) {
    const char* s = env->GetStringUTFChars(id, nullptr);
    for (auto& kv : g_sections) kv.second.destroy(); g_sections.clear();
    pb_load_world(s); g_worldActive = true; env->ReleaseStringUTFChars(id, s);
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeDeleteWorld(JNIEnv* env, jobject, jstring id) {
    const char* s = env->GetStringUTFChars(id, nullptr); pb_delete_world(s); env->ReleaseStringUTFChars(id, s);
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeSwapSlots(JNIEnv*, jobject, jint a, jint b) { pb_swap_slots(a, b); }
JNIEXPORT jboolean JNICALL Java_com_pebble_android_PebbleNative_nativeGiveItem(JNIEnv* env, jobject, jstring name, jint count) {
    const char* n = env->GetStringUTFChars(name, nullptr); int32_t ok = pb_give_item(n, count); env->ReleaseStringUTFChars(name, n);
    return ok ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT void JNICALL Java_com_pebble_android_PebbleNative_nativeSetGameMode(JNIEnv*, jobject, jint mode) { pb_set_gamemode(mode); }
JNIEXPORT jint JNICALL Java_com_pebble_android_PebbleNative_nativePopScreen(JNIEnv*, jobject) { return pb_pop_screen(); }
JNIEXPORT jstring JNICALL Java_com_pebble_android_PebbleNative_nativeGetSlotLabel(JNIEnv* env, jobject, jint slot) {
    int32_t count = 0; char name[64] = {}; int32_t id = pb_get_slot_info(slot, &count, name, 64);
    if (id <= 0 || count <= 0) return env->NewStringUTF("");
    return env->NewStringUTF(std::to_string(count).c_str());
}

} // extern "C"

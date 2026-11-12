#include "wait_scene.h"

#include <algorithm>
#include <cstddef>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <cstdint>
#include <vector>

#include "log.h"
#include "proto.h"
#include "wait_logo.h"

namespace {

const char* kVertexShader = R"(#version 300 es
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";

// Shared declarations come first so the logo slot in wait_logo.h can use them.
const char* kFragmentHeader = R"(#version 300 es
precision highp float;
precision highp int;
)";

const char* kFragmentShader = R"(
uniform float uTime;
uniform float uPhaseTime;
uniform int uPhase;
uniform float uReveal;
uniform vec2 uSize;
uniform sampler2D uSprite;
uniform vec4 uTangents;     // tan of the left, right, down and up field of view angles
uniform vec4 uOrientation;  // eye orientation quaternion in the scene space
uniform vec3 uEyePosition;
uniform int uText[20];
uniform int uTextLength;
out vec4 color;

// Panels sit on a plane in front of the starting head position, in metres.
const float kPanelDistance = 2.5;
const vec2 kLogoCenter = vec2(0.0, 0.24);
const float kLogoHalfSize = 0.40;
const vec2 kTextCenter = vec2(0.0, -0.24);
const float kTextCell = 0.017;

// 5x7 glyphs, top row first, for the letters C O N E T I G P S A R M D.
const uint kFont[91] = uint[91](
    14u,17u,16u,16u,16u,17u,14u,  14u,17u,17u,17u,17u,17u,14u,  17u,17u,25u,21u,19u,17u,17u,
    31u,16u,16u,30u,16u,16u,31u,  31u,4u,4u,4u,4u,4u,4u,         14u,4u,4u,4u,4u,4u,14u,
    14u,17u,16u,23u,17u,17u,15u,  30u,17u,17u,30u,16u,16u,16u,  15u,16u,16u,14u,1u,1u,30u,
    14u,17u,17u,31u,17u,17u,17u,  30u,17u,17u,30u,20u,18u,17u,  17u,27u,21u,21u,17u,17u,17u,
    28u,18u,17u,17u,17u,18u,28u);

vec3 rotate(vec4 q, vec3 v) {
    vec3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

float hash21(vec2 p) {
    p = fract(p * vec2(123.34, 456.21));
    p += dot(p, p + 45.32);
    return fract(p.x * p.y);
}

float bell(float x, float w) {
    float q = x / w;
    return exp(-q * q);
}

vec4 crystalSprite(vec2 p, vec2 pos, float s, float rot) {
    vec2 d = p - pos;
    float ca = cos(rot);
    float sa = sin(rot);
    vec2 q = vec2(ca * d.x + sa * d.y, -sa * d.x + ca * d.y) / s;
    vec2 uv = vec2(q.x + 0.5, 0.5 - q.y);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) return vec4(0.0);
    return texture(uSprite, uv);
}

float hash13(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

vec3 hash33(vec3 p) {
    p = fract(p * vec3(0.1031, 0.1030, 0.0973));
    p += dot(p, p.yxz + 33.33);
    return fract((p.xxy + p.yxx) * p.zyx);
}

float noise(vec3 p) {
    vec3 i = floor(p);
    vec3 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix(hash13(i), hash13(i + vec3(1, 0, 0)), f.x),
                   mix(hash13(i + vec3(0, 1, 0)), hash13(i + vec3(1, 1, 0)), f.x), f.y),
               mix(mix(hash13(i + vec3(0, 0, 1)), hash13(i + vec3(1, 0, 1)), f.x),
                   mix(hash13(i + vec3(0, 1, 1)), hash13(i + vec3(1, 1, 1)), f.x), f.y), f.z);
}

float fbm(vec3 p) {
    float sum = 0.0;
    float amplitude = 0.5;
    for (int i = 0; i < 4; ++i) {
        sum += amplitude * noise(p);
        p = p * 2.03 + vec3(1.7, 9.2, 4.1);
        amplitude *= 0.5;
    }
    return sum;
}

// One layer of stars on the sky sphere. Each grid cell holds at most one star.
vec3 stars(vec3 dir, float scale, float density, float pixel, float seed) {
    vec3 p = dir * scale;
    vec3 cell = floor(p);
    vec3 h = hash33(cell + seed);
    if (hash13(cell + seed + 7.1) > density) return vec3(0.0);
    vec3 star = normalize(cell + 0.2 + 0.6 * h) * scale;
    float size = pixel * scale * mix(0.9, 2.4, h.x * h.x * h.x);
    float core = 1.0 - smoothstep(0.0, size, length(p - star));
    float twinkle = 0.65 + 0.35 * sin(uTime * (0.8 + 2.5 * h.y) + h.z * 6.2831853);
    vec3 tint = mix(vec3(0.70, 0.82, 1.0), vec3(1.0, 0.82, 0.62), h.z);
    return tint * core * core * twinkle * mix(0.6, 2.2, h.x);
}

vec3 nebula(vec3 dir) {
    vec3 q = dir * 2.2 + vec3(0.0, 0.0, uTime * 0.012);
    float shape = fbm(q + 1.3 * fbm(q * 1.6 + 4.0));
    float band = exp(-pow(dot(dir, normalize(vec3(0.35, 1.0, 0.25))) * 2.6, 2.0));
    float density = smoothstep(0.35, 0.85, shape) * (0.25 + 0.75 * band);
    vec3 violet = vec3(0.20, 0.06, 0.32);
    vec3 teal = vec3(0.03, 0.20, 0.26);
    vec3 ember = vec3(0.85, 0.38, 0.12);
    vec3 tint = mix(violet, teal, smoothstep(0.3, 0.7, noise(q * 0.7 + 11.0)));
    tint = mix(tint, ember, smoothstep(0.72, 0.95, shape) * 0.6);
    return vec3(0.004, 0.005, 0.014) + tint * density * 0.55;
}

// A ringless planet low on the left, half lit from the side, with a thin atmosphere.
vec3 planet(vec3 dir, inout float covered) {
    const vec3 center = normalize(vec3(-0.80, -0.38, -0.55));
    const float radius = 0.30;
    vec3 side = normalize(cross(center, vec3(0.0, 1.0, 0.0)));
    vec3 up = cross(side, center);
    vec2 local = vec2(dot(dir, side), dot(dir, up)) / sin(radius);
    float r = length(local);
    if (dot(dir, center) <= 0.0) return vec3(0.0);
    vec3 light = normalize(vec3(0.3, 0.6, -0.75));
    if (r < 1.0) {
        covered = 1.0;
        vec3 normal = local.x * side + local.y * up - sqrt(1.0 - r * r) * center;
        float diffuse = smoothstep(-0.15, 0.7, dot(normal, light));
        float bands = 0.5 + 0.5 * sin(local.y * 14.0 + 3.0 * noise(normal * 3.0 + uTime * 0.02));
        vec3 surface = mix(vec3(0.10, 0.12, 0.30), vec3(0.32, 0.22, 0.45), bands);
        float rim = pow(1.0 - sqrt(1.0 - r * r), 3.0);
        return surface * (0.03 + diffuse) + vec3(0.25, 0.55, 0.65) * rim * (0.2 + diffuse);
    }
    float lit = max(dot(normalize(local.x * side + local.y * up), light), 0.0);
    return vec3(0.20, 0.50, 0.65) * exp(-(r - 1.0) * 28.0) * (0.15 + 0.85 * lit) * 0.6;
}

// Streaks rushing outwards from straight ahead while the stream takes over.
float warp(vec3 dir, float amount) {
    if (amount <= 0.0) return 0.0;
    float fromForward = acos(clamp(-dir.z, -1.0, 1.0));
    float around = atan(dir.y, dir.x) / 6.2831853 + 0.5;
    float lane = floor(around * 220.0);
    float h = hash13(vec3(lane, 3.7, 1.3));
    float across = abs(fract(around * 220.0) - 0.5);
    float thin = 1.0 - smoothstep(0.08, 0.30, across);
    float along = fract(h * 7.0 + fromForward * 1.2 - uPhaseTime * (1.5 + 2.5 * h));
    float dash = smoothstep(0.0, 0.5, along) * (1.0 - smoothstep(0.55, 0.62, along));
    return thin * dash * step(0.7, h) * smoothstep(0.03, 0.35, fromForward) * amount;
}

float text(vec2 plane) {
    int columns = uTextLength * 6 - 1;
    vec2 g = plane / kTextCell + vec2(float(columns) * 0.5, 3.5);
    if (g.x < 0.0 || g.y < 0.0) return 0.0;
    int col = int(floor(g.x));
    int row = 6 - int(floor(g.y));
    if (col >= columns || row < 0 || col % 6 == 5) return 0.0;
    int letter = uText[col / 6];
    if (letter < 0) return 0.0;
    return float((kFont[letter * 7 + row] >> uint(4 - col % 6)) & 1u);
}

vec4 kitvrLogo(vec2 uv, float time, int phase);

void main() {
    vec2 uv = gl_FragCoord.xy / uSize;
    vec3 viewDir = vec3(mix(uTangents.x, uTangents.y, uv.x), mix(uTangents.z, uTangents.w, uv.y), -1.0);
    vec3 dir = normalize(rotate(uOrientation, normalize(viewDir)));
    float pixel = (uTangents.y - uTangents.x) / uSize.x;
    float reveal = uPhase == 2 ? clamp(uReveal, 0.0, 1.0) : 0.0;

    vec3 sky = nebula(dir);
    float covered = 0.0;
    vec3 world = planet(dir, covered);
    vec3 starLight = stars(dir, 45.0, 0.22, pixel, 0.0) + stars(dir, 120.0, 0.10, pixel, 19.0) * 0.35;
    vec3 col = sky * (1.0 - covered) + world + starLight * (1.0 - covered);

    // Intersect the eye ray with the fixed scene plane so the portal remains world-anchored.
    if (dir.z < -0.01) {
        float portalT = (-kPanelDistance - uEyePosition.z) / dir.z;
        vec2 p = (uEyePosition.xy + dir.xy * portalT) / kPanelDistance;
        float radius = length(p);
        float angle = atan(p.y, p.x);
        float portalRadius = 0.165 + 0.005 * sin(uTime * 0.8);
        float swirl = 0.5 + 0.5 * sin(angle * 3.0 + uTime * 1.2 + radius * 16.0);
        float disc = 1.0 - smoothstep(0.105, 0.165, radius);
        col += vec3(0.10, 0.22, 0.40) * disc * (0.35 + 0.45 * swirl);
        float sweep = 0.55 + 0.45 * (0.5 + 0.5 * cos(angle - uTime * 0.9));
        col += vec3(0.30, 0.95, 0.82) * bell(radius - portalRadius, 0.013) * sweep;
        col += vec3(0.72, 0.30, 0.95) * bell(radius - portalRadius - 0.018, 0.010) * 0.45;

        float phase = fract(uTime / 4.6);
        float portalU = smoothstep(0.0, 0.72, phase);
        vec2 start = vec2(-0.52, -0.42);
        vec2 mid = vec2(-0.34, 0.30);
        vec2 end = vec2(0.0, 0.0);
        vec2 pos = (1.0 - portalU) * (1.0 - portalU) * start +
                   2.0 * (1.0 - portalU) * portalU * mid + portalU * portalU * end;
        float size = mix(0.34, 0.07, portalU);
        float rotation = -0.55 + 0.95 * portalU;
        float fade = 1.0 - smoothstep(0.80, 1.0, portalU);
        for (int i = 3; i > 0; --i) {
            float trailU = clamp(portalU - 0.07 * float(i), 0.0, 1.0);
            vec2 trail = (1.0 - trailU) * (1.0 - trailU) * start +
                         2.0 * (1.0 - trailU) * trailU * mid + trailU * trailU * end;
            vec4 ghost = crystalSprite(p, trail, mix(0.34, 0.07, trailU),
                                       -0.55 + 0.95 * trailU);
            col = mix(col, ghost.rgb, ghost.a * (0.16 / float(i)) * fade);
        }
        col += vec3(0.72, 0.22, 0.98) * bell(length(p - pos), size * 1.1) * 0.22 * fade;
        vec4 crystal = crystalSprite(p, pos, size, rotation);
        col = mix(col, crystal.rgb, crystal.a * fade);
    }

    float rush = smoothstep(0.0, 0.35, reveal);
    col += vec3(0.80, 0.88, 1.0) * warp(dir, rush) * 1.4;
    float fromForward = acos(clamp(-dir.z, -1.0, 1.0));
    col += vec3(1.0, 0.85, 0.70) * exp(-fromForward * 5.0) * rush * (1.0 - reveal) * 1.5;

    // Panels are on a vertical plane, so intersect the eye ray with it for correct stereo depth.
    if (dir.z < -0.01) {
        float t = (-kPanelDistance - uEyePosition.z) / dir.z;
        vec2 plane = uEyePosition.xy + dir.xy * t;
        float panelFade = 1.0 - smoothstep(0.0, 0.3, reveal);

        vec2 logoUv = (plane - kLogoCenter) / kLogoHalfSize;
        if (abs(logoUv.x) <= 1.0 && abs(logoUv.y) <= 1.0) {
            vec4 logo = kitvrLogo(logoUv, uTime, uPhase) * panelFade;
            col = col * (1.0 - logo.a) + logo.rgb;
        }

        float letters = text(plane - kTextCenter);
        col = mix(col, vec3(0.88, 0.92, 1.0), letters * panelFade);

        for (int i = 0; i < 3; ++i) {
            vec2 dotCenter = kTextCenter + vec2((float(i) - 1.0) * 0.045, -0.10);
            float dotShape = 1.0 - smoothstep(0.009, 0.014, length(plane - dotCenter));
            float pulse = 0.30 + 0.70 * (0.5 + 0.5 * sin(uTime * 3.0 - float(i) * 0.8));
            col += vec3(0.95, 0.55, 0.25) * dotShape * pulse * panelFade;
        }
    }

    float alpha = smoothstep(0.0, 1.0, uTime) * (1.0 - smoothstep(0.45, 1.0, reveal));
    color = vec4(col * alpha, alpha);
}
)";

constexpr const char* kLetters = "CONETIGPSARMD";
constexpr int kMaxTextLength = 20;

const char* phaseText(WaitScene::Phase phase) {
    switch (phase) {
        case WaitScene::Phase::Connecting: return "CONNECTING TO PC";
        case WaitScene::Phase::StartingStream: return "STARTING STREAM";
        case WaitScene::Phase::Connected: return "CONNECTED";
    }
    return "";
}

const char kSpriteAlphabet[] =
    "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz+/";

const unsigned char kSpritePalette[16][3] = {
    {  0,   0,   0},
    {178,   0, 252},
    {233,   0, 222},
    {198,   0, 233},
    {201,   0, 249},
    {161,   0, 245},
    {223,   0, 241},
    {171,   0, 172},
    {175,   0, 240},
    { 95,   0,  98},
    {208,   0, 229},
    {244,   0, 225},
    {147,   0, 249},
    {188,   0, 236},
    {128,   0, 130},
    {219,   0, 225}
};

const char kSpriteRuns[] =
    "+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+030073B0749+0+0+0p039074B0E39+0+0+0p039074B0249+0+0+0o0390F5B"
    "0739+0+0+0o039025B0249+0+0+0n0290E7B0749+0+0+0m0290E8B0E39+0+0+0l039078B0249+0+0+0k039079B0739+0"
    "+0+0k03907AB0E39+0+0+0j0390FAB0749+0+0+0i03902BB0E39+0+0+0i0290ECB0249+0+0+0g0390EDB0739+0+0+0g0"
    "3907EB0E39+0+0+0f03907EB0749+0+0+0e03907FB0E39q029+0+0l03902FB0249p03907+0+0j03902EB020B0739o039"
    "0E1B+0+0i0290EIB0E39n039073B+0+0f0390E0B02EB020B0F49l0390E5B+0+0e039070B02FB020B0739l039070B021B"
    "022B+0+0c039070B02FB020B0249j0390E0B023B121B+0+0b039070B02GB020B0749h0490F0B025B021B0E+0+0Z0390F"
    "0BJ20B0E39h0390E0B920B0E09+0+0Y039020BJ20B0F49f0490F0B820B0229+0+0X0290E0BL20B0739f039070B920B02"
    "39+0+0V0390E0BL20B0249d049020B920B0F39+0+0V039070BM20B0749c039070BA20B0F39+0+0V039070BN20B0E39b0"
    "390EC20B0739+0+0V0390F0BN20B0F49a039070BB20B0739+0+0V039020BO20B0739Z0390E0BC20B0739+0+0V0290ES2"
    "0E39X049070BC20B0739+0+0V0290E0BQ20B0749W0390E0BD20B0739+0+0U0390E0BR20B0E39V0490F0BD20B0739+0+0"
    "U039070BR20B0F49U0390E0BE20B0E39+0+0U039070BS20B0739T0490FF20B0E29+0+0V0390F0BU20E39S039070BG20E"
    "29+0+0V0390FU20B0749Q049I20E29+0+0V0290EW20B0E39Q039070BH239+0+0U0390E0BW20F49O0390EI20F39+0+0U0"
    "39070BW20B0739O039070BH20F39+0+0U039070BY20E39M0390EJ20739+0+0U039070BY20749K0490A0BH20B0739+0+0"
    "U0390FZ20B0739K0390E0BI20B0739+0+0U0390FQ23B122F1769G0490FJ20B0739+0+0U0290EI23B121F0A272EJ98039"
    "07020FI20B0739+0+0T0390E922B221F372EZ90049020BJ20B0E39+0+0T039070B021B122F372En90E271F121BC20B07"
    "39+0+0T039070A172EU92EV91E271F121B420F020E29+0+0U0W92E270A1F120B0E89271EN91E271F220B0E29+0+0U0M9"
    "2E370A1F221B420F020799071B021F271EN92E070E29+0+0U0D92E372F121B426F121F0207290E07590E0F0B320B121F"
    "272EO9+0S009+0492E270A2F82JF020A390F0A0E5907124F621F0A172EH9+0S009+049070B020B42TF020F39070B0207"
    "590E0F0BAF621F0A172EB9+0Q029z0590702aF020E2907020F020A0E590712GF521F0A271E49+0Q029z0690F02ZF020E"
    "2907021F1207590E0A02MF520F59+0P039y0690EaF0207290E023F060A0E590712PF020759+0P039y0790E02YF020A39"
    "5F1207590E0A06OF020769+0O049x0890706ZF390A025F060A0E59070F02MF060769+0O049x039070E390702YF0E2907"
    "026F020F07590E0A06LF060779+0N049x039070A49YF060E2907068F060A0E59070F02JF060E79+0N059w03907060739"
    "0EXF0607290E06BF07590E0A06IF060E29070E39+0L069w03907160E390E06VF060739CF060A0E59070F06HF0E291739"
    "+0L079v03907061F0E390706VF0A390AEF07590E0A06GF0E29070F39+0L079v03907062F490706VF0E290706DF060A0E"
    "59070F06EF0E2907060E39+0K089u03907061F060749VF060E290706GF07590E0A06DF390A060A39+0K089u03907062F"
    "0607390EUF0607290E06GF060A0E59070F06AF0A390A1F0E39+0J089u03907063F060E390E06SF0607290EKF07590E0A"
    "069F0A390A0F060739+0J099t03907065F0E390706SF0A390AJF060A0E59070F066F0607290E3F0E39+0I099t0390706"
    "5F0A490A06SF0E290706KF0607590E07065F0607290E2F060739+0H0B9s03907065F060749SF060E290706LF060A0E59"
    "070F063F0607290E062F0A49+0G0B9s03907066F0607390ERF0607290E06NF0607590E07062F0607290E062F060739+0"
    "G0C9r03907067F060E390706PF0607290EPF060A0E59070F060F060E2907063F0A39+0G0C9r03907068F0A490706PF0A"
    "390AQF0607590E07160E2907063F060E39+0F0C9r03907068F060A490A06OF0A390706QF060A0E5907060E2907063F06"
    "0739+0F0D9q03907068F0A0607390EPF060E290706QF0A0F0607590E3907064F060E39+0E0D9q03907060A8F0A060739"
    "0E06MF0A0607290E060A4F0AMF060A0E89074F0A060739+0E0E9p03907060ABF0E3907060AKF0A0607290E4F0A0F061F"
    "1AIF0A0F06077903061A4F0E39+0C0F9p03907060A9F0A0F0A4907060AJF0A0F03390A0F1A060709070A0F160F3AEF1A"
    "060A0E69070F061A0F0A060739+0C0F9p03907060AAF0A0603490A0F0AKF0A3907061A0607290E170A0F160F2ADF0A0F"
    "060E690E07060F1A0F0A49+0B0G9o0390706DA0607390EMA0F0E2907061A0607690E170A160FGA990E0A060F0A060E39"
    "+0B0G9o0390706EA060E390E06KA060E290E061A0607A90E070A26BA060EB90E0A160339+0B0H9n0390706GA0E390706"
    "JA0607290E0F1A0607D90E07030A160F6A0607E9070A060E39+0A0491EA9n0390706FA0F0A490306IA0603392A0607G9"
    "1E070A064A0F0A391E390E590E070339+0A04917A9o0290706GA0607490A06JA390A060A0603J90E07064A0E39133903"
    "0769070E29+0F01B+02006HA164006JA300A062AK00A062A060A40164016+0Q01B400Bw00A06IA065006HA06300A061A"
    "06K00A061A060A401A060A300A160A+0O01B400Bw00A06JA06400A06GA060A30061A060AJ0062A06400A062A40060A16"
    "0A+0M01B500Bv00A06JA060A400A06FA060A303A06I03A060A300A062A060A300A061A26+0K01B500Bv00A06KA060A40"
    "06FA060A300A061A060AG00A061A060A40065A40063A061A+0I01B501Bu00A06LA060A4006GA300A062A060AE00A063A"
    "400A064A060A300A064A16+0H01B501Bu00A06MA06400A06EA06300A063A060AB01A062A06400A067A40065A160A+0E0"
    "2B501Bu00A06OA400A06DA060A30064A062A502A063A060A40067A060A300A066A160A+0C02B502Bt00A06NA060A400A"
    "06CA060A307A262A366A40BA40068A061A+0A03B402Bu006OA060A40DA060A30MA06400A069A060A300A069A060A+090"
    "3B403Bt006PA060A4006DA300A06JA060A4006CA4006BA060A+0703B502Bt006QA06400A06BA06300A06KA40DA060A30"
    "DA160A+050022B503Bs006SA400A06AA060A3006IA06400A06EA300A06DA061A+0302B02500B021Bs006RA060A40BA06"
    "0A30IA060A4006EA060A30GA061A+0100B120B501B020Bs006SA060A40CA30JA40IA300A06GA060A+0020B120B50020B"
    "020B02r006TA065006AA300A06GA400A06GA060A30JA060Ay0020B120B50020B120Br006VA4003068A06300A06EA0603"
    "300306JA300A06IA160Aw0020B120B0240020B120B02q006U31A400A067306033006D3060A401AI306401AJ3061Au002"
    "0B120B0240020B120B02q006V3060A401A630603300AC31A400306J30403300306K30A061As0020B120B0240020B220B"
    "q006W30603401A53040330030AB30603300306L306400AM30A060Ar0320B02500B220B02p006X306500673300306A306"
    "034004M30403300306N304060Ap00B220B02500B320Bp004Y30A400306530A300306A30A40030AN30640Q3061An00B42"
    "50420B02o004Y30403400304430640069306400306O30403300306Q3061Ak0020B320B5062o004Z30603405306033093"
    "06034004Q30440T30603j0020B320B50520B02n004a30603400433040330A3400304Q30403300304T30403h0020B320B"
    "0240020B320B02n004b304400306433003046304400306S3044004U31403f0020B320B0240020B420BU00BH0e3400306"
    "333003045304034004T30403300304V30603e0020B320B0240020B420B02T00BH0d3040340030413043003046340W304"
    "4004V30603e072500B62S01BH0e304034023040330044304400304V30403300304T30403f00B62500B520B02R00BI0f3"
    "04034004030403304304034004Y34004S30403g00B6250720FR00B300BD0g3044003041330030413040340Z304033003"
    "04Q304h00F0B420F0B50620F0BQ01B300BD0i3400304033003041304400304a34004O314i00F0B5F0250125F0B0FP01B"
    "300BD024e30403400306300304030403300304a30403300304M314j00F0B5F0B02400F0B6F02O0021B300BD04344Y304"
    "034004033014034004d34004L304035003d00F025F0B0F400F0B6F0B0FN02B300B02I05354R3045003300304400304c3"
    "0403300304J304035013d00F025F060F400F0B6F020FM0021B30021BQ05344L304400330030D300304f34004H3146014"
    "03d07F020F50067F06M0021B30020B02X05354D30403E004f30403300304F314600423d07F060F50067F060FL00B1230"
    "020B02f05344630D0403C00304h34004E3040350030433d0068F50AFK0021B0230020B02F0030403T05354030403A00D"
    "040Dg3040D3003040D930D03040350030443c00F067F06509F060FJ00B020B02301B02G00624031D130DT0030D3304A0"
    "0403hD134004039D03040D50145Dc00F067F0650BFI0020B020B02300B12G00D041D1344330D03d00324031D13cD040D"
    "300D038D1460145D03c00F067F060F400F068F060FH00B120B30020B020BA00D03400D048D03542D130DW00D032D4403"
    "ZD13300D047D0403500304035D030Dc00F067F060F400F068F060FG0020B120B30020B020BA003040D400403FD03540D"
    "032DW0033D4403TD040D300D035D04035003047D030Dc00F067F060F400F069F06G04230020B020B02800D040D04400D"
    "04ND03445DV00D032D4403MD040D300D044D04035003048D030Dc09F060F50069F060FF00B120B0230020B020B02803D"
    "04400D04UD544DV04D44HD04403D1460149D040Dc0068F060F5006BFE0020B120B0230220B02700D042D040D400403aD"
    "34060D600D04R04D44AD040D300D040D146014AD040Dc006AF5006AF060FD00B220B02300B120B02700D043D040D4004"
    "fD700D06045DR04D444D04400D040D500D04CD040D700BS00F069F0650BF060FC0020B220B0220020B3270045D04400D"
    "04cD04903D444DS04D340D300D04500D04DD040D700B300BN00F069F06501F0A8F0A06C0320F0B30020B32600D047D40"
    "0D04aD040D400D300D048D444DS02DA00D04ED04800B301BM00A068F0A06500A060A9F060AA00F0B2F12300F0B2F0260"
    "047D040D4004aD04400D0440GD444DY014GD801B300BM00A069A060A400A06BA06A00F022F020F300F022F02500D048D"
    "040D300D04YD040D300D041D300D04LD444DP00D14HD801B301BL00A069A060A400A06BA060A90063F060F304F0650BD"
    "04400D04XD04402D0440TD444DI00D041D14ED80020B401BK0BA060A5006BA060A800F063F060F30023F060F300D04AD"
    "040D40XD040D300D043D4004YD441DI02D248D040D80020B02301B02J0BA060A5006CA0680064F060F30063F060F30DD"
    "040D4004WD40043D040D300D04VD143DP02D244D040D900B0230021BJ006CA5006CA060A600F064F06300F064F4004DD"
    "04400D04TD04400D045D4004QD243DG00DF02D240D040D90020B402BH00A06BA0650EA06607F300F062F060F300D04FD"
    "400D04RD040D40045D040D300D04LD242DH02D242DF02D040D90020B0230120B02G00A06CA50EA060A50066F300F062F"
    "064004FD040D4004RD04409D4004HD242DH02D245D142DQ0020B0230020B020BG00A06BA06500A06EA500F063F060F30"
    "3F060F300D04GD040D4004PD040D300D047D040D300D04BD243DG03D146D942DM0021B400B020B02F00A06BA060A400A"
    "06DA0660063F060F30062F0640KD400D04PD40BD40047D242DH02D540D04BDT0021B0230020B020B02E0DA060A400A06"
    "DA060A504F060F30061F060F300D04KD40OD040D300D049D040D300D042D242DH0ADk00B1230020B120BE0DA060A5006"
    "EA06500F062F06300F061F060F30LD040D4004ND4004CD40143D+0G0120B02300B32D0DA060A5006EA060A502F0A0F30"
    "0A060A1F300D04LD04400D0408JD04400D04BD040D301D+0K0120B0230020B120B02C006EA50HA500A060A0F0A300A06"
    "0A060A30PD400D04ID040D300804BD040D+0R0020B1230020B220BB00306CA030A5003FA060A50060A060A300A061A40"
    "04ND0408401D08HD401D087D082D+0S0020B020B023052A00306D30A50G30A03501A060A301A060A300D04OD04084004"
    "08ED080408300804086D080D040D+0V00B020B0F300F0B220B02900306D306500306F304500A160A30060A06400DQ801"
    "400804E81D401D782D+0W0021F02300F0B3F0B0F800304D30603400306F30603500A06300A061A300804Q8010D400D01"
    "D80408300804780401601D+0P00F020F0B0F305F0280F30603400306H3500A06300A16400DS804084001C80108400468"
    "0D040D600D0408+0P00F0B0F020F300F063F020F70F304035006G306035006300A060A300804T804400804B804400801"
    "58040160080D010801+0Q0061F0640064F060F60F304035006G30403500A300A060A30080DU80D400801980108300804"
    "58040D600104280408+0P02F060F306F066004E304035004H304A01A4004V8010840A80D405811600811380108+0P00F"
    "062F300F064F060F400304G350I3040390060A300801W8040840047804083008043804016001046801+0P00F061F0640"
    "065F060F4004G350J30490064001Y8014008047840012811086011780408+0P0061F060F307F06400304E304500304H3"
    "04037013300801Y801084008014804083008011804016011980108+0P00F062F300F067F40F30403400304J370034001"
    "a801084001380108400108216011B801+0P00F061F0640066F060F4004D30403400304I3047003300801b80440080428"
    "014008216021C80108+0P0061F060F300F066F060F300D04C304035004I30403B0e801400801080108300804116011G8"
    "+0P04F300F067F064003040DA3040D5004H31D04A00801d8010840214011600811G801+0P00A060F0A060F30060A5F0A"
    "060F400403AD040D500403ID040D900801e801084004083008016011I80108+0P0061A060A300A067A060A300D04BD03"
    "50KD030D9001g8014008B00811L8+0P00A062A300A068A06400D04AD0350LD04800801g811F011M801+0P00A061A060A"
    "309A060A4004AD04500D04JD040D7001i80108D011N80108+0P02A060A300A068A060A300D049D040D400D04KD046008"
    "01b8511801B011R8+0P00A061A06300A069A06400D048D040D400D04KD040D50V85158F011R80108+0P0061A060A30CA"
    "409D040D400D04MD400801M85158L00801T80108+0P04A300A069A060A40047D040D50042D64BD04400801E86148S008"
    "0401V8+0P00A061A064006AA06400D044D24D06D741D4001786148c011T80108+0P02A060A30DA403D140DP04D040D30"
    "0801085158U0280108A021R80108+0P00306030A03300306830A03060340141Dc00158V0484104083008016011S8+0Q0"
    "0A13064006B30603300D04+08058514801084021600811P80108+0P0030603060330D30A+060014851C8014008010801"
    "186011O80108+0Q00423300306B30403y05851J8014005013811600811N801+0Q0030403064004C30403I008043DQ008"
    "053851P8050105400158110860081105K80108+0Q00403040330E30480040D800D646DA03851X8010840080178117011"
    "K80105+0Q0030413300304E34008110408800804780154087008016508X50140050195216021J501+0R00403044004D3"
    "040330080408040890E80190080108c501054001C51170080108H50105+0Q0031403300304D304400811A00804B80108"
    "30154001c50105400108D511086021G50105+0R00413300304F3400801B0C801400801400501b501400501G5117011G5"
    "01+0R00D140D3004ED040D4004B00804980108300501154008a501054001J50105600811E50105+0R00D040D300D04ED"
    "0440085008500801880140250105300501Y501054008L511056011F5+0R00D0403300D04ED0304A00160019830050125"
    "01400501X501400501N50105601501C501+0S00D040D30BD540D800804085008016801083005012501054001W5010530"
    "0501P5010501600501B50105+0S0040D300D041D545DB008010860017840014501400501U501054001S511700501B5+0"
    "S00D04300D045DJ00811085008014801083005016540W5400501T511056005019501+0T0040DU0080108016001480140"
    "01650105300501S50105300501W50105700501750105+0S01DU00801080108500801280108300501750140S501054001"
    "Z5010560150175+0o03D60380160012801409501054001R5400501a50105700501550105+0e06D440D60012801085008"
    "010801083005019501400501O501400501d50105601501350105+0a02D448D60013801600108010830D540O501054001"
    "f5010570050145+0b0040D282D085D04600138010850080108300501B50105300501N540j50105601501150105+0a008"
    "04C80408400801480160010830F540M501400501j5011560050125+0b00804B8040840080148010850054001F54001J5"
    "01054001m5010570050105+0c00801A801084008015501A00501E50105300501J540p5011560050105+0c011B8400501"
    "55080590I540J5400501q501057005+0W0184001A801400501650105700501G50105300501F501054001v5+0e0015001"
    "980140A570K540H540w50105+0e0014008018801083001850105500501K54001E540+505+0c0080140080178010830B5"
    "50L50105300501B50105300501z50115+0b01840080168010830A501054001M540D540w51145+0d00108400801783005"
    "0185010530N50105300501A540s50145+0k0010840115801300501850140P540950105300501l51145+0q00108400158"
    "0130050175010530R5409540i50145+0x00850014801083001750140P50C010C308540k5L025+0e00140050135010530"
    "9530T5405501400501d5M0550105+0f0054005012501053075010530R50C050C300C250C1540N50C050C95L0950C15+0"
    "h005400501353005016540050CQ50C05404540H51C851C05M0B51C35+0i0054005011501300501450105300C050CQ50C"
    "1540050C05400C050C856C85L0955C450C15300C+0e005402501053001554005UC050C300C010C4005CC452CM03C45HC"
    "050C300C+0l0010501053065300C05UC15400540156C451C050CL0050C050C45NC050C30050C+0l0110530554005WC05"
    "0C800C052C353CM0052C35TC050C30010C+0l005010530450C300C05XC058001253CL03C45YC05300C050C+0m0050130"
    "150C2530ZC050C600C051CL03C35fC300C150C+0m00530150C15300C05ZC010CP04C25lC301C050C+0s0050C050C30ZC"
    "052CK03C25pC050C303C+0s0051C4005VC151CH04C25uC050C30051C050C+0r00C050C300C05TC051CF03C25+C05300C"
    "051C050C+0r00C054005RC052CG00C01+C6C300C053C+0r01C300C05OC151CK00C05+C5C304C050C+0q01C30OC051CB0"
    "0C400C50+C6C306C+0v00C05KC052CA01C010C300C010C600C05+C0C050C306C+0v0NCA05C40052C60+C1C050C306C+0"
    "v005GC051CB01C052C05406C60+C0C300C051C050C+0w0JCA09C300C056C60+C304C+0x0GCA0BC40AC50zC300C050C+0"
    "+000BCB0DC30CC60xC300C+0+0407CA0FC40DC60wC+0+0B02CA0IC30GC60tC+0+0O0JC40HC60sC+0+0L0MC30KC50qC+0"
    "+0K0NC40LC60mC+0+0M0MC40NC60jC+0+0R0JC30QC60fC+0+0V0GC40RC60cC+0+0Z0EC30TC60YC+0+0f0AC40VC60TC+0"
    "+0l07C30XC60QC+0+0q03C40ZC50LC+0+0+010bC60GC+0+0+040cC60BC+0+0+0C0aC605C+0+0+0L0WC+0+0+0f0MC+0+0"
    "+0+0+0+0+0+0+0+0+0+0+0+0+0+0+0+060";

GLuint buildSpriteTexture() {
    constexpr int kSize = 256;
    constexpr int kPixels = kSize * kSize;
    std::vector<unsigned char> pixels(static_cast<std::size_t>(kPixels) * 4, 0);
    auto slotOf = [](char c) {
        for (int i = 0; i < 64; ++i) {
            if (kSpriteAlphabet[i] == c) return i;
        }
        return 0;
    };
    int slot = 0;
    for (std::size_t i = 0; kSpriteRuns[i] && kSpriteRuns[i + 1]; i += 2) {
        int count = slotOf(kSpriteRuns[i]) + 1;
        int index = slotOf(kSpriteRuns[i + 1]);
        if (index < 0 || index > 15) index = 0;
        for (int n = 0; n < count && slot < kPixels; ++n, ++slot) {
            if (index == 0) continue;
            unsigned char* px = &pixels[static_cast<std::size_t>(slot) * 4];
            px[0] = kSpritePalette[index][0];
            px[1] = kSpritePalette[index][1];
            px[2] = kSpritePalette[index][2];
            px[3] = 255;
        }
    }
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kSize, kSize, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, pixels.data());
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    return texture;
}

GLuint compileShader(GLenum type, std::initializer_list<const char*> sources) {
    GLuint shader = glCreateShader(type);
    std::vector<const char*> parts(sources);
    glShaderSource(shader, static_cast<GLsizei>(parts.size()), parts.data(), nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char message[1024]{};
        glGetShaderInfoLog(shader, sizeof(message), nullptr, message);
        LOGE("waiting scene shader compilation failed: %s", message);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

}  // namespace

bool WaitScene::initialize(XrInstance instance, XrSystemId system, XrSession session) {
    startUs_ = kitvr::nowUs();
    uint32_t count = 0;
    if (XR_FAILED(xrEnumerateViewConfigurationViews(instance, system,
            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &count, nullptr)) || count == 0) {
        LOGE("cannot enumerate waiting scene views");
        return false;
    }
    std::vector<XrViewConfigurationView> configs(count, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
    if (XR_FAILED(xrEnumerateViewConfigurationViews(instance, system,
            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, count, &count, configs.data()))) {
        LOGE("cannot read waiting scene view configuration");
        return false;
    }
    uint32_t formatCount = 0;
    if (XR_FAILED(xrEnumerateSwapchainFormats(session, 0, &formatCount, nullptr)) ||
        formatCount == 0) {
        LOGE("cannot enumerate waiting scene swapchain formats");
        return false;
    }
    std::vector<int64_t> formats(formatCount);
    if (XR_FAILED(xrEnumerateSwapchainFormats(session, formatCount, &formatCount, formats.data()))) {
        LOGE("cannot read waiting scene swapchain formats");
        return false;
    }
    int64_t format = 0;
    for (int64_t candidate : {static_cast<int64_t>(GL_SRGB8_ALPHA8),
                              static_cast<int64_t>(GL_RGBA8)}) {
        if (std::find(formats.begin(), formats.end(), candidate) != formats.end()) {
            format = candidate;
            break;
        }
    }
    if (!format) {
        LOGE("no compatible waiting scene swapchain format");
        return false;
    }

    GLuint vertex = compileShader(GL_VERTEX_SHADER, {kVertexShader});
    GLuint fragment = compileShader(GL_FRAGMENT_SHADER,
                                    {kFragmentHeader, kWaitLogoShader, kFragmentShader});
    if (!vertex || !fragment) {
        if (vertex) glDeleteShader(vertex);
        if (fragment) glDeleteShader(fragment);
        return false;
    }
    program_ = glCreateProgram();
    glAttachShader(program_, vertex);
    glAttachShader(program_, fragment);
    glLinkProgram(program_);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    GLint linked = GL_FALSE;
    glGetProgramiv(program_, GL_LINK_STATUS, &linked);
    if (!linked) {
        char message[1024]{};
        glGetProgramInfoLog(program_, sizeof(message), nullptr, message);
        LOGE("waiting scene shader link failed: %s", message);
        destroy();
        return false;
    }
    timeUniform_ = glGetUniformLocation(program_, "uTime");
    phaseUniform_ = glGetUniformLocation(program_, "uPhase");
    phaseTimeUniform_ = glGetUniformLocation(program_, "uPhaseTime");
    revealUniform_ = glGetUniformLocation(program_, "uReveal");
    sizeUniform_ = glGetUniformLocation(program_, "uSize");
    tangentsUniform_ = glGetUniformLocation(program_, "uTangents");
    orientationUniform_ = glGetUniformLocation(program_, "uOrientation");
    eyePositionUniform_ = glGetUniformLocation(program_, "uEyePosition");
    textUniform_ = glGetUniformLocation(program_, "uText");
    textLengthUniform_ = glGetUniformLocation(program_, "uTextLength");
    samplerUniform_ = glGetUniformLocation(program_, "uSprite");
    texture_ = buildSpriteTexture();
    glGenFramebuffers(1, &framebuffer_);
    glGenVertexArrays(1, &vertexArray_);

    eyes_.resize(count);
    views_.assign(count, {XR_TYPE_VIEW});
    projectionViews_.assign(count, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW});
    for (uint32_t i = 0; i < count; ++i) {
        Eye& eye = eyes_[i];
        // The procedural scene does not need the full resolution of the streamed video.
        float scale = std::min(1.0f, 1024.0f / std::max(configs[i].recommendedImageRectWidth,
                                                        configs[i].recommendedImageRectHeight));
        eye.width = std::max(1, static_cast<int32_t>(configs[i].recommendedImageRectWidth * scale));
        eye.height = std::max(1, static_cast<int32_t>(configs[i].recommendedImageRectHeight * scale));
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        info.format = format;
        info.sampleCount = 1;
        info.width = eye.width;
        info.height = eye.height;
        info.faceCount = 1;
        info.arraySize = 1;
        info.mipCount = 1;
        if (XR_FAILED(xrCreateSwapchain(session, &info, &eye.swapchain))) {
            LOGE("cannot create waiting scene swapchain for eye %u", i);
            destroy();
            return false;
        }
        uint32_t imageCount = 0;
        XrResult result = xrEnumerateSwapchainImages(eye.swapchain, 0, &imageCount, nullptr);
        if (XR_FAILED(result) || !imageCount) {
            LOGE("cannot enumerate waiting scene images");
            destroy();
            return false;
        }
        eye.images.assign(imageCount, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
        result = xrEnumerateSwapchainImages(eye.swapchain, imageCount, &imageCount,
                reinterpret_cast<XrSwapchainImageBaseHeader*>(eye.images.data()));
        if (XR_FAILED(result)) {
            LOGE("cannot read waiting scene images");
            destroy();
            return false;
        }
    }
    return true;
}

const XrCompositionLayerBaseHeader* WaitScene::render(XrSession session, XrSpace space, XrTime time,
                                                     Phase phase, float reveal) {
    if (!program_ || eyes_.empty() || renderFailed_) return nullptr;
    const uint64_t now = kitvr::nowUs();
    if (phase != phase_ || phaseStartUs_ == 0) {
        phase_ = phase;
        phaseStartUs_ = now;
    }
    XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};
    locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    locate.displayTime = time;
    locate.space = space;
    XrViewState state{XR_TYPE_VIEW_STATE};
    uint32_t count = 0;
    if (XR_FAILED(xrLocateViews(session, &locate, &state, views_.size(), &count, views_.data())) ||
        count != eyes_.size() ||
        !(state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) ||
        !(state.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT)) return nullptr;

    glUseProgram(program_);
    glBindVertexArray(vertexArray_);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glUniform1i(samplerUniform_, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUniform1f(timeUniform_, static_cast<float>(now - startUs_) / 1000000.0f);
    glUniform1f(phaseTimeUniform_, static_cast<float>(now - phaseStartUs_) / 1000000.0f);
    glUniform1i(phaseUniform_, static_cast<GLint>(phase));
    glUniform1f(revealUniform_, reveal);
    GLint text[kMaxTextLength];
    const char* label = phaseText(phase);
    const GLint textLength = static_cast<GLint>(std::min<size_t>(std::strlen(label), kMaxTextLength));
    for (GLint i = 0; i < textLength; ++i) {
        const char* letter = std::strchr(kLetters, label[i]);
        text[i] = label[i] != ' ' && letter ? static_cast<GLint>(letter - kLetters) : -1;
    }
    glUniform1iv(textUniform_, textLength, text);
    glUniform1i(textLengthUniform_, textLength);
    bool rendered = true;
    for (uint32_t i = 0; i < count; ++i) {
        Eye& eye = eyes_[i];
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        uint32_t index = 0;
        if (XR_FAILED(xrAcquireSwapchainImage(eye.swapchain, &acquire, &index))) {
            LOGE("cannot acquire waiting scene image");
            rendered = false;
            break;
        }
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = XR_INFINITE_DURATION;
        if (XR_FAILED(xrWaitSwapchainImage(eye.swapchain, &wait))) {
            LOGE("cannot wait for waiting scene image");
            rendered = false;
            break;
        }
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                               eye.images[index].image, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            LOGE("waiting scene framebuffer incomplete");
            rendered = false;
        } else {
            glViewport(0, 0, eye.width, eye.height);
            const XrView& view = views_[i];
            glUniform2f(sizeUniform_, static_cast<float>(eye.width), static_cast<float>(eye.height));
            glUniform4f(tangentsUniform_, std::tan(view.fov.angleLeft), std::tan(view.fov.angleRight),
                        std::tan(view.fov.angleDown), std::tan(view.fov.angleUp));
            glUniform4f(orientationUniform_, view.pose.orientation.x, view.pose.orientation.y,
                        view.pose.orientation.z, view.pose.orientation.w);
            glUniform3f(eyePositionUniform_, view.pose.position.x, view.pose.position.y,
                        view.pose.position.z);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            glFlush();
        }
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        if (XR_FAILED(xrReleaseSwapchainImage(eye.swapchain, &release))) {
            LOGE("cannot release waiting scene image");
            rendered = false;
        }
        if (!rendered) break;
        projectionViews_[i].pose = views_[i].pose;
        projectionViews_[i].fov = views_[i].fov;
        projectionViews_[i].subImage.swapchain = eye.swapchain;
        projectionViews_[i].subImage.imageRect = {{0, 0}, {eye.width, eye.height}};
        projectionViews_[i].subImage.imageArrayIndex = 0;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindVertexArray(0);
    if (!rendered) {
        renderFailed_ = true;
        return nullptr;
    }
    // The shader writes premultiplied alpha so the scene can fade out over the video.
    layer_.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    layer_.space = space;
    layer_.viewCount = count;
    layer_.views = projectionViews_.data();
    return reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer_);
}

void WaitScene::destroy() {
    for (Eye& eye : eyes_) {
        if (eye.swapchain != XR_NULL_HANDLE) xrDestroySwapchain(eye.swapchain);
    }
    eyes_.clear();
    if (framebuffer_) glDeleteFramebuffers(1, &framebuffer_);
    if (vertexArray_) glDeleteVertexArrays(1, &vertexArray_);
    if (texture_) glDeleteTextures(1, &texture_);
    if (program_) glDeleteProgram(program_);
    framebuffer_ = vertexArray_ = program_ = 0;
}

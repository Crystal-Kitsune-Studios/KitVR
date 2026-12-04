#include "scene.h"

#include "../log.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>

namespace kitvr::hub {
namespace {

const char* vertexSource = R"(#version 300 es
precision highp float;
uniform vec3 uCenter, uHalf, uEye;
uniform vec4 uOrientation, uTangents;
uniform float uWorldScale;
layout(location=0) in vec3 aVertex;
out vec3 localPos;
vec3 rotate(vec4 q, vec3 v) { vec3 t=2.0*cross(q.xyz,v); return v+q.w*t+cross(q.xyz,t); }
void main() {
 localPos=aVertex;
 vec3 p=rotate(vec4(-uOrientation.xyz,uOrientation.w),
               (uCenter+localPos*uHalf)*vec3(uWorldScale,1.0,uWorldScale)-uEye);
 float l=uTangents.x, r=uTangents.y, d=uTangents.z, u=uTangents.w;
 gl_Position=vec4((2.0*p.x+(r+l)*p.z)/(r-l),
                  (2.0*p.y+(u+d)*p.z)/(u-d),-1.002*p.z-0.02,-p.z);
}
)";

const char* fragmentSource = R"(#version 300 es
precision mediump float;
in vec3 localPos;
uniform vec3 uColor;
uniform highp vec3 uCenter, uHalf;
uniform float uFade, uDay;
uniform int uWindow, uShape;
uniform ivec4 uGlyphA;
uniform ivec3 uGlyphB;
out vec4 color;
void main() {
 vec3 c=uColor;
 if (uWindow == 1) {
   vec2 uv=localPos.xy*0.5+0.5;
   vec3 night=mix(vec3(0.10,0.10,0.20),vec3(0.015,0.025,0.09),uv.y);
   vec3 daylight=mix(vec3(0.77,0.66,0.63),vec3(0.27,0.52,0.70),uv.y);
   c=mix(night,daylight,uDay);
   float farPeak=0.24+0.22*(1.0-abs(fract(uv.x*5.0+0.15)*2.0-1.0));
   float nearPeak=0.15+0.30*(1.0-abs(fract(uv.x*3.1+0.44)*2.0-1.0));
   if (uv.y<farPeak) c=mix(vec3(0.15,0.19,0.27),vec3(0.45,0.54,0.62),uDay);
   if (uv.y<nearPeak) {
     float snow=smoothstep(nearPeak-0.09,nearPeak-0.025,uv.y);
     vec3 rock=mix(vec3(0.08,0.12,0.18),vec3(0.25,0.32,0.38),uDay);
     vec3 snowColor=mix(vec3(0.31,0.38,0.49),vec3(0.86,0.91,0.91),uDay);
     c=mix(rock,snowColor,snow);
   }
   if (uv.y<0.075) {
     float lights=step(0.65,fract(uv.x*93.0))*step(0.32,fract(uv.x*31.0));
     c=mix(vec3(0.10,0.10,0.17),vec3(0.75,0.14,0.40),lights*(1.0-uDay*0.5));
   }
 } else if (uWindow == 2) {
   vec2 uv=localPos.xy*0.5+0.5;
   int column=clamp(int(uv.x*5.0),0,4);
   int row=clamp(int((1.0-uv.y)*7.0),0,6);
   int bits;
   if (row == 0) bits=uGlyphA.x;
   else if (row == 1) bits=uGlyphA.y;
   else if (row == 2) bits=uGlyphA.z;
   else if (row == 3) bits=uGlyphA.w;
   else if (row == 4) bits=uGlyphB.x;
   else if (row == 5) bits=uGlyphB.y;
   else bits=uGlyphB.z;
   if ((bits & (1 << (4-column))) == 0) discard;
 } else if (uWindow == 3) {
   vec3 world=uCenter+localPos*uHalf;
   vec2 tile=fract(world.xz*1.25);
   float seam=step(0.025,min(min(tile.x,1.0-tile.x),min(tile.y,1.0-tile.y)));
   c*=mix(0.62,1.0,seam);
 }
 if (uWindow == 0 || uWindow == 3) {
   float shade;
   if (abs(localPos.y)>0.999) shade=localPos.y>0.0 ? 1.0 : 0.65;
   else if (uShape == 1) shade=0.76+0.24*max(dot(normalize(localPos.xz),normalize(vec2(-0.5,0.8))),0.0);
   else shade=abs(localPos.x)>0.999 ? 0.80 : 0.90;
   c*=shade;
 }
 color=vec4(c*(1.0-uFade),1.0);
}
)";

const char* artVertexSource = R"(#version 300 es
precision highp float;
uniform vec3 uEye;
uniform vec4 uOrientation, uTangents;
uniform float uWorldScale;
layout(location=0) in vec3 aVertex;
layout(location=1) in vec3 aColor;
out vec3 vColor;
vec3 rotate(vec4 q, vec3 v) { vec3 t=2.0*cross(q.xyz,v); return v+q.w*t+cross(q.xyz,t); }
void main() {
 vColor=aColor;
 vec3 p=rotate(vec4(-uOrientation.xyz,uOrientation.w),
               aVertex*vec3(uWorldScale,1.0,uWorldScale)-uEye);
 float l=uTangents.x, r=uTangents.y, d=uTangents.z, u=uTangents.w;
 gl_Position=vec4((2.0*p.x+(r+l)*p.z)/(r-l),
                  (2.0*p.y+(u+d)*p.z)/(u-d),-1.002*p.z-0.02,-p.z);
}
)";

const char* artFragmentSource = R"(#version 300 es
precision mediump float;
in vec3 vColor;
uniform float uFade;
out vec4 color;
void main() { color=vec4(vColor*(1.0-uFade),1.0); }
)";

const int* glyph(char c) {
    static const int letters[26][7] = {
        {14,17,17,31,17,17,17}, {30,17,17,30,17,17,30},
        {14,17,16,16,16,17,14}, {30,17,17,17,17,17,30},
        {31,16,16,30,16,16,31}, {31,16,16,30,16,16,16},
        {14,17,16,23,17,17,15}, {17,17,17,31,17,17,17},
        {14,4,4,4,4,4,14}, {7,2,2,2,18,18,12},
        {17,18,20,24,20,18,17}, {16,16,16,16,16,16,31},
        {17,27,21,21,17,17,17}, {17,25,21,19,17,17,17},
        {14,17,17,17,17,17,14}, {30,17,17,30,16,16,16},
        {14,17,17,17,21,18,13}, {30,17,17,30,20,18,17},
        {15,16,16,14,1,1,30}, {31,4,4,4,4,4,4},
        {17,17,17,17,17,17,14}, {17,17,17,17,17,10,4},
        {17,17,17,21,21,21,10}, {17,17,10,4,10,17,17},
        {17,17,10,4,4,4,4}, {31,1,2,4,8,16,31}
    };
    static const int digits[10][7] = {
        {14,17,19,21,25,17,14}, {4,12,4,4,4,4,14},
        {14,17,1,2,4,8,31}, {30,1,1,14,1,1,30},
        {2,6,10,18,31,2,2}, {31,16,16,30,1,1,30},
        {14,16,16,30,17,17,14}, {31,1,2,4,8,8,8},
        {14,17,17,14,17,17,14}, {14,17,17,15,1,1,14}
    };
    static const int hyphen[7] = {0,0,0,31,0,0,0};
    static const int blank[7] = {};
    if (c >= 'A' && c <= 'Z') return letters[c - 'A'];
    if (c >= '0' && c <= '9') return digits[c - '0'];
    return c == '-' ? hyphen : blank;
}

GLuint compile(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint ok = 0;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char error[1024]{};
        glGetShaderInfoLog(shader, sizeof(error), nullptr, error);
        LOGE("Hub shader failed: %s", error);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

}  // namespace

bool Scene::initialize(XrInstance instance, XrSystemId system, XrSession session, const char* externalPath) {
    std::array<XrViewConfigurationView, 2> configs{{
        {XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}}};
    uint32_t count = 0;
    if (XR_FAILED(xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                     2, &count, configs.data())) || count != 2) {
        LOGE("Hub needs two stereo views");
        return false;
    }
    uint32_t formatCount = 0;
    if (XR_FAILED(xrEnumerateSwapchainFormats(session, 0, &formatCount, nullptr)) || !formatCount)
        return false;
    std::vector<int64_t> formats(formatCount);
    if (XR_FAILED(xrEnumerateSwapchainFormats(session, formatCount, &formatCount, formats.data())))
        return false;
    int64_t format = 0;
    for (int64_t candidate : {static_cast<int64_t>(GL_SRGB8_ALPHA8), static_cast<int64_t>(GL_RGBA8)})
        if (std::find(formats.begin(), formats.end(), candidate) != formats.end()) { format = candidate; break; }
    if (!format) { LOGE("No compatible Hub color format"); return false; }
    GLuint vs = compile(GL_VERTEX_SHADER, vertexSource);
    GLuint fs = compile(GL_FRAGMENT_SHADER, fragmentSource);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return false;
    }
    program_ = glCreateProgram();
    glAttachShader(program_, vs);
    glAttachShader(program_, fs);
    glLinkProgram(program_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        char error[1024]{};
        glGetProgramInfoLog(program_, sizeof(error), nullptr, error);
        LOGE("Hub shader link failed: %s", error);
        destroy();
        return false;
    }
    center_ = glGetUniformLocation(program_, "uCenter");
    size_ = glGetUniformLocation(program_, "uHalf");
    color_ = glGetUniformLocation(program_, "uColor");
    eye_ = glGetUniformLocation(program_, "uEye");
    orientation_ = glGetUniformLocation(program_, "uOrientation");
    tangents_ = glGetUniformLocation(program_, "uTangents");
    scale_ = glGetUniformLocation(program_, "uWorldScale");
    fade_ = glGetUniformLocation(program_, "uFade");
    day_ = glGetUniformLocation(program_, "uDay");
    window_ = glGetUniformLocation(program_, "uWindow");
    glyphA_ = glGetUniformLocation(program_, "uGlyphA");
    glyphB_ = glGetUniformLocation(program_, "uGlyphB");
    shape_ = glGetUniformLocation(program_, "uShape");
    glGenFramebuffers(1, &framebuffer_);
    glGenVertexArrays(1, &vertexArray_);
    constexpr GLfloat vertices[] = {
        -1,-1,-1, 1,-1,-1, 1,1,-1, -1,1,-1,
        -1,-1,1,  1,-1,1,  1,1,1,  -1,1,1
    };
    constexpr GLubyte indices[] = {
        0,2,1,0,3,2,4,5,6,4,6,7,0,1,5,0,5,4,
        3,7,6,3,6,2,0,4,7,0,7,3,1,2,6,1,6,5
    };
    glBindVertexArray(vertexArray_);
    glGenBuffers(1, &vertexBuffer_);
    glBindBuffer(GL_ARRAY_BUFFER, vertexBuffer_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(vertices), vertices, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
    glGenBuffers(1, &indexBuffer_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, indexBuffer_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(indices), indices, GL_STATIC_DRAW);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    if (externalPath) {
        const std::string path = std::string(externalPath) + "/hub/apartment.kvm";
        std::ifstream file(path, std::ios::binary);
        if (file) {
            char magic[4]{};
            uint32_t count = 0;
            file.read(magic, sizeof(magic));
            file.read(reinterpret_cast<char*>(&count), sizeof(count));
            if (file && std::memcmp(magic, "KVM2", 4) == 0 && count > 0 &&
                count <= 200000 && count % 3 == 0) {
                std::vector<float> vertices(static_cast<std::size_t>(count) * 6);
                file.read(reinterpret_cast<char*>(vertices.data()), vertices.size() * sizeof(float));
                const bool valid = file && file.peek() == std::char_traits<char>::eof() &&
                    std::all_of(vertices.begin(), vertices.end(), [](float v) { return std::isfinite(v) && std::abs(v) <= 100.0f; });
                if (valid) {
                    GLuint avs = compile(GL_VERTEX_SHADER, artVertexSource);
                    GLuint afs = compile(GL_FRAGMENT_SHADER, artFragmentSource);
                    if (avs && afs) {
                        artProgram_ = glCreateProgram();
                        glAttachShader(artProgram_, avs);
                        glAttachShader(artProgram_, afs);
                        glLinkProgram(artProgram_);
                        GLint linked = 0;
                        glGetProgramiv(artProgram_, GL_LINK_STATUS, &linked);
                        if (!linked) {
                            char error[1024]{};
                            glGetProgramInfoLog(artProgram_, sizeof(error), nullptr, error);
                            LOGE("Hub art shader link failed: %s", error);
                            glDeleteProgram(artProgram_);
                            artProgram_ = 0;
                        } else {
                            artEye_ = glGetUniformLocation(artProgram_, "uEye");
                            artOrientation_ = glGetUniformLocation(artProgram_, "uOrientation");
                            artTangents_ = glGetUniformLocation(artProgram_, "uTangents");
                            artFade_ = glGetUniformLocation(artProgram_, "uFade");
                            artScale_ = glGetUniformLocation(artProgram_, "uWorldScale");
                            glGenVertexArrays(1, &artArray_);
                            glBindVertexArray(artArray_);
                            glGenBuffers(1, &artBuffer_);
                            glBindBuffer(GL_ARRAY_BUFFER, artBuffer_);
                            glBufferData(GL_ARRAY_BUFFER, vertices.size() * sizeof(float), vertices.data(), GL_STATIC_DRAW);
                            glEnableVertexAttribArray(0);
                            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), nullptr);
                            glEnableVertexAttribArray(1);
                            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float),
                                                  reinterpret_cast<void*>(3 * sizeof(float)));
                            artVertexCount_ = static_cast<GLsizei>(count);
                            glBindVertexArray(0);
                            glBindBuffer(GL_ARRAY_BUFFER, 0);
                            LOGI("Loaded Hub art: %u triangles", count / 3);
                        }
                    }
                    if (avs) glDeleteShader(avs);
                    if (afs) glDeleteShader(afs);
                } else {
                    LOGE("Invalid Hub art vertex data: %s", path.c_str());
                }
            } else {
                LOGE("Invalid Hub art header: %s", path.c_str());
            }
        } else {
            LOGI("No optional Hub art at %s; using primitive placeholders", path.c_str());
        }
    }

    constexpr int segments = 12;
    std::array<GLfloat, (segments * 2 + 2) * 3> cylinderVertices{};
    std::array<GLubyte, segments * 12> cylinderIndices{};
    for (int i = 0; i < segments; ++i) {
        const float angle = 6.28318530718f * i / segments;
        const float x = std::cos(angle), z = std::sin(angle);
        const int base = i * 6;
        cylinderVertices[base] = x; cylinderVertices[base + 1] = 1; cylinderVertices[base + 2] = z;
        cylinderVertices[base + 3] = x; cylinderVertices[base + 4] = -1; cylinderVertices[base + 5] = z;
        const GLubyte top = static_cast<GLubyte>(i * 2), bottom = top + 1;
        const GLubyte next = static_cast<GLubyte>((i + 1) % segments * 2), nextBottom = next + 1;
        const GLubyte upperCenter = segments * 2, lowerCenter = upperCenter + 1;
        const GLubyte triangles[] = {top,bottom,next, next,bottom,nextBottom,
                                    upperCenter,next,top, lowerCenter,bottom,nextBottom};
        std::copy(std::begin(triangles), std::end(triangles), cylinderIndices.begin() + i * 12);
    }
    cylinderVertices[segments * 6 + 1] = 1;
    cylinderVertices[segments * 6 + 4] = -1;
    glGenVertexArrays(1, &cylinderArray_);
    glBindVertexArray(cylinderArray_);
    glGenBuffers(1, &cylinderVertices_);
    glBindBuffer(GL_ARRAY_BUFFER, cylinderVertices_);
    glBufferData(GL_ARRAY_BUFFER, sizeof(cylinderVertices), cylinderVertices.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, nullptr);
    glGenBuffers(1, &cylinderIndices_);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, cylinderIndices_);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(cylinderIndices), cylinderIndices.data(), GL_STATIC_DRAW);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    for (std::size_t i = 0; i < eyes_.size(); ++i) {
        auto& eye = eyes_[i];
        const float scale = std::min(1.0f, 900.0f / std::max(configs[i].recommendedImageRectWidth,
                                                             configs[i].recommendedImageRectHeight));
        eye.width = std::max(1, static_cast<int32_t>(configs[i].recommendedImageRectWidth * scale));
        eye.height = std::max(1, static_cast<int32_t>(configs[i].recommendedImageRectHeight * scale));
        glGenRenderbuffers(1, &eye.depth);
        glBindRenderbuffer(GL_RENDERBUFFER, eye.depth);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT16, eye.width, eye.height);
        XrSwapchainCreateInfo info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        info.format = format;
        info.sampleCount = info.faceCount = info.arraySize = info.mipCount = 1;
        info.width = eye.width;
        info.height = eye.height;
        if (XR_FAILED(xrCreateSwapchain(session, &info, &eye.swapchain))) {
            LOGE("Could not create Hub swapchain");
            destroy();
            return false;
        }
        uint32_t images = 0;
        if (XR_FAILED(xrEnumerateSwapchainImages(eye.swapchain, 0, &images, nullptr)) || !images) {
            destroy();
            return false;
        }
        eye.images.assign(images, {XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR});
        if (XR_FAILED(xrEnumerateSwapchainImages(eye.swapchain, images, &images,
                reinterpret_cast<XrSwapchainImageBaseHeader*>(eye.images.data())))) {
            destroy();
            return false;
        }
    }
    return true;
}

const XrCompositionLayerBaseHeader* Scene::render(XrSession session, XrSpace space, XrTime time,
                                                  const ModeManager& modes, float day, const Ray* pointer,
                                                  bool overlay, bool theater, const Settings* settings, Vec3 offset) {
    if (!program_ || failed_) return nullptr;
    XrViewLocateInfo locate{XR_TYPE_VIEW_LOCATE_INFO};
    locate.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    locate.displayTime = time;
    locate.space = space;
    XrViewState state{XR_TYPE_VIEW_STATE};
    uint32_t count = 0;
    if (XR_FAILED(xrLocateViews(session, &locate, &state, 2, &count, views_.data())) ||
        count != 2 || !(state.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) ||
        !(state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) return nullptr;
    glUseProgram(program_);
    glBindVertexArray(vertexArray_);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUniform1f(fade_, modes.fade());
    glUniform1f(day_, day);
    const float horizontalScale = !overlay && !theater && !settings ? roomScale : 1.0f;
    glUniform1f(scale_, horizontalScale);
    Shape activeShape = Shape::Box;
    auto draw = [&](Box box, Vec3 color, int kind = 0, Shape shape = Shape::Box) {
        if (shape != activeShape) {
            glBindVertexArray(shape == Shape::Cylinder ? cylinderArray_ : vertexArray_);
            activeShape = shape;
        }
        glUniform3f(center_, box.center.x, box.center.y, box.center.z);
        glUniform3f(size_, box.halfSize.x, box.halfSize.y, box.halfSize.z);
        glUniform3f(color_, color.x, color.y, color.z);
        glUniform1i(window_, kind);
        glUniform1i(shape_, shape == Shape::Cylinder ? 1 : 0);
        glDrawElements(GL_TRIANGLES, shape == Shape::Cylinder ? 144 : 36, GL_UNSIGNED_BYTE, nullptr);
    };
    auto text = [&](const char* value, float x, float y, float z, float advance) {
        const float start = x - 0.5f * advance * std::strlen(value);
        for (std::size_t k = 0; value[k] != '\0'; ++k) {
            if (value[k] == ' ') continue;
            const int* rows = glyph(value[k]);
            glUniform4i(glyphA_, rows[0], rows[1], rows[2], rows[3]);
            glUniform3i(glyphB_, rows[4], rows[5], rows[6]);
            draw({{start + advance * (k + 0.5f), y, z},
                  {advance * 0.42f, advance * 0.78f, 0.001f}},
                 {0.9f, 0.9f, 0.85f}, 2);
        }
    };
    for (std::size_t i = 0; i < eyes_.size(); ++i) {
        auto& eye = eyes_[i];
        XrSwapchainImageAcquireInfo acquire{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        uint32_t index = 0;
        if (XR_FAILED(xrAcquireSwapchainImage(eye.swapchain, &acquire, &index))) {
            LOGE("Cannot acquire Hub image"); failed_ = true; break;
        }
        XrSwapchainImageWaitInfo wait{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wait.timeout = XR_INFINITE_DURATION;
        if (XR_FAILED(xrWaitSwapchainImage(eye.swapchain, &wait))) {
            LOGE("Cannot wait for Hub image"); failed_ = true; break;
        }
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, eye.images[index].image, 0);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, eye.depth);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            LOGE("Hub framebuffer incomplete"); failed_ = true;
        } else {
            glViewport(0, 0, eye.width, eye.height);
            if (overlay) glClearColor(0, 0, 0, modes.fade());
            else glClearColor(0.012f * (1.0f - modes.fade()), 0.015f * (1.0f - modes.fade()),
                              0.035f * (1.0f - modes.fade()), 1.0f);
            glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
            const auto& view = views_[i];
            glUniform3f(eye_, view.pose.position.x + offset.x * horizontalScale,
                        view.pose.position.y + offset.y,
                        view.pose.position.z + offset.z * horizontalScale);
            glUniform4f(orientation_, view.pose.orientation.x, view.pose.orientation.y,
                        view.pose.orientation.z, view.pose.orientation.w);
            glUniform4f(tangents_, std::tan(view.fov.angleLeft), std::tan(view.fov.angleRight),
                        std::tan(view.fov.angleDown), std::tan(view.fov.angleUp));
            if (!overlay && settings) {
                draw({{0,-0.05f,-1.62f}, {0.85f,1.10f,0.02f}}, {0.04f,0.07f,0.11f});
                text("SATCHEL V-5", 0, 0.92f, -1.57f, 0.045f);
                char values[Settings::rowCount][32]{};
                std::snprintf(values[0], sizeof(values[0]), "DAY CYCLE %s", settings->dayCycle ? "ON" : "OFF");
                std::snprintf(values[1], sizeof(values[1]), "BOOT DESKTOP %s", settings->bootDesktop ? "ON" : "OFF");
                std::snprintf(values[2], sizeof(values[2]), "MUTE %s", settings->muted ? "ON" : "OFF");
                std::snprintf(values[3], sizeof(values[3]), "VOLUME DOWN %d", settings->volume);
                std::snprintf(values[4], sizeof(values[4]), "VOLUME UP %d", settings->volume);
                std::snprintf(values[5], sizeof(values[5]), "PAIR OR CHANGE PC");
                std::snprintf(values[6], sizeof(values[6]), "BACK TO HUB");
                for (int i = 0; i < Settings::rowCount; ++i) {
                    Box row = Settings::bounds(i);
                    draw(row, i == settings->hovered ? Vec3{0.45f,0.16f,0.35f} : Vec3{0.10f,0.18f,0.22f});
                    text(values[i], 0, row.center.y, row.center.z + row.halfSize.z + 0.004f, 0.035f);
                }
                text("STREAM SETTINGS ON PC", 0, -0.98f, -1.57f, 0.028f);
                if (pointer) {
                    float length = 1.6f;
                    if (settings->hovered >= 0) intersect(*pointer, Settings::bounds(settings->hovered), length);
                    for (float distance = 0.15f; distance < length; distance += 0.15f) {
                        draw({{pointer->origin.x + pointer->direction.x * distance,
                               pointer->origin.y + pointer->direction.y * distance,
                               pointer->origin.z + pointer->direction.z * distance},
                              {0.004f,0.004f,0.004f}}, {0.9f,0.35f,0.7f});
                    }
                }
            } else if (!overlay && theater) {
                draw({{0,-1.55f,-1}, {4,0.05f,5}}, {0.07f,0.06f,0.10f});
                draw({{0,0,-3.15f}, {3.8f,2,0.08f}}, {0.035f,0.035f,0.06f});
                draw({{-3.8f,0,-1}, {0.08f,2,4}}, {0.08f,0.06f,0.12f});
                draw({{3.8f,0,-1}, {0.08f,2,4}}, {0.08f,0.06f,0.12f});
                draw({{0,-1.28f,1.15f}, {1.5f,0.22f,0.45f}}, {0.32f,0.10f,0.23f});
                draw({{0,-0.98f,1.50f}, {1.5f,0.35f,0.09f}}, {0.42f,0.13f,0.29f});
                draw({{0,1.55f,-3.02f}, {1.8f,0.035f,0.04f}}, {0.12f,0.55f,0.63f});
            } else if (!overlay) {
            // Apartment shell and the mountain-facing window wall.
            draw({{0,-1.55f,0}, {3.8f,0.05f,4.0f}}, {0.12f,0.24f,0.28f}, 3);
            draw({{0,0.2f,-4}, {3.8f,1.8f,0.08f}}, {0.13f,0.18f,0.22f});
            for (float x : {-1.35f, 0.30f}) {
                draw({{x,0.63f,-3.88f}, {0.56f,0.53f,0.03f}}, {0,0,0}, 1);
                draw({{x,1.18f,-3.82f}, {0.60f,0.035f,0.04f}}, {0.25f,0.75f,0.85f});
                draw({{x,0.08f,-3.82f}, {0.60f,0.035f,0.04f}}, {0.15f,0.25f,0.28f});
                draw({{x - 0.58f,0.63f,-3.82f}, {0.035f,0.55f,0.04f}}, {0.15f,0.25f,0.28f});
                draw({{x + 0.58f,0.63f,-3.82f}, {0.035f,0.55f,0.04f}}, {0.15f,0.25f,0.28f});
            }
            draw({{-0.70f,1.52f,-3.78f}, {0.49f,0.15f,0.025f}}, {0.08f,0.13f,0.16f});
            text("HUB WIP", -0.70f, 1.52f, -3.74f, 0.09f);
            draw({{-3.8f,0.2f,0}, {0.08f,1.8f,4}}, {0.10f,0.20f,0.23f});
            draw({{3.8f,0.2f,0}, {0.08f,1.8f,4}}, {0.10f,0.20f,0.23f});
            draw({{0,0.2f,4}, {3.8f,1.8f,0.08f}}, {0.13f,0.18f,0.22f});
            draw({{0,1.95f,0}, {3.8f,0.05f,4}}, {0.10f,0.12f,0.15f});

            // Raised rear work area and the enclosed utility/scanner nook on the left.
            draw({{2.05f,-1.275f,-3.025f}, {1.75f,0.225f,0.975f}}, {0.26f,0.32f,0.32f}, 3);
            draw({{1.29f,-1.425f,-1.525f}, {0.63f,0.075f,0.175f}}, {0.37f,0.39f,0.37f}, 3);
            draw({{1.29f,-1.35f,-1.875f}, {0.63f,0.15f,0.175f}}, {0.37f,0.39f,0.37f}, 3);
            draw({{1.29f,-1.275f,-2.055f}, {0.63f,0.225f,0.015f}}, {0.61f,0.55f,0.36f});
            draw({{-2.27f,-0.27f,0.58f}, {0.06f,1.22f,0.07f}}, {0.30f,0.49f,0.46f});
            draw({{-2.27f,0.96f,1.15f}, {0.06f,0.07f,0.55f}}, {0.80f,0.48f,0.19f});
            draw({{-2.27f,-0.27f,1.72f}, {0.06f,1.22f,0.07f}}, {0.16f,0.38f,0.38f});
            draw({{-3.0f,-1.44f,0.45f}, {0.61f,0.06f,0.49f}}, {0.17f,0.65f,0.67f}, 0, Shape::Cylinder);
            draw({{-3.0f,0.95f,0.45f}, {0.61f,0.07f,0.49f}}, {0.15f,0.42f,0.46f}, 0, Shape::Cylinder);
            // Equipment cabinets and ductwork define the raised lab.
            draw({{1.90f,1.52f,-3.55f}, {0.78f,0.26f,0.25f}}, {0.47f,0.54f,0.52f});
            draw({{1.90f,1.48f,-3.27f}, {0.66f,0.15f,0.02f}}, {0.17f,0.23f,0.25f});
            draw({{1.90f,1.61f,-3.24f}, {0.48f,0.018f,0.01f}}, {0.27f,0.72f,0.71f});
            draw({{2.98f,1.52f,-3.55f}, {0.25f,0.26f,0.25f}}, {0.47f,0.54f,0.52f});
            draw({{1.70f,1.82f,-3.55f}, {1.70f,0.045f,0.06f}}, {0.38f,0.28f,0.31f});
            if (!artVertexCount_) {
                draw({{0.65f,-0.65f,-3.10f}, {0.30f,0.40f,0.30f}}, {0.28f,0.35f,0.34f}, 0, Shape::Cylinder);
                draw({{0.65f,-0.23f,-3.10f}, {0.30f,0.025f,0.30f}}, {0.20f,0.77f,0.75f}, 0, Shape::Cylinder);
            }
            // Lounge, central table and workstation.
            if (!artVertexCount_) {
            draw({{-2.15f,-1.20f,-0.8f}, {0.95f,0.22f,0.40f}}, {0.38f,0.12f,0.31f});
            draw({{-2.15f,-0.92f,-0.46f}, {0.95f,0.35f,0.08f}}, {0.55f,0.17f,0.39f});
            draw({{-2.62f,-0.96f,-0.47f}, {0.39f,0.24f,0.09f}}, {0.66f,0.22f,0.44f});
            draw({{-1.68f,-0.96f,-0.47f}, {0.39f,0.24f,0.09f}}, {0.66f,0.22f,0.44f});
            draw({{-3.03f,-1.02f,-0.8f}, {0.08f,0.32f,0.42f}}, {0.44f,0.13f,0.32f});
            draw({{-1.27f,-1.02f,-0.8f}, {0.08f,0.32f,0.42f}}, {0.44f,0.13f,0.32f});
            }
            draw({{-2.15f,-1.42f,-1.85f}, {1.1f,0.02f,0.65f}}, {0.20f,0.13f,0.26f});
            draw({{-2.2f,-1.27f,-2.68f}, {0.90f,0.17f,0.26f}}, {0.25f,0.20f,0.17f});
            draw({{-2.2f,-1.05f,-2.68f}, {1.00f,0.05f,0.32f}}, {0.43f,0.30f,0.20f});
            draw({{-2.2f,-0.82f,-2.68f}, {0.11f,0.18f,0.08f}}, {0.18f,0.20f,0.22f});
            if (!artVertexCount_) {
            draw({{1.8f,-0.60f,-2.95f}, {1.1f,0.09f,0.55f}}, {0.30f,0.25f,0.19f});
            draw({{1.8f,-0.85f,-2.95f}, {0.85f,0.25f,0.42f}}, {0.18f,0.20f,0.22f});
            draw({{1.8f,-0.40f,-3.06f}, {0.07f,0.16f,0.06f}}, {0.20f,0.25f,0.27f});
            draw({{1.8f,-0.49f,-2.68f}, {0.42f,0.018f,0.12f}}, {0.15f,0.19f,0.22f});
            draw({{1.8f,-0.468f,-2.68f}, {0.35f,0.005f,0.06f}}, {0.34f,0.65f,0.65f});
            draw({{2.63f,-0.37f,-2.85f}, {0.16f,0.21f,0.26f}}, {0.14f,0.16f,0.19f});
            draw({{2.63f,-0.37f,-2.58f}, {0.10f,0.09f,0.012f}}, {0.18f,0.66f,0.69f});
            draw({{0,-1.12f,-1.2f}, {0.45f,0.07f,0.35f}}, {0.29f,0.25f,0.19f}, 0, Shape::Cylinder);
            draw({{0,-1.35f,-1.2f}, {0.08f,0.22f,0.08f}}, {0.16f,0.20f,0.20f}, 0, Shape::Cylinder);
            draw({{-0.30f,-1.02f,-1.20f}, {0.05f,0.08f,0.05f}}, {0.82f,0.78f,0.68f}, 0, Shape::Cylinder);
            }
            // Low bed, mattress, pillow and folded blanket.
            draw({{2.0f,-1.38f,2.25f}, {1.06f,0.12f,0.73f}}, {0.30f,0.20f,0.26f});
            draw({{2.0f,-1.18f,2.25f}, {0.96f,0.10f,0.65f}}, {0.76f,0.79f,0.72f});
            draw({{2.0f,-1.06f,2.03f}, {0.92f,0.025f,0.40f}}, {0.20f,0.46f,0.46f});
            draw({{2.0f,-1.03f,2.34f}, {0.92f,0.015f,0.035f}}, {0.36f,0.60f,0.57f});
            draw({{2.0f,-1.04f,2.70f}, {0.42f,0.05f,0.16f}}, {0.86f,0.84f,0.75f});
            draw({{0.95f,-1.12f,2.25f}, {0.06f,0.19f,0.74f}}, {0.66f,0.24f,0.42f});
            draw({{3.05f,-1.12f,2.25f}, {0.06f,0.19f,0.74f}}, {0.66f,0.24f,0.42f});
            draw({{2.0f,-0.99f,3.00f}, {1.10f,0.34f,0.07f}}, {0.60f,0.20f,0.37f});
            draw({{2.0f,-1.17f,1.50f}, {1.10f,0.14f,0.06f}}, {0.60f,0.20f,0.37f});
            draw({{0,1.76f,-1.3f}, {0.035f,0.16f,0.035f}}, {0.24f,0.25f,0.25f}, 0, Shape::Cylinder);
            draw({{0,1.57f,-1.3f}, {0.24f,0.05f,0.24f}}, {0.67f,0.56f,0.34f}, 0, Shape::Cylinder);
            draw({{0,1.51f,-1.3f}, {0.20f,0.012f,0.20f}}, {0.96f,0.81f,0.46f}, 0, Shape::Cylinder);
            draw({{-3.70f,1.4f,-1.6f}, {0.035f,0.025f,1.25f}}, {0.85f,0.68f,0.30f});
            draw({{3.70f,1.4f,-1.6f}, {0.035f,0.025f,1.25f}}, {0.85f,0.68f,0.30f});
            draw({{-3.52f,1.70f,0}, {0.05f,0.05f,3.55f}}, {0.26f,0.30f,0.30f});
            draw({{3.52f,1.70f,0}, {0.05f,0.05f,3.55f}}, {0.26f,0.30f,0.30f});
            // Shelves, storage, and a small potted plant provide apartment-scale landmarks.
            draw({{-3.65f,0.45f,-1.5f}, {0.10f,0.035f,0.75f}}, {0.42f,0.29f,0.20f});
            draw({{-3.65f,-0.05f,-1.5f}, {0.10f,0.035f,0.75f}}, {0.42f,0.29f,0.20f});
            draw({{-3.62f,0.66f,-1.9f}, {0.10f,0.18f,0.08f}}, {0.67f,0.38f,0.23f});
            draw({{-3.62f,0.64f,-1.7f}, {0.10f,0.16f,0.06f}}, {0.24f,0.59f,0.57f});
            draw({{-3.62f,0.62f,-1.54f}, {0.10f,0.14f,0.06f}}, {0.70f,0.58f,0.33f});
            draw({{-3.15f,-1.34f,1.5f}, {0.16f,0.16f,0.16f}}, {0.63f,0.40f,0.25f}, 0, Shape::Cylinder);
            draw({{-3.15f,-1.06f,1.5f}, {0.09f,0.18f,0.09f}}, {0.18f,0.48f,0.35f});
            draw({{-3.26f,-0.98f,1.5f}, {0.09f,0.10f,0.08f}}, {0.23f,0.60f,0.39f});
            draw({{-3.04f,-0.99f,1.5f}, {0.09f,0.09f,0.08f}}, {0.24f,0.56f,0.36f});
            // Stools and layered wall panels break up the room silhouette.
            if (!artVertexCount_) {
            draw({{2.1f,-0.93f,-2.45f}, {0.29f,0.06f,0.29f}}, {0.15f,0.18f,0.20f}, 0, Shape::Cylinder);
            draw({{2.1f,-0.72f,-2.45f}, {0.06f,0.20f,0.06f}}, {0.27f,0.28f,0.26f}, 0, Shape::Cylinder);
            draw({{2.1f,-0.48f,-2.45f}, {0.31f,0.07f,0.31f}}, {0.60f,0.21f,0.38f}, 0, Shape::Cylinder);
            }
            draw({{-3.70f,-0.55f,1.15f}, {0.025f,0.48f,0.55f}}, {0.14f,0.30f,0.32f});
            draw({{-3.66f,-0.55f,1.15f}, {0.018f,0.41f,0.47f}}, {0.08f,0.15f,0.19f});
            draw({{-3.63f,-0.35f,1.15f}, {0.012f,0.018f,0.34f}}, {0.26f,0.75f,0.72f});
            draw({{3.70f,0.45f,2.0f}, {0.025f,0.36f,0.64f}}, {0.22f,0.28f,0.30f});
            draw({{3.66f,0.45f,2.0f}, {0.018f,0.30f,0.58f}}, {0.13f,0.20f,0.24f});
            draw({{3.63f,0.64f,2.0f}, {0.012f,0.018f,0.40f}}, {0.82f,0.55f,0.28f});
            if (artVertexCount_) {
                glUseProgram(artProgram_);
                glUniform3f(artEye_, view.pose.position.x + offset.x * horizontalScale,
                            view.pose.position.y + offset.y,
                            view.pose.position.z + offset.z * horizontalScale);
                glUniform4f(artOrientation_, view.pose.orientation.x, view.pose.orientation.y,
                            view.pose.orientation.z, view.pose.orientation.w);
                glUniform4f(artTangents_, std::tan(view.fov.angleLeft), std::tan(view.fov.angleRight),
                            std::tan(view.fov.angleDown), std::tan(view.fov.angleUp));
                glUniform1f(artFade_, modes.fade());
                glUniform1f(artScale_, horizontalScale);
                glBindVertexArray(artArray_);
                glDrawArrays(GL_TRIANGLES, 0, artVertexCount_);
                glUseProgram(program_);
                glBindVertexArray(activeShape == Shape::Cylinder ? cylinderArray_ : vertexArray_);
            }
            auto& registry = Registry::instance();
            for (std::size_t j = 0; j < registry.count(); ++j) {
                auto& item = registry.at(j);
                const bool hover = modes.hovered() == &item;
                const Box box = item.bounds();
                if (artVertexCount_ && (std::strcmp(item.modeId(), "desktop") == 0 ||
                                        std::strcmp(item.modeId(), "exit") == 0)) {
                    if (hover)
                        draw({{box.center.x, box.center.y + box.halfSize.y,
                               box.center.z + (std::strcmp(item.modeId(), "exit") == 0 ? -0.14f : 0.14f)},
                              {box.halfSize.x, 0.015f, 0.01f}}, {0.95f, 0.25f, 0.65f});
                } else if (!item.partCount()) {
                    draw(box, hover ? Vec3{0.95f,0.25f,0.65f} : Vec3{0.12f,0.45f,0.55f});
                } else {
                    for (std::size_t k = 0; k < item.partCount(); ++k) {
                        auto part = item.part(k);
                        part.relative.center.x += box.center.x;
                        part.relative.center.y += box.center.y;
                        part.relative.center.z += box.center.z;
                        if (hover) {
                            part.color.x = std::min(1.0f, part.color.x + 0.18f);
                            part.color.y = std::min(1.0f, part.color.y + 0.10f);
                            part.color.z = std::min(1.0f, part.color.z + 0.12f);
                        }
                        draw(part.relative, part.color, 0, part.shape);
                    }
                }
                const float labelZ = std::strcmp(item.modeId(), "exit") == 0
                    ? box.center.z - box.halfSize.z - 0.02f
                    : box.center.z + box.halfSize.z + 0.02f;
                text(item.label(), box.center.x, box.center.y + box.halfSize.y + 0.09f,
                     labelZ, 0.045f);
            }
            if (pointer) {
                float length = 3.5f;
                if (modes.hovered()) intersect(*pointer, modes.hovered()->bounds(), length);
                for (float distance = 0.2f; distance < length; distance += 0.15f) {
                    draw({{pointer->origin.x + pointer->direction.x * distance,
                           pointer->origin.y + pointer->direction.y * distance,
                           pointer->origin.z + pointer->direction.z * distance},
                          {0.0025f, 0.0025f, 0.0025f}}, {0.9f, 0.35f, 0.7f});
                }
            }
            }
            glFlush();
        }
        XrSwapchainImageReleaseInfo release{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        if (XR_FAILED(xrReleaseSwapchainImage(eye.swapchain, &release))) {
            LOGE("Cannot release Hub image"); failed_ = true;
        }
        if (failed_) break;
        projections_[i].pose = views_[i].pose;
        projections_[i].fov = views_[i].fov;
        projections_[i].subImage.swapchain = eye.swapchain;
        projections_[i].subImage.imageRect = {{0, 0}, {eye.width, eye.height}};
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindVertexArray(0);
    glDisable(GL_DEPTH_TEST);
    if (failed_) return nullptr;
    layer_.space = space;
    layer_.layerFlags = overlay ? XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT : 0;
    layer_.viewCount = 2;
    layer_.views = projections_.data();
    return reinterpret_cast<const XrCompositionLayerBaseHeader*>(&layer_);
}

void Scene::destroy() {
    for (auto& eye : eyes_) {
        if (eye.swapchain != XR_NULL_HANDLE) xrDestroySwapchain(eye.swapchain);
        eye.swapchain = XR_NULL_HANDLE;
        if (eye.depth) glDeleteRenderbuffers(1, &eye.depth);
        eye.depth = 0;
    }
    if (framebuffer_) glDeleteFramebuffers(1, &framebuffer_);
    if (vertexBuffer_) glDeleteBuffers(1, &vertexBuffer_);
    if (indexBuffer_) glDeleteBuffers(1, &indexBuffer_);
    if (cylinderVertices_) glDeleteBuffers(1, &cylinderVertices_);
    if (cylinderIndices_) glDeleteBuffers(1, &cylinderIndices_);
    if (artBuffer_) glDeleteBuffers(1, &artBuffer_);
    if (vertexArray_) glDeleteVertexArrays(1, &vertexArray_);
    if (cylinderArray_) glDeleteVertexArrays(1, &cylinderArray_);
    if (artArray_) glDeleteVertexArrays(1, &artArray_);
    if (artProgram_) glDeleteProgram(artProgram_);
    if (program_) glDeleteProgram(program_);
    framebuffer_ = vertexArray_ = vertexBuffer_ = indexBuffer_ = program_ = 0;
    cylinderArray_ = cylinderVertices_ = cylinderIndices_ = 0;
    artProgram_ = artArray_ = artBuffer_ = 0;
    artVertexCount_ = 0;
}

}  // namespace kitvr::hub

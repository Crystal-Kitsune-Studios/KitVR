#pragma once

#include "hub.h"
#include "settings.h"
#include <jni.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <array>
#include <vector>

namespace kitvr::hub {

class Scene {
public:
    bool initialize(XrInstance instance, XrSystemId system, XrSession session, const char* externalPath);
    const XrCompositionLayerBaseHeader* render(XrSession session, XrSpace space, XrTime time,
                                               const ModeManager& modes, float day, const Ray* pointer,
                                               bool overlay = false, bool theater = false,
                                               const Settings* settings = nullptr, Vec3 offset = {});
    void destroy();
    bool failed() const { return failed_; }
private:
    struct Eye {
        XrSwapchain swapchain = XR_NULL_HANDLE;
        int32_t width = 0, height = 0;
        GLuint depth = 0;
        std::vector<XrSwapchainImageOpenGLESKHR> images;
    };
    std::array<Eye, 2> eyes_{};
    std::array<XrView, 2> views_{{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}}};
    std::array<XrCompositionLayerProjectionView, 2> projections_{{
        {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}, {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}}};
    XrCompositionLayerProjection layer_{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    GLuint program_ = 0, framebuffer_ = 0, vertexArray_ = 0, vertexBuffer_ = 0, indexBuffer_ = 0;
    GLuint cylinderArray_ = 0, cylinderVertices_ = 0, cylinderIndices_ = 0;
    GLuint artProgram_ = 0, artArray_ = 0, artBuffer_ = 0;
    GLsizei artVertexCount_ = 0;
    GLint artEye_ = -1, artOrientation_ = -1, artTangents_ = -1, artFade_ = -1, artScale_ = -1;
    GLint center_ = -1, size_ = -1, color_ = -1, eye_ = -1, orientation_ = -1;
    GLint tangents_ = -1, fade_ = -1, day_ = -1, window_ = -1;
    GLint scale_ = -1;
    GLint glyphA_ = -1, glyphB_ = -1, shape_ = -1;
    bool failed_ = false;
};

}  // namespace kitvr::hub

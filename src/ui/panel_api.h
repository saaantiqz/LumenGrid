// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// X-Plane 12.4.4's native 2D drawing ("Panel Graphics", XPLM 4.4), looked up at run time: the plugin is built with
// SDK 4.3 and still loads in older X-Plane versions, where these pointers stay null and OpenGL is used instead.
// The declarations repeat the ones in XPLMPanelGraphics.h / XPLMDisplay.h of the official SDK 4.4.0-r2.
#include <XPLMDisplay.h>

#include <cstdint>

namespace ui {

struct PanelDrawCall {  // XPLMDrawCall_t
    void* tex_ref;
    float scissors[4];
    int idx_offset;
    int element_count;
    int vtx_offset;
};
struct PanelMesh {  // XPLMMesh_t
    int vertex_count;
    const float* vertices;  // 5 floats each: x, y, u, v, RGBA8
    int index_count;
    const uint16_t* indices;
};
struct PanelApi {
    void (*TransformPush)() = nullptr;
    void (*TransformPop)() = nullptr;
    void (*TransformTranslate)(float dx, float dy) = nullptr;
    void (*TransformScale)(float sx, float sy) = nullptr;
    void* (*CreateTexture)(const unsigned char* rgba, int w, int h) = nullptr;
    void (*DestroyTexture)(void* tex) = nullptr;
    void (*DrawCalls)(const PanelMesh* mesh, int count, const PanelDrawCall* calls) = nullptr;
    bool ok = false;
};

// XPLMCreateWindow_t as SDK 4.4 lays it out: SDK 4.3's struct plus how the window is drawn.
struct CreateWindow440 {
    XPLMCreateWindow_t base;
    int content_type;
    void* browser_load_finished;
    void* browser_load_error;
};
constexpr int kContentPanelGraphics = 1;  // xplm_WindowContentTypePanelGraphics

}  // namespace ui

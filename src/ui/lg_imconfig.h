// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Dear ImGui build options for LumenGrid (IMGUI_USER_CONFIG), so its own files stay unchanged.
#define IMGUI_DISABLE_OBSOLETE_FUNCTIONS
#define IMGUI_DISABLE_DEMO_WINDOWS
#define IMGUI_DISABLE_DEBUG_TOOLS
#define IMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS
#define IMGUI_DISABLE_WIN32_FUNCTIONS  // no clipboard or IME calls of its own: X-Plane owns the window

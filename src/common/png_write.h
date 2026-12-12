// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Minimal PNG writer (8-bit RGBA, stored deflate blocks). Original code, no dependencies.
#include <cstdint>
#include <string>
#include <vector>

namespace lg {
uint32_t crc32(const uint8_t* p, size_t n, uint32_t crc = 0);
// Encodes to memory; returns the full PNG file bytes.
std::vector<uint8_t> encode_png_rgba(int w, int h, const uint8_t* rgba);
bool write_png_rgba(const std::string& path, int w, int h, const uint8_t* rgba);
}  // namespace lg

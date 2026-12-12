// SPDX-License-Identifier: GPL-3.0-or-later
// LumenGrid - built and optimized by Claude (Anthropic), tested by saantiqz.
#pragma once
// Minimal reader for single-file 7-Zip archives compressed with plain LZMA, which is how X-Plane ships
// its Global Scenery DSFs. Written from the public 7z format notes and LZMA specification.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lg::scen {

// Raw LZMA stream: props = lc/lp/pb byte, dict size (5 bytes total). Decodes until `out_size` bytes
// (or `limit` bytes, if smaller and non-zero) have been produced.
bool lzma_decode(const uint8_t* props, const uint8_t* in, size_t in_size, size_t out_size, std::vector<uint8_t>& out, std::string& err,
                 size_t limit = 0);

bool is_7z(const uint8_t* data, size_t size);
// Unpacks the first (only) file of a 7z archive. `limit` > 0 stops after that many bytes (header peeks).
bool un7z(const uint8_t* data, size_t size, std::vector<uint8_t>& out, std::string& err, size_t limit = 0);

}  // namespace lg::scen

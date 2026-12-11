// write_atomic.hpp - atomic file writes.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>
#include <string>

namespace hb::common::platform
{

// Writes `content` to `path` atomically: readers see the old or the full new content, never a
// partial write. Writes a temp file in the same directory, then renames it over `path`. Creates
// missing parent directories. Returns false, leaving `path` untouched, if the write failed.
bool write_atomic(const std::filesystem::path &path, const std::string &content);

} // namespace hb::common::platform

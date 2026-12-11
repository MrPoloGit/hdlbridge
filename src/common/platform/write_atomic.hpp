// write_atomic.hpp - atomic file writes.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <filesystem>
#include <string>

namespace hb::common::platform
{

// Writes `content` to `path`: readers only ever see the old content or
// the complete new content, never a partial write, even if the process
// is interrupted midway (writes to a temporary file in the same
// directory, then renames it over `path`). Creates `path`'s parent
// directories if missing. Returns false, leaving `path` untouched, if
// the write failed.
bool write_atomic(const std::filesystem::path &path, const std::string &content);

} // namespace hb::common::platform

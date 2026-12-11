// write_atomic.cpp - atomic file writes.
// SPDX-License-Identifier: Apache-2.0
#include "common/platform/write_atomic.hpp"

#include <format>
#include <fstream>
#include <random>

namespace hb::common::platform
{

bool write_atomic(const std::filesystem::path &path, const std::string &content)
{
    std::error_code ec;
    std::filesystem::path dir = path.parent_path();
    if (!dir.empty()) {
        std::filesystem::create_directories(dir, ec);
    }

    std::random_device rd;
    std::filesystem::path tmp = path;
    tmp += std::format(".tmp{}", rd());

    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            return false;
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!out) {
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }

    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

} // namespace hb::common::platform

// test_write_atomic.cpp - behavior: atomic file writes.
// SPDX-License-Identifier: Apache-2.0
#include "common/platform/write_atomic.hpp"
#include "testing.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>

using hb::common::platform::write_atomic;

namespace
{

// Closed on return: Windows won't remove a file that is still open.
std::string contents(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

} // namespace

HB_TEST(write_atomic_creates_file_with_content)
{
    std::filesystem::path path =
        std::filesystem::temp_directory_path() / "hdlbridge_test_atomic.txt";
    HB_EXPECT(write_atomic(path, "hello\n"));
    HB_EXPECT(contents(path) == "hello\n");
    std::filesystem::remove(path);
}

HB_TEST(write_atomic_overwrites_existing_content)
{
    std::filesystem::path path =
        std::filesystem::temp_directory_path() / "hdlbridge_test_atomic2.txt";
    HB_EXPECT(write_atomic(path, "first\n"));
    HB_EXPECT(write_atomic(path, "second\n"));
    HB_EXPECT(contents(path) == "second\n");
    std::filesystem::remove(path);
}

HB_TEST(write_atomic_creates_missing_parent_directories)
{
    std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "hdlbridge_test_atomic_dir";
    std::filesystem::remove_all(dir);
    std::filesystem::path path = dir / "nested" / "out.txt";
    HB_EXPECT(write_atomic(path, "ok"));
    HB_EXPECT(std::filesystem::exists(path));
    std::filesystem::remove_all(dir);
}

HB_TEST(write_atomic_leaves_no_temp_file_behind)
{
    std::filesystem::path dir =
        std::filesystem::temp_directory_path() / "hdlbridge_test_atomic_clean";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    std::filesystem::path path = dir / "out.txt";
    HB_EXPECT(write_atomic(path, "ok"));

    std::size_t entries = 0;
    for (const auto &entry : std::filesystem::directory_iterator(dir)) {
        (void)entry;
        ++entries;
    }
    HB_EXPECT(entries == 1); // just out.txt; no leftover .tmp* file
    std::filesystem::remove_all(dir);
}

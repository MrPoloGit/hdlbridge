// test_source_manager.cpp - behavior: loading files and locating offsets.
// SPDX-License-Identifier: Apache-2.0
#include "common/source_manager.hpp"
#include "testing.hpp"

#include <filesystem>
#include <fstream>

using hb::common::source_manager;

namespace
{

std::filesystem::path write_temp_file(const std::string &name, const std::string &content)
{
    std::filesystem::path path = std::filesystem::temp_directory_path() / name;
    std::ofstream stream(path, std::ios::binary);
    stream << content;
    return path;
}

} // namespace

HB_TEST(source_manager_rejects_a_missing_file)
{
    source_manager manager;
    HB_EXPECT(!manager.load("/no/such/file-hdlbridge-test.vhd").has_value());
}

HB_TEST(source_manager_loads_file_text_verbatim)
{
    std::filesystem::path path =
        write_temp_file("hdlbridge_test_source.vhd", "entity e is\nend e;\n");
    source_manager manager;
    auto id = manager.load(path.string());
    HB_EXPECT(id.has_value());
    HB_EXPECT(manager.text(*id) == "entity e is\nend e;\n");
    HB_EXPECT(manager.path(*id) == path.string());
    std::filesystem::remove(path);
}

HB_TEST(source_manager_computes_line_and_column)
{
    std::filesystem::path path =
        write_temp_file("hdlbridge_test_lines.vhd", "line one\nline two\nline three\n");
    source_manager manager;
    auto id = manager.load(path.string());
    HB_EXPECT(id.has_value());

    auto [line1, col1] = manager.line_column(*id, 0);
    HB_EXPECT(line1 == 1 && col1 == 1);

    std::size_t offset_into_line_two = std::string("line one\n").size() + 5;
    auto [line2, col2] = manager.line_column(*id, offset_into_line_two);
    HB_EXPECT(line2 == 2 && col2 == 6);

    std::filesystem::remove(path);
}

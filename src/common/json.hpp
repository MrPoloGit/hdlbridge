// json.hpp - the little JSON the reports need.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <format>
#include <string>
#include <string_view>

namespace hb::common
{

// `text` as the inside of a JSON string: Windows paths hold backslashes.
inline std::string json_text(std::string_view text)
{
    std::string out;
    for (char c : text) {
        auto code = static_cast<unsigned char>(c);
        if (code < 0x20) {
            out += std::format("\\u{:04x}", static_cast<int>(code));
            continue;
        }
        if (c == '"' || c == '\\') {
            out += '\\';
        }
        out += c;
    }
    return out;
}

} // namespace hb::common

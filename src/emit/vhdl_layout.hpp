// vhdl_layout.hpp - the '--style' keys that only move text around in finished VHDL.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <string>

#include "emit/sv_emitter.hpp"

namespace hb::emit
{

// 'end-labels', 'align', 'blank-lines' and 'line-width', applied to the emitter's own output
// (LF line ends, keywords in lower case). Comments and literals keep their text.
std::string apply_layout(const std::string &text, const style_options &style);

} // namespace hb::emit

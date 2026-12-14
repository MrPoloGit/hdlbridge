// vhdl_names.hpp - turns Verilog names into VHDL ones, which ignore case and reserve more words.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "emit/sv_emitter.hpp"

namespace hb::emit
{

// Names are given out in declaration order, so a module's interface comes out the same wherever
// it is looked at from. A name VHDL can't take becomes an extended identifier, \like this\.
class vhdl_names
{
  public:
    explicit vhdl_names(std::vector<name_mapping> *name_map = nullptr) : name_map_(name_map) {}

    const std::string &declare(std::string_view name);
    const std::string &ref(std::string_view name);             // declares it if it is new
    std::string fresh(std::string_view base);                  // a name no other has
    void redirect(std::string_view name, std::string_view to); // ref(name) gives 'to' from now

  private:
    bool claim(std::string_view basic_name);

    std::vector<name_mapping> *name_map_;
    std::map<std::string, std::string, std::less<>> names_;
    std::set<std::string> taken_; // lower case
};

// A module's name, which instances in other modules must spell the same way.
std::string vhdl_module_name(std::string_view name);

} // namespace hb::emit

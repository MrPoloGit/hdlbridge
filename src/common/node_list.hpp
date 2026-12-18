// node_list.hpp - an arena array as a member, for element types declared later in the file.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <concepts>
#include <cstddef>
#include <span>

namespace hb::common
{

// std::span needs a complete element type, which a recursive syntax tree can't give: libc++
// refuses to compile it. Only the functions that are used need T complete here.
template <typename T> class node_list
{
  public:
    node_list() = default;

    // A template, so that std::span<T> isn't formed while T is incomplete.
    template <std::same_as<T> U>
    node_list(std::span<U> items) : first_(items.data()), count_(items.size())
    {
    }

    T *begin() const { return first_; }
    // NOLINTNEXTLINE(*-pointer-arithmetic)
    T *end() const { return first_ + count_; }
    T *data() const { return first_; }
    std::size_t size() const { return count_; }
    bool empty() const { return count_ == 0; }
    // NOLINTNEXTLINE(*-pointer-arithmetic)
    T &operator[](std::size_t i) const { return first_[i]; }

  private:
    T *first_ = nullptr;
    std::size_t count_ = 0;
};

} // namespace hb::common

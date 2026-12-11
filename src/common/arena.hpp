// arena.hpp - bump allocator for AST and IR nodes.
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <memory>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace hb::common
{

// Owns every object it hands out; nothing allocated from it is ever freed
// individually, so allocated types must be trivially destructible.
class arena
{
  public:
    arena() = default;
    ~arena() = default;
    arena(const arena &) = delete;
    arena &operator=(const arena &) = delete;
    arena(arena &&) = delete;
    arena &operator=(arena &&) = delete;

    template <typename T, typename... Args> T *make(Args &&...args)
    {
        static_assert(std::is_trivially_destructible_v<T>,
                      "arena-allocated types must be trivially destructible");
        void *raw = allocate(sizeof(T), alignof(T));
        return ::new (raw) T(std::forward<Args>(args)...);
    }

    char *allocate_bytes(std::size_t size, std::size_t alignment);

  private:
    struct block {
        std::unique_ptr<std::byte[]> data;
        std::size_t size = 0;
        std::size_t used = 0;
    };

    void *allocate(std::size_t size, std::size_t alignment);
    block &current_block(std::size_t size, std::size_t alignment);

    std::vector<block> blocks_;
    static constexpr std::size_t default_block_size_ = 65536; // 64 KiB
};

// Copies `values` into a contiguous, arena-owned array and returns a view
// of it. AST and IR nodes use this to hold child lists as std::span<T>
// (itself trivially destructible) instead of std::vector<T>.
template <typename T, typename Range> std::span<T> make_array(arena &a, const Range &values)
{
    std::size_t count = std::size(values);
    if (count == 0) {
        return {};
    }
    static_assert(std::is_trivially_destructible_v<T>,
                  "arena-allocated types must be trivially destructible");
    // NOLINTNEXTLINE(bugprone-sizeof-expression)
    T *data = reinterpret_cast<T *>(a.allocate_bytes(sizeof(T) * count, alignof(T)));
    std::size_t i = 0;
    for (const auto &value : values) {
        ::new (static_cast<void *>(data + i)) T(value); // NOLINT(*-pointer-arithmetic)
        ++i;
    }
    return std::span<T>(data, count);
}

} // namespace hb::common

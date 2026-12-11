// arena.cpp - bump allocator for AST and IR nodes.
// SPDX-License-Identifier: Apache-2.0
#include "common/arena.hpp"

#include <algorithm>

namespace hb::common
{

namespace
{

std::size_t align_up(std::size_t value, std::size_t alignment)
{
    return (value + alignment - 1) & ~(alignment - 1);
}

} // namespace

char *arena::allocate_bytes(std::size_t size, std::size_t alignment)
{
    return static_cast<char *>(allocate(size, alignment));
}

void *arena::allocate(std::size_t size, std::size_t alignment)
{
    block &b = current_block(size, alignment);
    std::size_t aligned_used = align_up(b.used, alignment);
    void *ptr = b.data.get() + aligned_used;
    b.used = aligned_used + size;
    return ptr;
}

arena::block &arena::current_block(std::size_t size, std::size_t alignment)
{
    if (!blocks_.empty()) {
        block &b = blocks_.back();
        std::size_t aligned_used = align_up(b.used, alignment);
        if (aligned_used + size <= b.size) {
            return b;
        }
    }
    std::size_t block_size = std::max(default_block_size_, size + alignment);
    block b;
    b.data = std::make_unique<std::byte[]>(block_size);
    b.size = block_size;
    b.used = 0;
    blocks_.push_back(std::move(b));
    return blocks_.back();
}

} // namespace hb::common

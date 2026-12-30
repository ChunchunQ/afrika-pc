#pragma once
#include <cstddef>
#include <cstdint>

namespace afrika::prompts {
void after_read(std::uint8_t *p, std::size_t n);         // each piece read from A.ARC
void show(int kind);                                     // buttons.cpp, a few times a second: 1 PlayStation, 2 Xbox, 3 keyboard
}  // namespace afrika::prompts

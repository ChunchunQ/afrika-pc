#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

namespace afrika::buttons {
void after_read(std::uint64_t at, std::uint8_t *p, std::size_t n);     // each piece read from A.ARC
bool has(std::uint64_t file);                          // one of its four textures
void set(const std::string &value);                    // auto, playstation, xbox, keyboard
}  // namespace afrika::buttons

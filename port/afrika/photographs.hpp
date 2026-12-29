#pragma once
#include <string>
#include <vector>

namespace afrika::photographs {
void start(const std::string &userdata);                      // before the game runs: the setting, and the ear on the 2D engine
// The sharp copy of a photograph the game made (its small JPEG as it is in the game's own block): the JPEG file's bytes, empty when there is none.
std::vector<unsigned char> sharp(const unsigned char *jpeg, size_t bytes);
}  // namespace afrika::photographs

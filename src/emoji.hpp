#pragma once

#include <cstddef>
#include <span>
#include <string>
#include <vector>

// The emoji and symbols the launcher's `:emoji` page picks from (made by tools/gen-emoji.py).
struct EmojiEntry {
    const char* text;   // the emoji or the symbol itself
    const char* name;   // "grinning face", "rightwards arrow"
    const char* words;  // more words it is found by
    int group;          // an index into the groups
    const char* skins;  // the five skin tones, light to dark, between '|' ("" when it has none)
};

namespace emoji {

std::span<const EmojiEntry> all();
const char* groupName(int group);
bool symbol(const EmojiEntry& entry);  // an arrow, a maths sign and so on, not an emoji
// The entry in skin tone `tone` (1 light to 5 dark), when it comes in tones; else as it is.
std::string withTone(const EmojiEntry& entry, int tone);
// The entries every word of `query` is found in (name, words or group), the best first.
std::vector<const EmojiEntry*> search(const std::string& query, std::size_t most);
// The entry that is this text, or nullptr.
const EmojiEntry* find(const std::string& text);

}  // namespace emoji

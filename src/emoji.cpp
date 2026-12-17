#include "emoji.hpp"

#include <algorithm>
#include <cctype>
#include <string_view>
#include <unordered_map>

namespace {
#include "emoji_data.inc"

std::string lower(std::string_view text) {
    std::string out(text);
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::vector<std::string> wordsOf(std::string_view text) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t end = text.find(' ', at);
        const std::string_view word = text.substr(at, end == std::string_view::npos ? std::string_view::npos : end - at);
        if (!word.empty()) out.push_back(lower(word));
        if (end == std::string_view::npos) break;
        at = end + 1;
    }
    return out;
}

// How well one word of the query fits an entry: 0 when it is not there at all.
int fit(const std::string& word, std::string_view name, std::string_view words, std::string_view group) {
    const auto startsWord = [&](std::string_view in) {
        for (std::size_t at = in.find(word); at != std::string_view::npos; at = in.find(word, at + 1))
            if (at == 0 || in[at - 1] == ' ' || in[at - 1] == '-') return true;
        return false;
    };
    const auto wholeWord = [&](std::string_view in) {
        for (std::size_t at = in.find(word); at != std::string_view::npos; at = in.find(word, at + 1)) {
            const std::size_t end = at + word.size();
            if ((at == 0 || in[at - 1] == ' ' || in[at - 1] == '-') && (end == in.size() || in[end] == ' ' || in[end] == '-')) return true;
        }
        return false;
    };
    if (wholeWord(name)) return 60;
    if (startsWord(name)) return 40;
    if (wholeWord(words)) return 30;
    if (startsWord(words)) return 20;
    if (name.find(word) != std::string_view::npos) return 10;
    if (startsWord(group)) return 5;
    return 0;
}

}  // namespace

namespace emoji {

std::span<const EmojiEntry> all() { return emojiEntries; }

const char* groupName(int group) { return group >= 0 && group < emojiGroupCount ? emojiGroups[group] : ""; }

bool symbol(const EmojiEntry& entry) { return entry.group >= emojiSymbolGroupsFrom; }

std::string withTone(const EmojiEntry& entry, int tone) {
    if (tone < 1 || tone > 5 || !*entry.skins) return entry.text;
    std::string_view skins = entry.skins;
    for (int i = 1; i < tone; ++i) {
        const std::size_t bar = skins.find('|');
        if (bar == std::string_view::npos) return entry.text;
        skins.remove_prefix(bar + 1);
    }
    return std::string(skins.substr(0, skins.find('|')));
}

std::vector<const EmojiEntry*> search(const std::string& query, std::size_t most) {
    std::vector<const EmojiEntry*> found;
    const std::vector<std::string> words = wordsOf(query);
    if (words.empty()) {
        for (const EmojiEntry& entry : emojiEntries) {
            if (found.size() >= most) break;
            found.push_back(&entry);
        }
        return found;
    }
    const std::string whole = lower(query);
    static const std::vector<std::string> groups = [] {
        std::vector<std::string> out;
        for (const char* group : emojiGroups) out.push_back(lower(group));
        return out;
    }();
    std::vector<std::pair<int, const EmojiEntry*>> scored;
    for (const EmojiEntry& entry : emojiEntries) {
        // The character itself, pasted in, finds itself.
        if (query == entry.text) {
            scored.emplace_back(1000, &entry);
            continue;
        }
        const std::string_view name = entry.name;
        int total = 0;
        for (const std::string& word : words) {
            const int score = fit(word, name, entry.words, groups[static_cast<std::size_t>(entry.group)]);
            if (score == 0) {
                total = 0;
                break;
            }
            total += score;
        }
        if (total == 0) continue;
        if (name == whole) total += 100;
        else if (name.starts_with(whole)) total += 30;
        if (!symbol(entry)) total += 3;  // a tie goes to the emoji
        scored.emplace_back(total, &entry);
    }
    // Best first, then the shorter name (the closer fit); equals keep the table's order.
    std::ranges::stable_sort(scored, [](const auto& a, const auto& b) {
        if (a.first != b.first) return a.first > b.first;
        return std::string_view(a.second->name).size() < std::string_view(b.second->name).size();
    });
    for (const auto& [score, entry] : scored) {
        if (found.size() >= most) break;
        found.push_back(entry);
    }
    return found;
}

const EmojiEntry* find(const std::string& text) {
    static const std::unordered_map<std::string_view, const EmojiEntry*> byText = [] {
        std::unordered_map<std::string_view, const EmojiEntry*> map;
        for (const EmojiEntry& entry : emojiEntries) map.emplace(entry.text, &entry);
        return map;
    }();
    const auto it = byText.find(text);
    return it == byText.end() ? nullptr : it->second;
}

}  // namespace emoji

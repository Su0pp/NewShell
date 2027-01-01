#include "builder.hpp"

namespace drawing {

TextStyle text(int weight, theme::Color color, float size) {
    return {theme::fontText, size, weight, color};
}

TextStyle icon(theme::Color color) {
    return {theme::fontIcon, theme::iconMd, 400, color, true};
}

theme::Color faded(theme::Color color, float opacity) {
    color.a *= clamp01(opacity);
    return color;
}

float appsHeight(float rows) {
    const float body = rows < 1 ? lerp(theme::audioEmptyRow, theme::audioAppRow,
                                       std::max(0.0f, rows))
                                : rows * theme::audioAppRow;
    return theme::audioAppsFrame + body;
}

float cardStack(float rows) {
    return 2 * (cardHeight + theme::audioGap) + appsHeight(rows);
}

const char* bluetoothGlyph(const std::string& kind) {
    if (kind.starts_with("audio-headphones") || kind.starts_with("audio-headset"))
        return theme::glyphHeadphones;
    if (kind.starts_with("audio-")) return theme::glyphSpeaker;
    if (kind == "input-keyboard") return theme::glyphKeyboard;
    if (kind == "input-mouse" || kind == "input-tablet") return theme::glyphMouse;
    if (kind == "input-gaming") return theme::glyphGamepad;
    if (kind == "phone") return theme::glyphPhone;
    return theme::glyphBluetooth;
}

const char* volumeGlyph(float level, bool muted) {
    // Silent counts as muted, whichever way it got there.
    if (muted || level < 0.005f) return theme::glyphVolumeMute;
    if (level < 0.34f) return theme::glyphVolumeLow;
    return level < 0.67f ? theme::glyphVolumeMedium : theme::glyphVolumeHigh;
}

std::string batteryGlyph(int percent, bool charging) {
    const auto encode = [](char32_t code) {
        std::string out;
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
        return out;
    };
    const int step = std::clamp(static_cast<int>(std::lround(percent / 10.0)), 0, 10);
    if (charging) return encode(0xF0084);
    return encode(step == 0 ? 0xF008E : 0xF0079 + static_cast<char32_t>(step >= 10 ? 0 : step));
}

float devicesHeight(const PowerState& p) {
    if (p.devices.empty()) return 0;
    return 34 + static_cast<float>(std::min(p.devices.size(), deviceRowsMax)) * deviceRow + 6;
}

float powerBodyHeight(const PowerState& p) {
    float height = 0;
    const auto add = [&](float tall) {
        if (tall <= 0) return;
        if (height > 0) height += theme::audioGap;
        height += tall;
    };
    if (p.available) add(powerCard);
    add(devicesHeight(p));
    if (p.available && p.hasProfiles) add(powerProfiles);
    return height;
}

std::string initial(const std::string& text) {
    if (text.empty()) return "?";
    std::size_t end = 1;
    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) ++end;
    return text.substr(0, end);
}

float rowHeight(const TrayEntry& entry) { return entry.separator ? menuSeparator : menuRow; }

std::string percentage(float level) { return std::format("{}%", percentOf(level)); }

std::string duration(double seconds) {
    const long total = static_cast<long>(std::max(0.0, seconds));
    return total >= 3600
               ? std::format("{}:{:02}:{:02}", total / 3600, total / 60 % 60, total % 60)
               : std::format("{}:{:02}", total / 60, total % 60);
}

TextStyle iconSized(theme::Color color, float size) {
    return {theme::fontIcon, size, 400, color, true};
}

float titleWidthGuess(const std::string& title, float perLetter) {
    float width = 0;
    for (const unsigned char c : title) {
        if ((c & 0xc0) == 0x80) continue;
        width += c < 0x80 ? perLetter : perLetter * 1.7f;
    }
    return width;
}

}  // namespace drawing

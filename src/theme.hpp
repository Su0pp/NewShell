#pragma once

#include <algorithm>
#include <cstdint>

// Design tokens: Material 3 Expressive roles filled with the Tokyo Night
// palette, ported from bar-new's Theme.qml. Everything visual reads from here.
//
// The token structure (colour roles, shape scale, emphasized motion) follows
// the Material 3 spec. The idea of one place owning shape and motion scales is
// inspired by Sn3akyy1/lucid (MIT); nothing is copied from it.
namespace theme {

// Straight (not premultiplied) RGBA, 0..1.
struct Color {
    float r, g, b, a;
};

constexpr Color hex(std::uint32_t rgb) {
    return {((rgb >> 16) & 0xff) / 255.0f, ((rgb >> 8) & 0xff) / 255.0f, (rgb & 0xff) / 255.0f,
            1.0f};
}

// ---- Tokyo Night base palette ------------------------------------------
inline constexpr Color tnBg = hex(0x1a1b26);
inline constexpr Color tnBgDark = hex(0x16161e);
inline constexpr Color tnBgHighlight = hex(0x292e42);
inline constexpr Color tnTerminalBlack = hex(0x414868);
inline constexpr Color tnFg = hex(0xc0caf5);
inline constexpr Color tnFgDark = hex(0xa9b1d6);
inline constexpr Color tnComment = hex(0x565f89);
inline constexpr Color tnBlue = hex(0x7aa2f7);
inline constexpr Color tnCyan = hex(0x7dcfff);
inline constexpr Color tnPurple = hex(0xbb9af7);
inline constexpr Color tnGreen = hex(0x9ece6a);
inline constexpr Color tnYellow = hex(0xe0af68);
inline constexpr Color tnOrange = hex(0xff9e64);
inline constexpr Color tnRed = hex(0xf7768e);

// Blends from a towards b.
constexpr Color mix(Color a, Color b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t,
            a.a + (b.a - a.a) * t};
}

// ---- Material 3 colour roles -------------------------------------------
// These are the colours that can change at run time (see apply() below): Tokyo Night to start with, or
// colours made from the wallpaper. They are plain variables, set only on the main thread.
// surfaces, lowest to highest elevation
inline Color surface = tnBgDark;
inline Color surfaceContainerLow = hex(0x1c1d29);
inline Color surfaceContainer = tnBg;
inline Color surfaceContainerHigh = hex(0x222436);
inline Color surfaceContainerHighest = tnBgHighlight;

inline Color onSurface = tnFg;
inline Color onSurfaceVariant = tnFgDark;
inline Color outline = tnComment;
inline Color outlineVariant = tnTerminalBlack;

inline Color primary = tnBlue;
inline Color onPrimary = hex(0x14203d);
inline Color primaryContainer = hex(0x2a3a66);
inline Color onPrimaryContainer = hex(0xd6e2ff);

inline Color secondary = tnPurple;
inline Color onSecondary = hex(0x2a1d47);
inline Color secondaryContainer = hex(0x3d2f66);
inline Color onSecondaryContainer = hex(0xeadcff);

inline Color tertiary = tnCyan;
inline Color onTertiary = hex(0x0a2d3a);
inline Color tertiaryContainer = hex(0x1c4756);
inline Color onTertiaryContainer = hex(0xc7efff);

// All the roles above in one value: what Tokyo Night is, what the wallpaper gives, and what lies between
// them while the colours fade.
struct Scheme {
    Color surface, surfaceContainerLow, surfaceContainer, surfaceContainerHigh, surfaceContainerHighest;
    Color onSurface, onSurfaceVariant, outline, outlineVariant;
    Color primary, onPrimary, primaryContainer, onPrimaryContainer;
    Color secondary, onSecondary, secondaryContainer, onSecondaryContainer;
    Color tertiary, onTertiary, tertiaryContainer, onTertiaryContainer;
};

// Exactly the colours of the palette above.
constexpr Scheme tokyoNight() {
    return {tnBgDark, hex(0x1c1d29), tnBg, hex(0x222436), tnBgHighlight,
            tnFg, tnFgDark, tnComment, tnTerminalBlack,
            tnBlue, hex(0x14203d), hex(0x2a3a66), hex(0xd6e2ff),
            tnPurple, hex(0x2a1d47), hex(0x3d2f66), hex(0xeadcff),
            tnCyan, hex(0x0a2d3a), hex(0x1c4756), hex(0xc7efff)};
}

// Makes these the colours everything is drawn in from now on (the caller redraws).
inline void apply(const Scheme& s) {
    surface = s.surface; surfaceContainerLow = s.surfaceContainerLow; surfaceContainer = s.surfaceContainer;
    surfaceContainerHigh = s.surfaceContainerHigh; surfaceContainerHighest = s.surfaceContainerHighest;
    onSurface = s.onSurface; onSurfaceVariant = s.onSurfaceVariant; outline = s.outline; outlineVariant = s.outlineVariant;
    primary = s.primary; onPrimary = s.onPrimary; primaryContainer = s.primaryContainer; onPrimaryContainer = s.onPrimaryContainer;
    secondary = s.secondary; onSecondary = s.onSecondary; secondaryContainer = s.secondaryContainer;
    onSecondaryContainer = s.onSecondaryContainer;
    tertiary = s.tertiary; onTertiary = s.onTertiary; tertiaryContainer = s.tertiaryContainer;
    onTertiaryContainer = s.onTertiaryContainer;
}

// What is in use right now.
inline Scheme current() {
    return {surface, surfaceContainerLow, surfaceContainer, surfaceContainerHigh, surfaceContainerHighest,
            onSurface, onSurfaceVariant, outline, outlineVariant,
            primary, onPrimary, primaryContainer, onPrimaryContainer,
            secondary, onSecondary, secondaryContainer, onSecondaryContainer,
            tertiary, onTertiary, tertiaryContainer, onTertiaryContainer};
}

inline constexpr Color error = tnRed;
inline constexpr Color onError = hex(0x3b0f19);
inline constexpr Color errorContainer = hex(0x5a2a3a);
inline constexpr Color onErrorContainer = hex(0xffd9e0);

// ---- Shape scale (Material 3 Expressive) -------------------------------
inline constexpr int shapeXs = 4;
inline constexpr int shapeSm = 8;
inline constexpr int shapeMd = 12;
inline constexpr int shapeLg = 16;
inline constexpr int shapeXl = 28;
inline constexpr int shapeXxl = 36;
inline constexpr int shapeFull = 999;

// ---- Layout (logical pixels) -------------------------------------------
inline constexpr int barHeight = 40;   // pill height
inline constexpr int barMargin = 8;    // gap between screen edge and pills
inline constexpr int pillGap = 8;      // gap between pills
inline constexpr int pillPadding = 6;  // inner padding of a pill
inline constexpr bool workspaceNumbers = true;  // false shows plain shapes
inline constexpr int clockPopupWidth = 440;  // the calendar popup
inline constexpr int clockPopupHeight = 264;
inline constexpr int mediaPopupWidth = 440;  // the player popup
inline constexpr int mediaPopupHeight = 200;
inline constexpr int sliderHandle = 4;       // slider and progress bar handle width
// The audio popup: an output and an input card above a list of apps, which
// grows with them up to a number of rows.
inline constexpr int audioPopupWidth = 360;
inline constexpr int audioCardHeight = 84;
inline constexpr int audioGap = 6;       // between cards
inline constexpr int audioAppRow = 44;
inline constexpr int audioAppsShown = 4;  // more of them are scrolled through
inline constexpr int audioAppsFrame = 32;  // the app card's heading and padding
inline constexpr int audioEmptyRow = 30;   // "Nothing is playing"
// With the status row above the cards and padding around them.
inline constexpr int audioPopupHeight = barHeight + 4 + 2 * (audioCardHeight + audioGap) +
                                        audioAppsFrame + audioAppsShown * audioAppRow + 8;
// An app's menu from the tray.
inline constexpr int trayMenuWidth = 280;
inline constexpr int trayRow = 32;
inline constexpr int traySeparator = 9;
inline constexpr int trayHeader = 32;  // the app's or submenu's name
// The most room for rows; longer menus are scrolled through. Three rows more than
// the audio popup has, which fits the longest common menu (Steam's) whole.
inline constexpr int trayListMax =
    audioPopupHeight - barHeight - 4 - trayHeader - 8 + 3 * trayRow;
inline constexpr int trayPopupHeight = barHeight + 4 + trayHeader + trayListMax + 8;
// The surface is taller than the pills so popups have room to open and
// overshoot. The extra area is transparent and lets clicks through.
inline constexpr int surfaceHeight =
    std::max({clockPopupHeight, mediaPopupHeight, audioPopupHeight, trayPopupHeight}) + 16;

// ---- State layers ------------------------------------------------------
inline constexpr float hoverLayer = 0.08f;  // how much content colour is mixed in
inline constexpr float pressLayer = 0.06f;  // added on top of hover when pressed

// ---- Type --------------------------------------------------------------
inline constexpr const char* clockFormat = "%H:%M";    // strftime formats
inline constexpr const char* weekdayFormat = "%A";      // under the large time
inline constexpr const char* dateFormat = "%-d %B";
inline constexpr const char* barDateFormat = "%a, %d/%m";  // beside the time in the pill
inline constexpr const char* fontText = "Google Sans";
// Google Sans is a variable font: a weight between Medium and SemiBold for ordinary text
// (easier to read than Medium on dark backgrounds), Bold for emphasis
inline constexpr int weightText = 580;
inline constexpr int weightBold = 700;
// Extra weight for bold text, as a share of its size (0 turns it off). Qt, which
// bar-new used, draws bold heavier than the font's Bold; this matches its ink.
inline constexpr float boldExtra = 0.038f;
inline constexpr const char* fontIcon = "JetBrainsMono Nerd Font";
inline constexpr float textSm = 12.5f;  // secondary lines (was 12; 12.5 reads better)
inline constexpr int textMd = 13;
inline constexpr int textLg = 16;
inline constexpr int textDisplay = 48;  // the large time in the popup
inline constexpr int iconMd = 16;
inline constexpr int iconLg = 20;
inline constexpr int iconXl = 40;  // placeholder on the large cover

// Material Design icons from the Nerd Font, as UTF-8
inline constexpr const char* glyphPrev = "\U000F04AE";
inline constexpr const char* glyphNext = "\U000F04AD";
inline constexpr const char* glyphPlay = "\U000F040A";
inline constexpr const char* glyphPause = "\U000F03E4";
inline constexpr const char* glyphChevronLeft = "\U000F0141";
inline constexpr const char* glyphChevronRight = "\U000F0142";
inline constexpr const char* glyphMic = "\U000F036C";
inline constexpr const char* glyphMicOff = "\U000F036D";
inline constexpr const char* glyphMore = "\U000F01D9";
inline constexpr const char* glyphVolumeHigh = "\U000F057E";
inline constexpr const char* glyphVolumeMedium = "\U000F0580";
inline constexpr const char* glyphVolumeLow = "\U000F057F";
inline constexpr const char* glyphVolumeMute = "\U000F0581";
inline constexpr const char* glyphKebab = "\U000F01D9";
inline constexpr const char* glyphCheck = "\U000F012C";
inline constexpr const char* glyphMusic = "\U0000F001";
inline constexpr const char* glyphShuffle = "\U000F049D";
inline constexpr const char* glyphRepeat = "\U000F0456";
inline constexpr const char* glyphRepeatOnce = "\U000F0458";
inline constexpr const char* glyphTune = "\U000F062E";
inline constexpr const char* glyphBell = "\U000F009A";
inline constexpr const char* glyphBellOff = "\U000F009B";
inline constexpr const char* glyphBluetooth = "\U000F00AF";
inline constexpr const char* glyphBluetoothConnected = "\U000F00B1";
inline constexpr const char* glyphBluetoothOff = "\U000F00B2";
inline constexpr const char* glyphHeadphones = "\U000F02CB";
inline constexpr const char* glyphKeyboard = "\U000F030C";
inline constexpr const char* glyphMouse = "\U000F037D";
inline constexpr const char* glyphGamepad = "\U000F0297";
inline constexpr const char* glyphCoffee = "\U000F0176";
inline constexpr const char* glyphPhone = "\U000F011C";
inline constexpr const char* glyphUsb = "\U000F0553";
inline constexpr const char* glyphCaps = "\U000F0632";
inline constexpr const char* glyphNum = "\U000F0424";
inline constexpr const char* glyphScroll = "\U000F04E2";
inline constexpr const char* glyphSpeaker = "\U000F04C3";

// ---- Motion (Material 3 Expressive springs) ----------------------------
struct SpringStyle {
    float damping;  // 1 = no overshoot, lower = bouncier
    float stiffness;
};

inline constexpr SpringStyle springSpatial{0.8f, 380.0f};      // large movement: popups
inline constexpr SpringStyle springFastSpatial{0.6f, 800.0f};  // small shape changes
inline constexpr SpringStyle springEffects{1.0f, 1600.0f};     // colour and opacity
inline constexpr float motionSpeed = 1.0f;  // 0.1 shows animations in slow motion

}  // namespace theme

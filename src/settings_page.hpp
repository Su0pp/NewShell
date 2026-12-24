#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "displays.hpp"
#include "scene.hpp"
#include "settings.hpp"
#include "ui.hpp"

class Renderer;

// What the settings window shows, and how it is laid out.

// One row, or a heading. The rows of a group are drawn as one card.
struct SettingsItem {
    enum class Kind { Heading, Setting, Action, Arrangement, Choice, Switch, Note } kind = Kind::Setting;
    std::string key;  // a setting's, an action's, or what a Choice or Switch is about
    std::string title, about;
    std::string value;        // a number or a choice, as shown
    bool on = false;          // a switch
    bool toggle = false, choice = false, slider = false;
    bool changed = false;     // from its default: it gets a reset button
    bool enabled = true;
    bool canLower = false, canRaise = false;
    float fraction = 0;       // the slider's
    std::string button;       // an action's words
    int aboutLines = 0;       // filled in by measureSettings
    float height = 0, top = 0;  // likewise
    bool first = false, last = false;  // of its card
};

struct SettingsPageInfo {
    std::string title;
    const char* glyph;
};
const std::vector<SettingsPageInfo>& settingsPages();
constexpr int settingsDisplayPage = 0;
// The rows of a page, or with a search those of every page that match it.
std::vector<SettingsItem> settingsItems(int page, const std::string& search, const Displays* displays,
                                        const std::vector<Displays::Setup>& plan, const std::string& selected);

struct SettingsState {
    int page = 0;
    std::vector<SettingsItem> items;
    std::string search;
    bool searching = false;   // the field has a text
    bool searchChosen = false;  // it was clicked: outlined, with a caret, also while empty
    float searchWidth = 0;    // of the typed text
    bool caret = false, focused = false;
    float scroll = 0;
    std::string editing;      // the setting whose number is being typed
    std::string editText;
    float editWidth = 0;
    std::string dragging;     // the slider being dragged
    // The menu of a choice, under its field.
    std::vector<std::string> menu;
    int menuCurrent = -1;
    std::string menuKey;
    float menuScroll = 0;
    // The arrangement.
    std::vector<Displays::Setup> plan;
    std::vector<std::string> titles;  // of the monitors in it
    std::string selected, moving;
    float moveX = 0, moveY = 0;  // how far the one being moved has gone, in pixels of the window
    bool planChanged = false, applying = false, failed = false;
    std::optional<int> trialLeft;  // seconds
    std::string version;
};

struct SettingsScene : Scene {
    float contentHeight = 0;   // of the rows
    float arrangeScale = 1;    // window pixels per desktop pixel
    float menuHidden = 0;      // how far the menu scrolls
};

// How a slider's way along maps to a value: to this power.
double settingsCurve(const Settings::Def& def);
// How wide the rows are in a window this wide.
float settingsRowWidth(float width);
void measureSettings(std::vector<SettingsItem>& items, const Renderer& renderer, float width);
SettingsScene layoutSettings(float width, float height, const SettingsState& state, const Interaction& ui);
TextStyle settingsSearchStyle();
TextStyle settingsValueStyle(theme::Color color);

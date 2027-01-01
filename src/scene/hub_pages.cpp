// The control centre's other pages: phones, Bluetooth, networks.
#include "hub.hpp"

using namespace drawing;

namespace {

constexpr float hubDeviceRow = 60;

constexpr const char* glyphVpn = "\U000F0582";

constexpr const char* glyphRefresh = "\U000F0450";
constexpr const char* glyphEye = "\U000F06D0";
constexpr const char* glyphEyeOff = "\U000F06D1";

}  // namespace

namespace drawing {

// Every device KDE Connect sees, with what can be done.
Box HubBuilder::phonePage() {
    Box list = Box([this](const Rect& r) {
        // As many as fit, with room for a line about the others.
        constexpr float more = 24;
        float y = r.y;
        std::size_t shown = 0;
        for (const PhoneDevice& device : hub.phone.devices) {
            Box one = phoneRow(device);
            one.fit(r.height);
            if (y + one.height() > r.y + r.height - more) break;
            one.place({r.x, y, r.width, one.height()});
            y += one.height() + hubGap;
            ++shown;
        }
        if (const std::size_t rest = hub.phone.devices.size() - shown; rest > 0)
            label({r.x, y + 4, r.width, 18}, "and " + std::to_string(rest) + " more", text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha);
    }).grow();
    if (hub.phone.devices.empty()) list = nothing(theme::glyphPhone, "No device found yet", "Open KDE Connect on the phone, on the same network");
    std::vector<Box> buttons;
    buttons.push_back(roundButton({ControlKind::PhoneRefresh}, 44, glyphRefresh, 20, theme::surfaceContainerHigh, theme::onSurface));
    return column(pageHead("Phone", hub.phone.running ? "KDE Connect" : "Starting KDE Connect\u2026", std::move(buttons)), std::move(list)).spaced(8);
}

Box HubBuilder::phoneRow(const PhoneDevice& device) {
    using Pairing = PhoneDevice::Pairing;
    const bool here = device.connected();
    const bool asks = device.pairing == Pairing::Asks;
    const theme::Color color = asks ? theme::primaryContainer : here ? theme::secondaryContainer : theme::surfaceContainerHigh;
    const theme::Color ink = asks ? theme::onPrimaryContainer : here ? theme::onSecondaryContainer : theme::onSurface;
    const theme::Color quiet = faded(ink, 0.12f);
    const auto act = [&](const char* verb, const std::string& content, float width, theme::Color fill, theme::Color on) {
        return chip({ControlKind::PhoneAction, std::string(verb) + ":" + device.id}, content, width, 32, fill, on, theme::weightBold);
    };
    std::optional<Box> pairing;
    if (device.pairing == Pairing::None) pairing = act("pair", "Pair", 64, theme::primary, theme::onPrimary);
    else if (device.pairing == Pairing::Asked) pairing = act("cancel", "Cancel", 72, theme::surfaceContainerHighest, theme::onSurface);
    else if (device.pairing == Pairing::Paired)
        pairing = hub.phoneAsked == device.id ? act("unpair", "Really?", 72, theme::errorContainer, theme::onErrorContainer) : act("unpair", "Unpair", 72, quiet, ink);

    std::optional<Box> below;
    if (asks) {
        below = row(space(), act("cancel", "Refuse", 84, quiet, ink), act("accept", "Pair", 84, theme::primary, theme::onPrimary)).spaced(8).padded(4, 0, 12, 0);
    } else if (here) {
        // The words are not equally long, and neither are the buttons.
        const auto wish = [&](const char* verb, const char* icon, const char* content, bool can, float share) {
            const float dim = can ? 1.0f : 0.4f;
            return pressed(row(glyph(icon, 15, ink, dim).wide(17), words(content, text(theme::weightText, ink, theme::textSm), dim).grow()).spaced(2).padded(0, 0, 0, 7),
                           {ControlKind::PhoneAction, std::string(verb) + ":" + device.id}, 17, can ? quiet : faded(ink, 0.06f), ink, can)
                .grow(share);
        };
        below = row(wish("ring", "\U000F009E", "Ring", device.rings, 0.215f), wish("files", "\U000F0552", "Send", device.takesFiles, 0.225f),
                    wish("clipboard", "\U000F014C", "Clipboard", device.takesClipboard, 0.3f), wish("browse", glyphOpenFolder, "Browse", device.browses, 0.26f))
                    .spaced(6).padded(2, 0, 12, 0).tall(48);
    }
    return filled(column(entry(glyph(phoneGlyph(device.kind), 22, ink).wide(30), 8, words(device.name, text(theme::weightBold, ink)),
                               words(phoneStatus(device), text(theme::weightText, ink, theme::textSm), 0.8f).tall(18), 13, 0, std::move(pairing), 8)
                             .padded(0, 0, 0, 2).tall(64),
                         std::move(below))
                      .padded(0, 12),
                  cardRadius, color);
}

// A header with the adapter switch and scan button, a pairing that needs the person, and the devices, which scroll when
// there are more than fit.
Box HubBuilder::bluetoothPage() {
    const BluetoothState& bt = hub.bluetooth;
    const bool usable = bt.available && bt.powered;
    std::vector<Box> buttons;
    buttons.push_back(roundButton({ControlKind::BluetoothScan}, 44, glyphScan, 20, bt.discovering ? theme::secondaryContainer : theme::surfaceContainerHigh,
                                  bt.discovering ? theme::onSecondaryContainer : theme::onSurface, usable, usable && bt.discovering ? theme::shapeMd : 22));
    buttons.push_back(roundButton({ControlKind::BluetoothPower}, 44, usable ? theme::glyphBluetooth : theme::glyphBluetoothOff, 20,
                                  usable ? theme::primary : theme::surfaceContainerHighest, usable ? theme::onPrimary : theme::onSurface, bt.available,
                                  usable ? 22 : theme::shapeMd));
    Box list = usable && !bt.devices.empty() ? Box()
                                            : nothing(usable ? theme::glyphBluetooth : theme::glyphBluetoothOff,
                                                      !bt.available  ? "Bluetooth isn't running"
                                                      : !bt.powered ? "Bluetooth is off"
                                                                    : "No devices. Scan to find some.");
    list.grow().drawn([this, usable](const Rect& r) {
        if (alpha > 0.5f) b.scene.hits.push_back({r, {ControlKind::BluetoothList}});
        if (!usable) return;
        std::vector<Box> rows;
        for (const BluetoothState::Device& device : hub.bluetooth.devices) rows.push_back(bluetoothRow(device));
        const int hidden = placeList(std::move(rows), r, hubGap, hub.bluetoothScroll);
        if (alpha > 0.5f) b.scene.hiddenDevicesBt = hidden;
    });
    const char* status = !bt.available ? "Not available" : !bt.powered ? "Off" : bt.discovering ? "Scanning\u2026" : "On";
    const bool asked = usable && bt.prompt.kind != BluetoothState::Prompt::Kind::None;
    return column(pageHead("Bluetooth", status, std::move(buttons)),
                  column(when(asked, [&] { return bluetoothQuestion(); }), std::move(list)).spaced(hubGap).grow())
        .spaced(8);
}

// The code and the answers.
Box HubBuilder::bluetoothQuestion() {
    using Kind = BluetoothState::Prompt::Kind;
    const BluetoothState::Prompt& ask = hub.bluetooth.prompt;
    const theme::Color ink = theme::onPrimaryContainer;
    const char* how = ask.kind == Kind::Confirm     ? "Does the device show this code?"
                      : ask.kind == Kind::Authorize ? "Allow it to pair with this computer?"
                      : ask.kind == Kind::Show      ? "Type this code on the device, then press its Enter key"
                      : ask.digits                  ? "Type the 6-digit code the device shows"
                                                    : "Type the device's PIN (often 0000 or 1234)";
    std::optional<Box> middle;
    if (ask.kind == Kind::Confirm || ask.kind == Kind::Show) {
        // Three and three, as phones show it.
        std::string code = ask.code;
        if (code.size() == 6) code = code.substr(0, 3) + "\u2009" + code.substr(3);
        std::vector<Box> dots;
        if (ask.kind == Kind::Show && ask.entered >= 0)
            for (int d = 0; d < 6; ++d) dots.push_back(filled(Box(), 4, faded(ink, d < ask.entered ? 1.0f : 0.25f)).wide(8).tall(8));
        middle = row(words(code, text(theme::weightBold, ink, 30)).grow(), row(std::move(dots)).spaced(6)).padded(0, 10, 0, 4).tall(40);
    } else if (ask.kind == Kind::Enter) {
        const bool empty = hub.bluetoothTyped.empty();
        middle = filled(stack(words(empty ? (ask.digits ? "123456" : "0000") : hub.bluetoothTyped, text(theme::weightBold, empty ? theme::outline : theme::onSurface, theme::textLg)))
                            .padded(0, 16),
                        20, theme::surfaceContainer)
                     .tall(40);
    }
    Box answers = row(space(), chip({ControlKind::BluetoothReject}, "Cancel", 84, 32, faded(ink, 0.12f), ink, theme::weightText),
                      when(ask.kind != Kind::Show, [&] {
                          return chip({ControlKind::BluetoothAccept}, ask.kind == Kind::Confirm ? "It matches" : "Pair", 84, 32, theme::primary, theme::onPrimary, theme::weightBold);
                      }))
                      .spaced(8).tall(32);
    return filled(column(column(words("Pairing with " + ask.name, text(theme::weightBold, ink)).tall(20), words(how, text(theme::weightText, ink, theme::textSm), 0.8f).tall(16))
                             .spaced(2).padded(0, 4),
                         Box().tall(ask.kind == Kind::Enter ? 8 : 6), std::move(middle), space(), std::move(answers))
                      .padded(14).tall(ask.kind == Kind::Authorize ? 108 : 150),
                  cardRadius, theme::primaryContainer);
}

Box HubBuilder::bluetoothRow(const BluetoothState::Device& device) {
    const bool joined = device.connected;
    const theme::Color ink = joined ? theme::onSecondaryContainer : theme::onSurface;
    std::string status = device.busy ? (device.connected ? "Disconnecting\u2026" : device.paired ? "Connecting\u2026" : "Pairing\u2026")
                         : device.connected                            ? "Connected"
                         : device.paired                               ? "Paired"
                         : device.path == hub.bluetooth.failed ? "Couldn't pair. Click to try again"
                                                               : "Available";
    if (joined && !device.busy && device.battery >= 0) status += std::format(" \u00b7 {}%", device.battery);
    const bool chipped = joined && !device.busy;
    return pressed(entry(glyph(bluetoothGlyph(device.icon), 22, ink).wide(32), 10, words(device.name, text(theme::weightText, ink)),
                         words(status, text(theme::weightText, ink, theme::textSm), 0.7f).tall(16), 11, 1,
                         when(chipped, [&] { return chip({ControlKind::BluetoothDisconnect, device.path}, "Disconnect", 88, 28, faded(ink, 0.14f), ink, theme::weightText); }), 10)
                       .padded(0, chipped ? 12 : 14, 0, 12).tall(hubDeviceRow),
                   {ControlKind::BluetoothDevice, device.path}, cardRadius, joined ? theme::secondaryContainer : theme::surfaceContainerHigh, ink);
}

// A header with the radio switch and scan button, then cables and VPNs, then the networks in range, in one list that
// scrolls when there are more than fit.
Box HubBuilder::wifiPage() {
    const WifiState& wf = hub.wifi;
    const std::vector<LinksState::Link>& links = hub.links.links;
    const bool usable = wf.available && wf.enabled;

    std::string subtitle = !wf.available     ? "Not available"
                           : !wf.enabled     ? "Off"
                           : wf.connecting() ? "Connecting\u2026"
                           : wf.active()     ? "Connected to " + wf.active()->ssid
                           : wf.scanning     ? "Scanning\u2026"
                                             : "Not connected";
    if (hub.links.wired() && !wf.active() && !wf.connecting()) subtitle = "Connected by cable";
    else if (!wf.available && !links.empty()) subtitle = "Not connected";

    std::vector<Box> buttons;
    if (wf.available || links.empty()) {
        buttons.push_back(roundButton({ControlKind::WifiScan}, 44, glyphRefresh, 20, wf.scanning ? theme::secondaryContainer : theme::surfaceContainerHigh,
                                      wf.scanning ? theme::onSecondaryContainer : theme::onSurface, usable, usable && wf.scanning ? theme::shapeMd : 22));
        buttons.push_back(roundButton({ControlKind::WifiPower}, 44, usable ? glyphWifi : glyphWifiOff, 20, usable ? theme::primary : theme::surfaceContainerHighest,
                                      usable ? theme::onPrimary : theme::onSurface, wf.available, usable ? 22 : theme::shapeMd));
    }
    const bool any = !links.empty() || (usable && !wf.networks.empty());
    Box list = any ? Box()
                   : nothing(usable ? glyphWifi : glyphWifiOff, !wf.available ? "NetworkManager isn't running" : !wf.enabled ? "Wi-Fi is off" : "No networks found");
    list.grow().drawn([this, usable](const Rect& r) {
        if (alpha > 0.5f) b.scene.hits.push_back({r, {ControlKind::WifiList}});
        std::vector<Box> rows;
        for (const LinksState::Link& link : hub.links.links) rows.push_back(linkRow(link));
        if (usable)
            for (const WifiState::Network& network : hub.wifi.networks) rows.push_back(wifiRow(network));
        const int hidden = placeList(std::move(rows), r, hubGap, hub.wifiScroll);
        if (alpha > 0.5f) b.scene.hiddenNetworks = hidden;
    });
    return column(pageHead(links.empty() ? "Wi-Fi" : "Network", subtitle, std::move(buttons)), std::move(list)).spaced(8);
}

Box HubBuilder::linkRow(const LinksState::Link& link) {
    const theme::Color ink = link.active ? theme::onSecondaryContainer : theme::onSurface;
    const bool usable = link.vpn || link.cable || link.active;
    const bool failed = !link.error.empty();
    std::string status = link.busy     ? (link.active ? "Disconnecting\u2026" : "Connecting\u2026")
                         : link.active ? "Connected"
                         : !link.cable ? "No cable"
                                       : "Not connected";
    if (!link.detail.empty()) status += " \u00b7 " + link.detail;
    if (failed) status = link.error;
    const float dim = usable ? 1.0f : 0.5f;
    const bool chipped = link.active && !link.busy;
    // The whole row disconnects; what looks like a button says so.
    return pressed(entry(glyph(link.vpn ? glyphVpn : glyphCable, 22, ink, dim).wide(32), 10, words(link.vpn ? link.name : "Wired \u00b7 " + link.name, text(theme::weightText, ink), dim),
                         words(status, text(theme::weightText, failed ? theme::error : ink, theme::textSm), dim * (failed ? 1.0f : 0.7f)).tall(16), 11, 1,
                         when(chipped, [&] { return filled(stack(words("Disconnect", text(theme::weightText, ink, theme::textSm), 1, false)), 14, faded(ink, 0.14f)).wide(88).tall(28); }), 10)
                       .padded(0, chipped ? 12 : 14, 0, 12).tall(hubDeviceRow),
                   {ControlKind::NetLink, link.id}, cardRadius, link.active ? theme::secondaryContainer : theme::surfaceContainerHigh, ink, usable);
}

// The network being given a password is a taller card with the field in it.
Box HubBuilder::wifiRow(const WifiState::Network& network) {
    using Security = WifiState::Security;
    const WifiState& wf = hub.wifi;
    const bool asking = hub.prompt.open && network.ssid == hub.prompt.ssid;
    const theme::Color color = network.active ? theme::secondaryContainer : theme::surfaceContainerHigh;
    const theme::Color ink = network.active ? theme::onSecondaryContainer : theme::onSurface;
    const bool failed = !wf.error.empty() && wf.errorSsid == network.ssid;
    std::string status = network.active ? "Connected" : network.busy ? "Connecting\u2026" : network.saved ? "Saved" : "";
    if (!status.empty()) status += " \u00b7 ";
    status += network.security == Security::Open ? "Open" : network.security == Security::Password ? "Secured" : "Not supported";
    if (asking) status = "Enter the password";
    if (failed) status = wf.error;

    std::optional<Box> end;
    if (!network.busy && network.active) end = chip({ControlKind::WifiDisconnect, network.ssid}, "Disconnect", 88, 28, faded(ink, 0.14f), ink, theme::weightText);
    else if (!network.busy && network.saved) end = chip({ControlKind::WifiForget, network.ssid}, "Forget", 60, 28, faded(ink, 0.14f), ink, theme::weightText);
    const float right = end ? 12 : 14;
    Box head = pressed(entry(glyph(wifiGlyph(network.strength, network.security != Security::Open), 22, ink).wide(32), 10, words(network.ssid, text(theme::weightText, ink)),
                             words(status, text(theme::weightText, failed ? theme::error : ink, theme::textSm), failed ? 1.0f : 0.7f).tall(16), 11, 1, std::move(end), 10)
                           .padded(0, right, 0, 12).tall(hubDeviceRow),
                       {ControlKind::WifiNetwork, network.ssid}, cardRadius, asking ? theme::surfaceContainerHigh : color, ink);
    if (!asking) return head;
    return column(std::move(head), wifiField()).drawn([this, color](const Rect& r) {
        shape(r, cardRadius, faded(color, alpha));
        if (alpha > 0.5f) b.scene.hits.push_back({r, {ControlKind::WifiField}});
    });
}

// The password field, cancel and connect.
Box HubBuilder::wifiField() {
    const WifiPrompt& prompt = hub.prompt;
    Box field([this, &prompt](const Rect& r) {
        shape({r.x - 1.5f, r.y - 1.5f, r.width + 3, r.height + 3}, theme::shapeMd + 1.5f, faded(theme::primary, alpha));
        shape(r, theme::shapeMd, faded(theme::surfaceContainerHighest, alpha));
        const Rect inner = {r.x + 14, r.y, wifiFieldTextWidth + 8, r.height};
        if (prompt.empty) label(inner, "Password", text(theme::weightText, theme::onSurfaceVariant), alpha * 0.7f, true);
        else label(inner, prompt.shown, wifiFieldStyle(), alpha, true);
        shape({inner.x + prompt.caretX, r.y + 9, 1.5f, r.height - 18}, 0.75f, faded(theme::primary, alpha));
    });
    const auto answer = [&](ControlKind kind, const char* content, float width, int weight, theme::Color color, theme::Color on, bool enabled) {
        return pressed(stack(words(content, text(weight, on), enabled ? 1 : 0.38f, false)), {kind}, 18, color, on, enabled).wide(width);
    };
    return column(row(std::move(field).tall(40).grow(), roundButton({ControlKind::WifiReveal}, 36, prompt.revealed ? glyphEyeOff : glyphEye, 20, faded(theme::onSurface, 0), theme::onSurfaceVariant))
                      .spaced(8).tall(40),
                  row(space(), answer(ControlKind::WifiCancel, "Cancel", 84, theme::weightText, faded(theme::onSurface, 0.10f), theme::onSurface, true),
                      prompt.ready ? answer(ControlKind::WifiConnect, "Connect", 104, theme::weightBold, theme::primary, theme::onPrimary, true)
                                   : answer(ControlKind::WifiConnect, "Connect", 104, theme::weightBold, faded(theme::onSurface, 0.12f), theme::onSurface, false))
                      .spaced(8).tall(36))
        .spaced(6).padded(6, 12, 8, 12);
}

}  // namespace drawing

TextStyle wifiFieldStyle() { return text(theme::weightText, theme::onSurface, 16); }

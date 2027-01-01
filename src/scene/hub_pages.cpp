// The control centre's other pages: phones, Bluetooth, networks.
#include "hub.hpp"

using namespace drawing;

namespace {

constexpr float hubDeviceRow = 60;
constexpr float hubDevicePitch = 66;

constexpr const char* glyphVpn = "\U000F0582";

constexpr const char* glyphRefresh = "\U000F0450";
constexpr const char* glyphEye = "\U000F06D0";
constexpr const char* glyphEyeOff = "\U000F06D1";

}  // namespace

namespace drawing {

// Every device KDE Connect sees, with what can be done.
void HubBuilder::phonePage(float alpha, float dx) {
    using Pairing = PhoneDevice::Pairing;
    const float right = hubMargin + hubInner;
    const Control back{ControlKind::Back};
    const Rect backRect = at(hubMargin, hubMargin, 44, 44, dx);
    button(back, backRect, b.pressedRadius(back, 22, theme::shapeSm), theme::surfaceContainerHigh, theme::onSurface, alpha);
    label(backRect, theme::glyphChevronLeft, iconSized(theme::onSurface, 22), alpha);
    label(at(hubMargin + 56, hubMargin + 3, 220, 22, dx), "Phone", text(theme::weightBold, theme::onSurface, 18), alpha, true);
    label(at(hubMargin + 56, hubMargin + 26, 220, 16, dx), hub.phone.running ? "KDE Connect" : "Starting KDE Connect\u2026",
          text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha, true);
    const Control refresh{ControlKind::PhoneRefresh};
    const Rect refreshRect = at(right - 44, hubMargin, 44, 44, dx);
    button(refresh, refreshRect, b.pressedRadius(refresh, 22, theme::shapeSm), theme::surfaceContainerHigh, theme::onSurface, alpha);
    label(refreshRect, "\U000F0450", iconSized(theme::onSurface, 20), alpha);

    // A button with words; returns where the one left of it ends.
    const auto chip = [&](const PhoneDevice& device, const char* verb, const std::string& words, float end, float y, float width, theme::Color color, theme::Color ink) {
        const Control control{ControlKind::PhoneAction, std::string(verb) + ":" + device.id};
        const Rect r = at(end - width, y, width, 32, dx);
        button(control, r, b.pressedRadius(control, 16, theme::shapeSm), color, ink, alpha);
        label(r, words, text(theme::weightBold, ink, theme::textSm), alpha);
        return end - width - 8;
    };
    float y = hubMargin + 44 + hubGap + 4;
    std::size_t shown = 0;
    for (const PhoneDevice& device : hub.phone.devices) {
        const bool here = device.connected();
        const bool asks = device.pairing == Pairing::Asks;
        const float tall = here || asks ? 112.0f : 64.0f;
        if (y + tall > height - hubMargin - 24) break;
        ++shown;
        const theme::Color color = asks ? theme::primaryContainer : here ? theme::secondaryContainer : theme::surfaceContainerHigh;
        const theme::Color ink = asks ? theme::onPrimaryContainer : here ? theme::onSecondaryContainer : theme::onSurface;
        shape(at(hubMargin, y, hubInner, tall, dx), theme::shapeXl, faded(color, alpha));
        label(at(hubMargin + 14, y, 30, 64, dx), phoneGlyph(device.kind), iconSized(ink, 22), alpha);
        float end = right - 12;
        if (device.pairing == Pairing::None) end = chip(device, "pair", "Pair", end, y + 16, 64, theme::primary, theme::onPrimary);
        else if (device.pairing == Pairing::Asked) end = chip(device, "cancel", "Cancel", end, y + 16, 72, theme::surfaceContainerHighest, theme::onSurface);
        else if (device.pairing == Pairing::Paired) {
            const bool sure = hub.phoneAsked == device.id;
            end = chip(device, "unpair", sure ? "Really?" : "Unpair", end, y + 16, 72, sure ? theme::errorContainer : faded(ink, 0.12f), sure ? theme::onErrorContainer : ink);
        }
        const float room = end - (hubMargin + 52);
        label(at(hubMargin + 52, y + 13, room, 20, dx), device.name, text(theme::weightBold, ink), alpha, true);
        label(at(hubMargin + 52, y + 33, room, 18, dx), phoneStatus(device), text(theme::weightText, ink, theme::textSm), alpha * 0.8f, true);
        if (asks) {
            end = chip(device, "accept", "Pair", right - 12, y + 68, 84, theme::primary, theme::onPrimary);
            chip(device, "cancel", "Refuse", end, y + 68, 84, faded(ink, 0.12f), ink);
        } else if (here) {
            struct Do {
                const char *verb, *glyph, *words;
                bool can;
                float share;  // of the row; the words are not equally long
            };
            const Do all[] = {{"ring", "\U000F009E", "Ring", device.rings, 0.215f}, {"files", "\U000F0552", "Send", device.takesFiles, 0.225f},
                              {"clipboard", "\U000F014C", "Clipboard", device.takesClipboard, 0.3f}, {"browse", glyphOpenFolder, "Browse", device.browses, 0.26f}};
            float x = hubMargin + 12;
            for (int i = 0; i < 4; ++i) {
                const Do& one = all[i];
                const float width = (hubInner - 24 - 3 * 6) * one.share;
                const Rect r = at(x, y + 66, width, 34, dx);
                x += width + 6;
                const Control control{ControlKind::PhoneAction, std::string(one.verb) + ":" + device.id};
                const float dim = one.can ? 1.0f : 0.4f;
                if (one.can) button(control, r, b.pressedRadius(control, 17, theme::shapeSm), faded(ink, 0.12f), ink, alpha);
                else shape(r, 17, faded(ink, 0.06f * alpha));
                label({r.x + 7, r.y, 17, r.height}, one.glyph, iconSized(ink, 15), alpha * dim);
                label({r.x + 26, r.y, r.width - 26, r.height}, one.words, text(theme::weightText, ink, theme::textSm), alpha * dim, true);
            }
        }
        y += tall + 6;
    }
    const std::size_t more = hub.phone.devices.size() - shown;
    if (more > 0) {
        label(at(hubMargin, y + 4, hubInner, 18, dx), "and " + std::to_string(more) + " more", text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha);
    } else if (hub.phone.devices.empty()) {
        const float middle = height / 2;
        label(at(hubMargin, middle - 50, hubInner, 44, dx), theme::glyphPhone, iconSized(theme::outline, 40), alpha);
        label(at(hubMargin, middle + 2, hubInner, 20, dx), "No device found yet", text(theme::weightText, theme::onSurface), alpha);
        label(at(hubMargin, middle + 26, hubInner, 18, dx), "Open KDE Connect on the phone, on the same network",
              text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha);
    }
}

// The Bluetooth page: a header with the adapter switch and scan button, then
// the devices, which scroll when there are more than fit.
void HubBuilder::bluetoothPage(float alpha, float dx) {
    const BluetoothState& bt = hub.bluetooth;
    const bool usable = bt.available && bt.powered;
    const float right = hubMargin + hubInner;

    const Control back{ControlKind::Back};
    const Rect backRect = at(hubMargin, hubMargin, 44, 44, dx);
    button(back, backRect, b.pressedRadius(back, 22, theme::shapeSm), theme::surfaceContainerHigh,
           theme::onSurface, alpha);
    label(backRect, theme::glyphChevronLeft, iconSized(theme::onSurface, 22), alpha);

    label(at(hubMargin + 56, hubMargin + 3, 160, 22, dx), "Bluetooth",
          text(theme::weightBold, theme::onSurface, 18), alpha, true);
    label(at(hubMargin + 56, hubMargin + 26, 160, 16, dx),
          !bt.available ? "Not available" : !bt.powered ? "Off" : bt.discovering ? "Scanning…" : "On",
          text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha, true);

    // The adapter switch.
    const Control power{ControlKind::BluetoothPower};
    const Rect switchRect = at(right - 44, hubMargin, 44, 44, dx);
    const theme::Color switchColor = usable ? theme::primary : theme::surfaceContainerHighest;
    const theme::Color switchContent = usable ? theme::onPrimary : theme::onSurface;
    const float switchRadius = b.pressedRadius(power, usable ? 22 : theme::shapeMd, theme::shapeSm);
    if (bt.available) {
        button(power, switchRect, switchRadius, switchColor, switchContent, alpha);
    } else {
        shape(switchRect, switchRadius, faded(switchColor, alpha));
    }
    label(switchRect, usable ? theme::glyphBluetooth : theme::glyphBluetoothOff,
          iconSized(switchContent, 20), bt.available ? alpha : alpha * 0.38f);

    // Scan.
    const Control scan{ControlKind::BluetoothScan};
    const Rect scanRect = at(right - 44 - 8 - 44, hubMargin, 44, 44, dx);
    const bool scanning = bt.discovering;
    const theme::Color scanColor = scanning ? theme::secondaryContainer : theme::surfaceContainerHigh;
    const theme::Color scanContent = scanning ? theme::onSecondaryContainer : theme::onSurface;
    if (usable) {
        button(scan, scanRect, b.pressedRadius(scan, scanning ? theme::shapeMd : 22, theme::shapeSm),
               scanColor, scanContent, alpha);
    } else {
        shape(scanRect, 22, faded(scanColor, alpha));
    }
    label(scanRect, glyphScan, iconSized(scanContent, 20), usable ? alpha : alpha * 0.38f);

    // A pairing that needs the person: a card above the devices with the code and the answers.
    float top = hubMargin + 44 + hubGap + 4;
    using PromptKind = BluetoothState::Prompt::Kind;
    if (usable && bt.prompt.kind != PromptKind::None) {
        const BluetoothState::Prompt& ask = bt.prompt;
        const bool showsCode = ask.kind == PromptKind::Confirm || ask.kind == PromptKind::Show;
        const bool typing = ask.kind == PromptKind::Enter;
        const float cardHeight = showsCode || typing ? 150.0f : 108.0f;
        const Rect card = at(hubMargin, top, hubInner, cardHeight, dx);
        shape(card, theme::shapeLg, faded(theme::primaryContainer, alpha));
        const theme::Color ink = theme::onPrimaryContainer;
        label({card.x + 18, card.y + 14, card.width - 36, 20}, "Pairing with " + ask.name,
              text(theme::weightBold, ink), alpha, true);
        const char* how = ask.kind == PromptKind::Confirm    ? "Does the device show this code?"
                          : ask.kind == PromptKind::Authorize ? "Allow it to pair with this computer?"
                          : ask.kind == PromptKind::Show      ? "Type this code on the device, then press its Enter key"
                          : ask.digits                        ? "Type the 6-digit code the device shows"
                                                              : "Type the device's PIN (often 0000 or 1234)";
        label({card.x + 18, card.y + 36, card.width - 36, 16}, how,
              text(theme::weightText, ink, theme::textSm), alpha * 0.8f, true);
        if (showsCode) {
            // Three and three, as phones show it.
            std::string code = ask.code;
            if (code.size() == 6) code = code.substr(0, 3) + "\u2009" + code.substr(3);
            label({card.x + 18, card.y + 58, card.width - 36, 40}, code, text(theme::weightBold, ink, 30), alpha, true);
            if (ask.kind == PromptKind::Show && ask.entered >= 0) {
                for (int d = 0; d < 6; ++d) {
                    const Rect dot{card.x + card.width - 18 - (6 - d) * 14.0f, card.y + 74, 8, 8};
                    shape(dot, 4, faded(ink, alpha * (d < ask.entered ? 1.0f : 0.25f)));
                }
            }
        } else if (typing) {
            const Rect field{card.x + 14, card.y + 60, card.width - 28, 40};
            shape(field, 20, faded(theme::surface, alpha));
            const std::string shown = hub.bluetoothTyped.empty() ? (ask.digits ? "123456" : "0000") : hub.bluetoothTyped;
            label({field.x + 16, field.y, field.width - 32, field.height}, shown,
                  text(theme::weightBold, hub.bluetoothTyped.empty() ? theme::outline : theme::onSurface, theme::textLg),
                  alpha, true);
        }
        // The answers, at the bottom right.
        float x = card.x + card.width - 14;
        const float y = card.y + cardHeight - 14 - 32;
        if (ask.kind != PromptKind::Show) {
            const Control yes{ControlKind::BluetoothAccept};
            const Rect r{x - 84, y, 84, 32};
            button(yes, r, b.pressedRadius(yes, 16, theme::shapeSm), theme::primary, theme::onPrimary, alpha);
            label(r, ask.kind == PromptKind::Confirm ? "It matches" : "Pair",
                  text(theme::weightBold, theme::onPrimary, theme::textSm), alpha);
            x = r.x - 8;
        }
        const Control no{ControlKind::BluetoothReject};
        const Rect r{x - 84, y, 84, 32};
        button(no, r, b.pressedRadius(no, 16, theme::shapeSm), faded(ink, 0.12f), ink, alpha);
        label(r, "Cancel", text(theme::weightText, ink, theme::textSm), alpha);
        top += cardHeight + hubGap;
    }

    // The devices.
    const float room = std::max(0.0f, height - top - hubMargin);
    const Rect list = at(hubMargin, top, hubInner, room, dx);
    if (alpha > 0.5f) b.scene.hits.push_back({list, {ControlKind::BluetoothList}});

    const int count = static_cast<int>(bt.devices.size());
    const int fit = std::max(1, static_cast<int>((room + hubDevicePitch - hubDeviceRow) / hubDevicePitch));
    if (alpha > 0.5f) b.scene.hiddenDevicesBt = std::max(0, count - fit);
    if (count == 0 || !usable) {
        label({list.x, list.y + room / 2 - 40, list.width, 44},
              usable ? theme::glyphBluetooth : theme::glyphBluetoothOff,
              iconSized(theme::outline, 40), alpha);
        label({list.x, list.y + room / 2 + 8, list.width, 20},
              !bt.available ? "Bluetooth isn't running"
              : !bt.powered ? "Bluetooth is off"
                            : "No devices. Scan to find some.",
              text(theme::weightText, theme::onSurfaceVariant), alpha);
        return;
    }
    const int first = std::clamp(hub.bluetoothScroll, 0, std::max(0, count - fit));
    for (int i = 0; i < fit && first + i < count; ++i) {
        const BluetoothState::Device& device = bt.devices[first + i];
        const float rowY = top + i * hubDevicePitch;
        const Rect rect = at(hubMargin, rowY, hubInner, hubDeviceRow, dx);
        const Control control{ControlKind::BluetoothDevice, device.path};
        const bool joined = device.connected;
        const theme::Color color = joined ? theme::secondaryContainer : theme::surfaceContainerHigh;
        const theme::Color content = joined ? theme::onSecondaryContainer : theme::onSurface;
        button(control, rect, b.pressedRadius(control, theme::shapeLg, theme::shapeSm), color,
               content, alpha);
        label({rect.x + 12, rect.y, 32, rect.height}, bluetoothGlyph(device.icon),
              iconSized(content, 22), alpha);
        const float textRight = joined && !device.busy ? 110.0f : 14.0f;
        std::string status = device.busy ? (device.connected ? "Disconnecting…"
                                            : device.paired  ? "Connecting…"
                                                             : "Pairing…")
                             : device.connected ? "Connected"
                             : device.paired    ? "Paired"
                             : device.path == bt.failed ? "Couldn't pair. Click to try again"
                                                : "Available";
        if (joined && !device.busy && device.battery >= 0)
            status += std::format(" · {}%", device.battery);
        label({rect.x + 54, rect.y + 11, rect.width - 54 - textRight, 20}, device.name,
              text(theme::weightText, content), alpha, true);
        label({rect.x + 54, rect.y + 32, rect.width - 54 - textRight, 16}, status,
              text(theme::weightText, content, theme::textSm), alpha * 0.7f, true);
        if (joined && !device.busy) {
            const Control disconnect{ControlKind::BluetoothDisconnect, device.path};
            const Rect chip = {rect.x + rect.width - 100, rect.y + 16, 88, 28};
            button(disconnect, chip, b.pressedRadius(disconnect, 14, theme::shapeSm),
                   faded(theme::onSecondaryContainer, 0.14f), theme::onSecondaryContainer, alpha);
            label(chip, "Disconnect", text(theme::weightText, theme::onSecondaryContainer,
                                           theme::textSm), alpha);
        }
    }
}

// The Wi-Fi page: a header with the radio switch and scan button, then the
// networks in range, which scroll when there are more than fit. The network
// being given a password is a taller card with the field in it.
void HubBuilder::linkRow(const Rect& rect, const LinksState::Link& link, float alpha) {
    const Control control{ControlKind::NetLink, link.id};
    const theme::Color color = link.active ? theme::secondaryContainer : theme::surfaceContainerHigh;
    const theme::Color content = link.active ? theme::onSecondaryContainer : theme::onSurface;
    const bool usable = link.vpn || link.cable || link.active;
    const float radius = b.pressedRadius(control, theme::shapeLg, theme::shapeSm);
    if (usable) button(control, rect, radius, color, content, alpha);
    else shape(rect, radius, faded(color, alpha));
    const float dim = usable ? 1.0f : 0.5f;
    label({rect.x + 12, rect.y, 32, rect.height}, link.vpn ? glyphVpn : glyphCable, iconSized(content, 22), alpha * dim);
    std::string status = link.busy ? (link.active ? "Disconnecting\u2026" : "Connecting\u2026")
                         : link.active ? "Connected"
                         : !link.cable ? "No cable"
                                       : "Not connected";
    if (!link.detail.empty()) status += " \u00b7 " + link.detail;
    const bool failed = !link.error.empty();
    if (failed) status = link.error;
    const float chip = link.active && !link.busy ? 88.0f : 0.0f;
    const float textRight = chip > 0 ? chip + 22 : 14.0f;
    label({rect.x + 54, rect.y + 11, rect.width - 54 - textRight, 20}, link.vpn ? link.name : "Wired \u00b7 " + link.name,
          text(theme::weightText, content), alpha * dim, true);
    label({rect.x + 54, rect.y + 32, rect.width - 54 - textRight, 16}, status,
          text(theme::weightText, failed ? theme::error : content, theme::textSm), alpha * dim * (failed ? 1.0f : 0.7f), true);
    if (chip > 0) {
        const Rect r{rect.x + rect.width - chip - 12, rect.y + 16, chip, 28};
        shape(r, 14, faded(content, 0.14f * alpha));
        label(r, "Disconnect", text(theme::weightText, content, theme::textSm), alpha);
    }
}

void HubBuilder::wifiPage(float alpha, float dx) {
    const WifiState& wf = hub.wifi;
    const bool usable = wf.available && wf.enabled;
    const float right = hubMargin + hubInner;

    const Control back{ControlKind::Back};
    const Rect backRect = at(hubMargin, hubMargin, 44, 44, dx);
    button(back, backRect, b.pressedRadius(back, 22, theme::shapeSm), theme::surfaceContainerHigh,
           theme::onSurface, alpha);
    label(backRect, theme::glyphChevronLeft, iconSized(theme::onSurface, 22), alpha);

    std::string subtitle = !wf.available ? "Not available"
                           : !wf.enabled ? "Off"
                           : wf.connecting() ? "Connecting…"
                           : wf.active() ? "Connected to " + wf.active()->ssid
                           : wf.scanning ? "Scanning…"
                                         : "Not connected";
    const std::vector<LinksState::Link>& links = hub.links.links;
    if (hub.links.wired() && !wf.active() && !wf.connecting()) subtitle = "Connected by cable";
    else if (!wf.available && !links.empty()) subtitle = "Not connected";
    const float titleWidth = hubInner - 56 - 104;
    label(at(hubMargin + 56, hubMargin + 3, titleWidth, 22, dx), links.empty() ? "Wi-Fi" : "Network",
          text(theme::weightBold, theme::onSurface, 18), alpha, true);
    label(at(hubMargin + 56, hubMargin + 26, titleWidth, 16, dx), subtitle,
          text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha, true);

    if (wf.available || links.empty()) {
        // The radio switch.
        const Control power{ControlKind::WifiPower};
        const Rect switchRect = at(right - 44, hubMargin, 44, 44, dx);
        const theme::Color switchColor = usable ? theme::primary : theme::surfaceContainerHighest;
        const theme::Color switchContent = usable ? theme::onPrimary : theme::onSurface;
        const float switchRadius = b.pressedRadius(power, usable ? 22 : theme::shapeMd, theme::shapeSm);
        if (wf.available) {
            button(power, switchRect, switchRadius, switchColor, switchContent, alpha);
        } else {
            shape(switchRect, switchRadius, faded(switchColor, alpha));
        }
        label(switchRect, usable ? glyphWifi : glyphWifiOff, iconSized(switchContent, 20),
              wf.available ? alpha : alpha * 0.38f);

        // Scan again.
        const Control scan{ControlKind::WifiScan};
        const Rect scanRect = at(right - 44 - 8 - 44, hubMargin, 44, 44, dx);
        const theme::Color scanColor = wf.scanning ? theme::secondaryContainer : theme::surfaceContainerHigh;
        const theme::Color scanContent = wf.scanning ? theme::onSecondaryContainer : theme::onSurface;
        if (usable) {
            button(scan, scanRect,
                   b.pressedRadius(scan, wf.scanning ? theme::shapeMd : 22, theme::shapeSm), scanColor,
                   scanContent, alpha);
        } else {
            shape(scanRect, 22, faded(scanColor, alpha));
        }
        label(scanRect, glyphRefresh, iconSized(scanContent, 20), usable ? alpha : alpha * 0.38f);
    }

    // The networks.
    const float top = hubMargin + 44 + hubGap + 4;
    const float room = std::max(0.0f, height - top - hubMargin);
    const Rect list = at(hubMargin, top, hubInner, room, dx);
    if (alpha > 0.5f) b.scene.hits.push_back({list, {ControlKind::WifiList}});

    // Cables and VPNs first, then the networks, in one list.
    const int linkCount = static_cast<int>(links.size());
    const int count = linkCount + (usable ? static_cast<int>(wf.networks.size()) : 0);
    if (count == 0) {
        label({list.x, list.y + room / 2 - 40, list.width, 44}, usable ? glyphWifi : glyphWifiOff,
              iconSized(theme::outline, 40), alpha);
        label({list.x, list.y + room / 2 + 8, list.width, 20},
              !wf.available ? "NetworkManager isn't running"
              : !wf.enabled ? "Wi-Fi is off"
                            : "No networks found",
              text(theme::weightText, theme::onSurfaceVariant), alpha);
        return;
    }

    constexpr float promptHeight = 156, gap = hubDevicePitch - hubDeviceRow;
    const auto heightOf = [&](int i) {
        if (i < linkCount) return hubDeviceRow;
        const WifiState::Network& network = wf.networks[static_cast<std::size_t>(i - linkCount)];
        return hub.prompt.open && network.ssid == hub.prompt.ssid ? promptHeight : hubDeviceRow;
    };
    // The first row that can be the top one with everything below it in view.
    int lastFirst = count - 1;
    for (float used = 0; lastFirst >= 0; --lastFirst) {
        used += heightOf(lastFirst) + (used > 0 ? gap : 0);
        if (used > room) break;
    }
    lastFirst = std::clamp(lastFirst + 1, 0, count - 1);
    if (alpha > 0.5f) b.scene.hiddenNetworks = lastFirst;
    const int first = std::clamp(hub.wifiScroll, 0, lastFirst);

    float rowY = top;
    for (int i = first; i < count; ++i) {
        const float rowHeight = heightOf(i);
        if (i > first && rowY - top + rowHeight > room) break;
        const Rect rect = at(hubMargin, rowY, hubInner, rowHeight, dx);
        rowY += rowHeight + gap;
        if (i < linkCount) {
            linkRow(rect, links[static_cast<std::size_t>(i)], alpha);
            continue;
        }
        const WifiState::Network& network = wf.networks[static_cast<std::size_t>(i - linkCount)];
        const bool asking = hub.prompt.open && network.ssid == hub.prompt.ssid;

        const Control control{ControlKind::WifiNetwork, network.ssid};
        const bool joined = network.active;
        const theme::Color color = joined ? theme::secondaryContainer : theme::surfaceContainerHigh;
        const theme::Color content = joined ? theme::onSecondaryContainer : theme::onSurface;
        const Rect head = {rect.x, rect.y, rect.width, hubDeviceRow};
        if (asking) {
            shape(rect, theme::shapeLg, faded(color, alpha));
            if (alpha > 0.5f) b.scene.hits.push_back({rect, {ControlKind::WifiField}});
            button(control, head, b.pressedRadius(control, theme::shapeLg, theme::shapeSm),
                   theme::surfaceContainerHigh, content, alpha);
        } else {
            button(control, rect, b.pressedRadius(control, theme::shapeLg, theme::shapeSm), color,
                   content, alpha);
        }
        const bool locked = network.security != WifiState::Security::Open;
        label({head.x + 12, head.y, 32, head.height}, wifiGlyph(network.strength, locked),
              iconSized(content, 22), alpha);

        const bool canForget = network.saved && !network.active && !network.busy;
        const bool canDisconnect = network.active && !network.busy;
        const float chipWidth = canDisconnect ? 88.0f : canForget ? 60.0f : 0.0f;
        const float textRight = chipWidth > 0 ? chipWidth + 22 : 14.0f;
        const bool failed = !wf.error.empty() && wf.errorSsid == network.ssid;
        std::string status;
        if (failed) {
            status = wf.error;
        } else if (asking) {
            status = "Enter the password";
        } else {
            status = network.active ? "Connected" : network.busy ? "Connecting…"
                                                     : network.saved ? "Saved" : "";
            const char* kind = network.security == WifiState::Security::Open ? "Open"
                               : network.security == WifiState::Security::Password ? "Secured"
                                                                                   : "Not supported";
            if (!status.empty()) status += " · ";
            status += kind;
        }
        label({head.x + 54, head.y + 11, head.width - 54 - textRight, 20}, network.ssid,
              text(theme::weightText, content), alpha, true);
        label({head.x + 54, head.y + 32, head.width - 54 - textRight, 16}, status,
              text(theme::weightText, failed ? theme::error : content, theme::textSm),
              alpha * (failed ? 1.0f : 0.7f), true);
        if (chipWidth > 0) {
            const Control chipControl{canDisconnect ? ControlKind::WifiDisconnect
                                                    : ControlKind::WifiForget,
                                      network.ssid};
            const Rect chip = {head.x + head.width - chipWidth - 12, head.y + 16, chipWidth, 28};
            button(chipControl, chip, b.pressedRadius(chipControl, 14, theme::shapeSm),
                   faded(content, 0.14f), content, alpha);
            label(chip, canDisconnect ? "Disconnect" : "Forget",
                  text(theme::weightText, content, theme::textSm), alpha);
        }
        if (!asking) continue;

        // The password field.
        const WifiPrompt& prompt = hub.prompt;
        const Rect field = {rect.x + 12, rect.y + 66, rect.width - 24 - 44, 40};
        shape({field.x - 1.5f, field.y - 1.5f, field.width + 3, field.height + 3}, theme::shapeMd + 1.5f,
              faded(theme::primary, alpha));
        shape(field, theme::shapeMd, faded(theme::surfaceContainerHighest, alpha));
        const Rect inner = {field.x + 14, field.y, wifiFieldTextWidth + 8, field.height};
        if (prompt.empty) {
            label(inner, "Password", text(theme::weightText, theme::onSurfaceVariant), alpha * 0.7f,
                  true);
        } else {
            label(inner, prompt.shown, wifiFieldStyle(), alpha, true);
        }
        shape({inner.x + prompt.caretX, field.y + 9, 1.5f, field.height - 18}, 0.75f,
              faded(theme::primary, alpha));
        const Control reveal{ControlKind::WifiReveal};
        const Rect eye = {rect.x + rect.width - 12 - 36, rect.y + 68, 36, 36};
        button(reveal, eye, b.pressedRadius(reveal, 18, theme::shapeSm),
               faded(theme::onSurface, 0.0f), theme::onSurfaceVariant, alpha);
        label(eye, prompt.revealed ? glyphEyeOff : glyphEye, iconSized(theme::onSurfaceVariant, 20),
              alpha);

        // Cancel and connect.
        const Control cancel{ControlKind::WifiCancel};
        const Rect cancelRect = {rect.x + rect.width - 12 - 104 - 8 - 84, rect.y + 112, 84, 36};
        button(cancel, cancelRect, b.pressedRadius(cancel, 18, theme::shapeSm),
               faded(theme::onSurface, 0.10f), theme::onSurface, alpha);
        label(cancelRect, "Cancel", text(theme::weightText, theme::onSurface), alpha);
        const Control send{ControlKind::WifiConnect};
        const Rect sendRect = {rect.x + rect.width - 12 - 104, rect.y + 112, 104, 36};
        if (prompt.ready) {
            button(send, sendRect, b.pressedRadius(send, 18, theme::shapeSm), theme::primary,
                   theme::onPrimary, alpha);
            label(sendRect, "Connect", text(theme::weightBold, theme::onPrimary), alpha);
        } else {
            shape(sendRect, 18, faded(theme::onSurface, 0.12f * alpha));
            label(sendRect, "Connect", text(theme::weightBold, theme::onSurface), alpha * 0.38f);
        }
    }
}

}  // namespace drawing

TextStyle wifiFieldStyle() { return text(theme::weightText, theme::onSurface, 16); }

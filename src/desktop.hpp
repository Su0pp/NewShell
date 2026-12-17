#pragma once

#include <string>
#include <vector>

// An installed application, read from its desktop entry.
struct DesktopApp {
    std::string id;       // the entry's file name without ".desktop" ("org.gnome.Nautilus")
    std::string name, genericName, comment, keywords;  // keywords: the entry's, joined by spaces
    std::string icon;     // a theme name or an absolute path
    std::string exec;     // the Exec line, field codes still in it
    std::string path;     // the folder to start it in, may be empty
    bool terminal = false;
};

// Every application that should be listed: entries that are not hidden, apply to this desktop
// and whose program exists. The user's own entries come before the system's and win a tie.
std::vector<DesktopApp> scanApplications();

// Starts an application on its own: a new session, no connection to the shell, so it keeps
// running when the shell stops. False if it could not be started.
bool launchApplication(const DesktopApp& app);

// Starts a command line the same way (for tests and the web search's browser).
bool launchCommand(const std::vector<std::string>& arguments, const std::string& directory = "");

// An Exec line as the arguments to run: quoting and escapes undone, field codes dropped (%i
// becomes --icon and the icon, %c the name, %% a percent sign).
std::vector<std::string> execArguments(const DesktopApp& app);

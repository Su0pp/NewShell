#pragma once

#include <string>
#include <vector>

namespace greeter {

struct Account {
    std::string login, name;
};
struct Session {
    std::string id;       // the entry's file name without its ending
    std::string name;
    std::string command;  // for a shell
    std::vector<std::string> desktops;
};
// The people who can log in here, and what can be started for them (Wayland sessions).
std::vector<Account> accounts();
std::vector<Session> sessions();

}  // namespace greeter

#pragma once

// The command line for a running shell: `NewShell toggle overview`, and the like. Each command sends
// the signal the shell already listens for, so key bindings need no signal numbers.
namespace control {

// Sends the running shells a signal, counted from SIGRTMIN. False when none runs.
bool tellShells(int offset);
// Whether the arguments are a command (and not options for starting the shell).
bool isCommand(int argc, char** argv);

// Carries the command out. Returns the program's exit status.
int run(int argc, char** argv);

}  // namespace control

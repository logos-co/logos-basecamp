#pragma once
// What tst_still_starting does on macOS as a person or the system does it. For the start's thread, while `runMacStart` runs.

#include <string>

bool macHasScreen();
int macWindows();                          // how many of this program's are there
bool pressMac(const std::string& button);  // in the one window
void sendMacLink(const std::string& url);
void sendMacQuit();

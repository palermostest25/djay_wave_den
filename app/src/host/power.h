#pragma once
// The computer's power, for Wave as the only screen (appliance mode): what the Start menu would do, had it one.
// Each returns why it couldn't, or an empty string.

#include <QString>

#include <cstdint>

namespace wave::host::power {

QString sleep();        // the computer's sleep (or, on a computer with only Modern Standby, its screen off: it then sleeps)
QString restart();
QString shutDown();
QString desktop();      // Windows' own desktop and taskbar (Explorer, started in this session if it isn't running)
bool desktopRunning();  // the taskbar is there
uint32_t lastInput();   // changes with every touch, key and mouse move in this session
QString signOut();      // this account's session ends: every app closes and Windows shows its sign-in screen

}  // namespace wave::host::power

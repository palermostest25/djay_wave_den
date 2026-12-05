// djay Wave on Rekordbox Wave's DJ account (Windows IoT): a small administrator window around dj-account.ps1, which
// copies Wave there and makes it what the account starts with, or gives the account back to Rekordbox Wave.
#pragma once

#include <QString>

namespace wave::djaccount {

QString open();   // starts that window, asking Windows for administrator rights; "" or why not
int run();        // "djay Wave.exe" --dj-account: the window itself

}  // namespace wave::djaccount

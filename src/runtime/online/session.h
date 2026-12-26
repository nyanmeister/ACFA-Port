// The process's online endpoint (online.h): started once at startup when [online] enabled is
// true in the settings. While it is not active the game is told what it was always told: no
// network, not signed in.
#pragma once
#include "common/settings_file.h"
#include "runtime/online/online.h"

namespace rt::online {

// Starts the endpoint from the settings; logs what it did. Without `enabled`, or when the UDP port
// cannot be opened, the session stays inactive.
void start_session(const acfa::settings::Online& s);
bool active();
Endpoint& endpoint();        // valid while active()
const Settings& identity();  // the player's id and name, and the rest of the endpoint's settings

}  // namespace rt::online

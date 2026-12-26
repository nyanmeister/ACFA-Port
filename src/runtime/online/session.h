// One endpoint for the life of the process. Guest sockets and NP contexts can outlive a session.
#pragma once
#include "common/settings_file.h"
#include "runtime/online/online.h"

namespace rt::online {

void start_session(const acfa::settings::Online& s);
bool set_online(bool on, std::string* error = nullptr);
bool active();
// In a room with other players: the game cannot be paused there.
bool in_room();
Endpoint& endpoint();
std::string session_status();  // for ONLINE NOW, including a startup error or local addresses

// HLE notifications enqueue guest calls on the sysutil thread.
void netctl_changed(bool on);
void np_changed(bool on);

}  // namespace rt::online

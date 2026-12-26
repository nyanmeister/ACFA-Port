#pragma once
#include <string>

#include "common/bytes.h"

namespace rt::online {

bool has_net_broker();
// Returns a bound UDP socket owned by the caller, or -1 with a reason.
int request_udp_socket(const std::string& bind, u16 port, std::string* local_addresses, std::string* error);

}  // namespace rt::online

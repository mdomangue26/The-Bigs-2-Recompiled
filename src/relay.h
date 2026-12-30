// thebigs2 - match relay, for hosts that cannot open ports.
//
// The joiner's game connects to a local port; from there we try the host
// directly and, if it doesn't answer, go through the OpenJam server's relay
// (the server's relevo_tb2.py, TCP + UDP 3662), which the host also dials out to.
// Carries the Game Room (TCP 51000), the lockstep link (UDP 1795/1796) and the
// pictures (UDP 51000). Nothing is changed for a game that accepts directly.

#pragma once

#include <cstdint>
#include <string>

namespace tb2::relay {

// Starts (once) the thread that waits at the relay while we host.
void WatchHosting();

// Joining the game of `host` (account name) at `peer_ip` (host byte order):
// the local TCP port the game must connect to on 127.0.0.1, or 0 to connect
// as usual (not signed in). Ends the previous join.
uint16_t Join(const std::string& host, uint32_t peer_ip);
void StopJoining();
uint16_t JoinPort();  // the port Join returned, or 0

// The lockstep link's target (host byte order). True if it goes through the
// relay: ip and port are replaced by the local end. A direct join only gets
// ip replaced by the host's real address.
bool RouteLink(uint32_t& ip, uint16_t& port);
// The joiner's pictures go here on 127.0.0.1 when relayed, else 0.
uint16_t PicturePort();

}  // namespace tb2::relay

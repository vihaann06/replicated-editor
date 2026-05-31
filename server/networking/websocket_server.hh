#pragma once

#include "cotamer/cotamer.hh"
#include "networking/bridge.hh"

// Listens on port 5050, accepts browser WebSocket upgrades (RFC 6455), and
// runs alongside netsim Paxos on the same cotamer driver. Uses bridge for
// future browser ↔ leader integration.

cotamer::task<> run_websocket_server(client_bridge& bridge);

// Listens on port 5050 and relays each complete websocket data message
// directly to all connected peers except the sender (no Paxos/log/bridge).
cotamer::task<> run_websocket_relay_server();

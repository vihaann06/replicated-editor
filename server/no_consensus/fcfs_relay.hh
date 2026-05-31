#pragma once

#include "networking/bridge.hh"
#include "cotamer/cotamer.hh"

// Single-node, no-consensus relay:
// consume websocket ingress blobs in arrival order and immediately queue them
// for websocket broadcast.
cotamer::task<> run_no_consensus_fcfs(client_bridge& bridge);

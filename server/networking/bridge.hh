#pragma once

#include "cotamer/cotamer.hh"
#include <cstdint>
#include <deque>
#include <vector>

// Shared state between the real WebSocket layer and the netsim Paxos leader.
// Both run as cotamer coroutines on the same driver.

struct client_bridge {
    std::deque<std::vector<std::uint8_t>> incoming_blobs; // browser → Paxos
    std::deque<std::vector<std::uint8_t>> outgoing_blobs; // Paxos → browsers
    std::vector<std::vector<std::uint8_t>> committed_blob_log; // ordered committed history
    cotamer::event incoming_ready; // triggered when the browser sends a blob
    cotamer::event outgoing_ready; // triggered when Paxos commits a blob
};

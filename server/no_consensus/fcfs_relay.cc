#include "no_consensus/fcfs_relay.hh"

namespace cot = cotamer;

cot::task<> run_no_consensus_fcfs(client_bridge& bridge) {
    while (true) {
        bridge.incoming_ready.arm();
        co_await bridge.incoming_ready;

        while (!bridge.incoming_blobs.empty()) {
            bridge.outgoing_blobs.push_back(std::move(bridge.incoming_blobs.front()));
            bridge.incoming_blobs.pop_front();
            bridge.outgoing_ready.trigger();
        }
    }
}

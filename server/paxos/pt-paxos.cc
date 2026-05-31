#include "lockseq_model.hh"
#include "no_consensus/fcfs_relay.hh"
#include "networking/bridge.hh"
#include "networking/websocket_server.hh"
#include "pancydb.hh"
#include "netsim.hh"
#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <variant>
#include <vector>

namespace cot = cotamer;
using namespace std::chrono_literals;

// testinfo
//    Holds configuration information about this test.

struct testinfo {
    random_source randomness;
    double loss = 0.0;
    bool verbose = false;
    bool print_db = false;
    size_t nreplicas = 3;
    size_t initial_leader = 0;
    int failure_scenario = 0; // 0=none, 1=permanent, 2=temporary, 3=split brain, 4=random, 5=unstable leader mixed

    template <typename T>
    void configure_port(netsim::port<T>& port) {
        port.set_verbose(verbose);
    }
    template <typename T>
    void configure_channel(netsim::channel<T>& chan) {
        chan.set_loss(loss);
        chan.set_verbose(verbose);
    }
    template <typename T>
    void configure_quiet_channel(netsim::channel<T>& chan) {
        chan.set_loss(loss);
    }
};


// pt_paxos_replica, pt_paxos_instance
//    Manage a test of a Paxos-based Pancy service.

struct pt_paxos_instance;

using paxos_slot = uint64_t;

// Phase 3: messages now carry round numbers for leader election safety.
// Probe/Prepare messages implement the Multi-Paxos view change protocol.

struct paxos_propose {
    uint64_t round;
    paxos_slot start_slot;
    paxos_slot proposed_length;
    std::vector<std::tuple<paxos_slot, pancy::request,
                          std::optional<std::vector<std::uint8_t>>>>
        suffix;
    paxos_slot decided_length;
    paxos_slot truncate_before;
};

struct paxos_ack {
    uint64_t round;
    size_t from_replica;
    paxos_slot acked_length;
    paxos_slot applied_length;
};

struct paxos_decide {
    uint64_t round;
    paxos_slot decided_length;
    paxos_slot truncate_before;
};

struct paxos_probe {
    size_t from_replica;
    uint64_t round;
};

struct paxos_prepare {
    size_t from_replica;
    uint64_t round;
    uint64_t ack_round;
    paxos_slot known_length;
    paxos_slot decided_length;
    paxos_slot truncate_before;
    std::vector<std::tuple<paxos_slot, uint64_t, pancy::request,
                         std::optional<std::vector<std::uint8_t>>>>
        entries;
};

using paxos_message = std::variant<paxos_propose, paxos_ack, paxos_decide,
                                    paxos_probe, paxos_prepare>;

namespace netsim {
template <>
struct message_traits<paxos_message> {
    static std::string print_transform(const paxos_message& m) {
        return std::visit([](const auto& msg) -> std::string {
            using M = std::decay_t<decltype(msg)>;
            if constexpr (std::is_same_v<M, paxos_propose>) {
                return std::format("PROPOSE(r={},start={},prop={},n={},dec={},trunc={})",
                                   msg.round, msg.start_slot, msg.proposed_length,
                                   msg.suffix.size(),
                                   msg.decided_length, msg.truncate_before);
            } else if constexpr (std::is_same_v<M, paxos_ack>) {
                return std::format("ACK(r={},from={},known={},applied={})",
                                   msg.round, msg.from_replica,
                                   msg.acked_length, msg.applied_length);
            } else if constexpr (std::is_same_v<M, paxos_decide>) {
                return std::format("DECIDE(r={},dec={},trunc={})",
                                   msg.round, msg.decided_length,
                                   msg.truncate_before);
            } else if constexpr (std::is_same_v<M, paxos_probe>) {
                return std::format("PROBE(from={},r={})",
                                   msg.from_replica, msg.round);
            } else {
                return std::format("PREPARE(from={},r={},ar={},known={},dec={},entries={})",
                                   msg.from_replica, msg.round, msg.ack_round,
                                   msg.known_length, msg.decided_length,
                                   msg.entries.size());
            }
        }, m);
    }
};
}

struct paxos_log_entry {
    pancy::request request;
    uint64_t accepted_round = 0;
    bool decided = false;
    bool applied = false;
    std::optional<pancy::response> response;
    std::optional<std::vector<std::uint8_t>> blob; // WebSocket Yjs; nullopt for KV
};

struct request_key {
    uint64_t serial = 0;
    bool operator==(const request_key&) const = default;
};

struct request_key_hash {
    size_t operator()(const request_key& k) const noexcept {
        return std::hash<uint64_t>{}(k.serial);
    }
};

static inline request_key make_request_key(const pancy::request& req) {
    return request_key{pancy::message_serial(req)};
}

struct pt_paxos_instance;

struct pt_paxos_replica {
    size_t index_;
    size_t nreplicas_;
    size_t leader_index_;
    random_source& randomness_;
    netsim::port<pancy::request> from_clients_;
    netsim::port<paxos_message> from_replicas_;
    netsim::channel<pancy::response> to_clients_;
    std::vector<std::unique_ptr<netsim::channel<paxos_message>>> to_replicas_;
    pancy::pancydb db_;
    std::unordered_map<paxos_slot, paxos_log_entry> log_;
    paxos_slot next_slot_ = 1;
    paxos_slot known_length_ = 0;
    paxos_slot decided_length_ = 0;
    paxos_slot applied_length_ = 0;
    paxos_slot replied_length_ = 0;
    paxos_slot truncate_before_ = 1;
    std::unordered_map<paxos_slot, std::unordered_set<size_t>> acked_by_;
    std::vector<paxos_slot> replica_known_length_;
    std::vector<paxos_slot> replica_applied_length_;
    // Deduplication tables:
    // - completed_request_cache_: persistent across truncation, filled on apply
    // - in_flight_request_keys_: leader-local requests accepted but not completed
    std::unordered_map<request_key, pancy::response, request_key_hash>
        completed_request_cache_;
    std::unordered_set<request_key, request_key_hash>
        in_flight_request_keys_;

    // Phase 3: round tracking for Multi-Paxos leader election
    uint64_t round_ = 0;       // pr_s: highest probe round seen
    uint64_t ack_round_ = 0;   // ar_s: round of last accepted proposal
    // Phase 3: election state
    bool election_in_progress_ = false;
    uint64_t election_round_ = 0;
    std::unordered_map<size_t, paxos_prepare> prepare_responses_;

    [[maybe_unused]] client_bridge* bridge_ = nullptr;
    pt_paxos_instance* inst_ = nullptr;
    uint64_t next_bridge_blob_serial_ = (1ULL << 62);

    pt_paxos_replica(size_t index, size_t nreplicas, random_source&);
    void initialize(pt_paxos_instance&);
    void apply_decided_prefix();
    void update_known_length();
    void truncate_log(paxos_slot upto);
    paxos_slot gc_watermark() const;
    uint64_t next_round();
    paxos_prepare make_prepare(uint64_t round);

    cot::task<> run();
};

struct pt_paxos_instance {
    testinfo& tester;
    client_model& clients;
    client_bridge* bridge_ = nullptr;
    std::deque<std::vector<std::uint8_t>> pending_bridge_blobs;
    cot::event pending_bridge_blobs_event;
    std::vector<std::unique_ptr<pt_paxos_replica>> replicas;

    pt_paxos_instance(testinfo&, client_model&, client_bridge* bridge = nullptr);
};


// Configuration and initialization

pt_paxos_replica::pt_paxos_replica(size_t index, size_t nreplicas, random_source& randomness)
    : index_(index),
      nreplicas_(nreplicas),
      randomness_(randomness),
      from_clients_(randomness, std::format("R{}", index_)),
      from_replicas_(randomness, std::format("R{}/r", index_)),
      to_clients_(randomness, from_clients_.id()),
      to_replicas_(nreplicas) {
    for (size_t s = 0UL; s != nreplicas_; ++s) {
        to_replicas_[s].reset(new netsim::channel<paxos_message>(
            randomness, from_clients_.id()
        ));
    }
}

void pt_paxos_replica::initialize(pt_paxos_instance& inst) {
    inst_ = &inst;
    bridge_ = inst.bridge_;
    leader_index_ = inst.tester.initial_leader;
    inst.clients.connect_replica(index_, from_clients_, to_clients_);
    inst.tester.configure_port(from_clients_);
    inst.tester.configure_port(from_replicas_);
    inst.tester.configure_channel(to_clients_);
    inst.tester.configure_quiet_channel(inst.clients.request_channel(index_));
    for (size_t s = 0UL; s != nreplicas_; ++s) {
        to_replicas_[s]->connect(inst.replicas[s]->from_replicas_);
        inst.tester.configure_channel(*to_replicas_[s]);
    }
    replica_known_length_.assign(nreplicas_, 0);
    replica_applied_length_.assign(nreplicas_, 0);
}

pt_paxos_instance::pt_paxos_instance(testinfo& tester, client_model& clients,
                                       client_bridge* bridge)
    : tester(tester), clients(clients), bridge_(bridge), replicas(tester.nreplicas) {
    for (size_t s = 0UL; s != tester.nreplicas; ++s) {
        replicas[s].reset(new pt_paxos_replica(s, tester.nreplicas, tester.randomness));
    }
    for (size_t s = 0UL; s != tester.nreplicas; ++s) {
        replicas[s]->initialize(*this);
    }
}



// ********** PANCY SERVICE CODE **********

void pt_paxos_replica::apply_decided_prefix() {
    while (applied_length_ < decided_length_) {
        paxos_slot next = applied_length_ + 1;
        if (next < truncate_before_) {
            applied_length_ = next;
            continue;
        }
        auto it = log_.find(next);
        if (it == log_.end()) {
            break;
        }
        auto& e = it->second;
        if (!e.decided || e.applied) {
            break;
        }
        request_key key = make_request_key(e.request);
        if (e.blob) {
            in_flight_request_keys_.erase(key);
            e.applied = true;
            applied_length_ = next;
            if (bridge_) {
                bridge_->committed_blob_log.push_back(*e.blob);
                bridge_->outgoing_blobs.push_back(std::move(*e.blob));
                e.blob.reset();
                bridge_->outgoing_ready.trigger();
            }
            continue;
        }
        e.response = db_.process_req(e.request);
        completed_request_cache_[key] = *e.response;
        in_flight_request_keys_.erase(key);
        e.applied = true;
        applied_length_ = next;
    }
}

void pt_paxos_replica::update_known_length() {
    while (known_length_ + 1 < truncate_before_) {
        ++known_length_;
    }
    while (true) {
        paxos_slot next = known_length_ + 1;
        if (next < truncate_before_) {
            ++known_length_;
            continue;
        }
        if (log_.contains(next)) {
            ++known_length_;
        } else {
            break;
        }
    }
}

void pt_paxos_replica::truncate_log(paxos_slot upto) {
    if (upto + 1 <= truncate_before_) {
        return;
    }
    for (paxos_slot s = truncate_before_; s <= upto; ++s) {
        log_.erase(s);
        acked_by_.erase(s);
    }
    truncate_before_ = upto + 1;
    known_length_ = std::max(known_length_, upto);
    decided_length_ = std::max(decided_length_, upto);
    applied_length_ = std::max(applied_length_, upto);
}

paxos_slot pt_paxos_replica::gc_watermark() const {
    paxos_slot w = std::min(applied_length_, replied_length_);
    for (size_t s = 0; s != replica_applied_length_.size(); ++s) {
        w = std::min(w, replica_applied_length_[s]);
    }
    return w;
}

// Compute next unique round for this replica: round = epoch * nreplicas + index
uint64_t pt_paxos_replica::next_round() {
    uint64_t epoch = round_ / nreplicas_ + 1;
    return epoch * nreplicas_ + index_;
}

// Build a PREPARE response containing this replica's current state
paxos_prepare pt_paxos_replica::make_prepare(uint64_t round) {
    paxos_prepare prep;
    prep.from_replica = index_;
    prep.round = round;
    prep.ack_round = ack_round_;
    prep.known_length = known_length_;
    prep.decided_length = std::min(decided_length_, known_length_);
    prep.truncate_before = truncate_before_;
    for (auto& [slot, entry] : log_) {
        if (slot >= truncate_before_ && slot <= known_length_) {
            prep.entries.emplace_back(slot, entry.accepted_round, entry.request,
                                      entry.blob);
        }
    }
    return prep;
}

cot::task<> pt_paxos_replica::run() {
    const size_t majority = nreplicas_ / 2 + 1;
    static constexpr auto resend_interval = 200ms;
    static constexpr auto batch_interval = 5ms;
    static constexpr size_t max_batch_size = 16;

    try {
        auto random_fd_timeout = [&]() {
            return std::chrono::milliseconds(randomness_.uniform(800, 1500));
        };
        auto fd_deadline = cot::steady_now() + random_fd_timeout();
        auto resend_deadline = cot::steady_now() + resend_interval;
        std::deque<pancy::request> leader_pending_requests;
        using steady_tp = decltype(cot::steady_now());
        std::optional<steady_tp> batch_deadline;

        // Leader helper: send a contiguous suffix to one follower
        auto leader_send_suffix_to = [&](size_t follower,
                                         paxos_slot start_slot,
                                         bool force_round_sync = false) -> cot::task<> {
            start_slot = std::max(start_slot, truncate_before_);
            if (start_slot > known_length_ && !force_round_sync) {
                co_await to_replicas_[follower]->send(paxos_decide{
                    round_, decided_length_, truncate_before_
                });
                co_return;
            }

            std::vector<std::tuple<paxos_slot, pancy::request,
                                 std::optional<std::vector<std::uint8_t>>>>
                suffix;
            for (paxos_slot s = start_slot; s <= known_length_; ++s) {
                auto it = log_.find(s);
                if (it == log_.end()) {
                    break;
                }
                suffix.emplace_back(s, it->second.request, it->second.blob);
            }
            if (!suffix.empty() || force_round_sync) {
                paxos_slot proposed_length =
                    suffix.empty() ? known_length_ : std::get<0>(suffix.back());
                co_await to_replicas_[follower]->send(paxos_propose{
                    round_, start_slot, proposed_length, std::move(suffix),
                    decided_length_, truncate_before_
                });
            }
            co_await to_replicas_[follower]->send(paxos_decide{
                round_, decided_length_, truncate_before_
            });
        };

        // Leader helper: canonical resend for round robustness.
        // Send leader's accepted suffix to every follower, not just lagging ones.
        auto leader_resend_to = [&](size_t follower) -> cot::task<> {
            co_await leader_send_suffix_to(follower, truncate_before_, true);
        };

        // Leader helper: flush pending client requests as one batch.
        auto leader_flush_pending = [&]() -> cot::task<> {
            if (leader_pending_requests.empty()) {
                batch_deadline.reset();
                co_return;
            }

            paxos_slot first_slot = 0;
            size_t added = 0;
            while (!leader_pending_requests.empty() && added < max_batch_size) {
                pancy::request req = std::move(leader_pending_requests.front());
                leader_pending_requests.pop_front();

                paxos_slot slot = next_slot_;
                while (log_.contains(slot)) ++slot;
                next_slot_ = slot + 1;
                log_.emplace(slot, paxos_log_entry{
                    req, round_, false, false, std::nullopt, std::nullopt
                });
                acked_by_[slot].insert(index_);
                if (added == 0) {
                    first_slot = slot;
                }
                ++added;
            }

            update_known_length();
            replica_known_length_[index_] = known_length_;
            if (!leader_pending_requests.empty()) {
                batch_deadline = cot::steady_now() + batch_interval;
            } else {
                batch_deadline.reset();
            }

            for (size_t s = 0; s != nreplicas_; ++s) {
                if (s == index_) continue;
                co_await leader_send_suffix_to(s, first_slot);
            }
        };

        // Leader helper: advance decided_length via majority acks
        auto leader_advance_decisions = [&]() {
            while (decided_length_ < known_length_) {
                paxos_slot s = decided_length_ + 1;
                auto it = acked_by_.find(s);
                if (it == acked_by_.end() || it->second.size() < majority) break;
                auto le = log_.find(s);
                if (le == log_.end()) break;
                le->second.decided = true;
                decided_length_ = s;
            }
            apply_decided_prefix();
        };

        // Leader helper: send client responses for newly applied entries
        auto send_client_responses = [&]() -> cot::task<> {
            while (replied_length_ < applied_length_) {
                paxos_slot s = replied_length_ + 1;
                if (s < truncate_before_) {
                    replied_length_ = s;
                    continue;
                }
                auto it = log_.find(s);
                if (it == log_.end() || !it->second.applied) {
                    break;
                }
                if (it->second.blob) {
                    replied_length_ = s;
                    continue;
                }
                if (!it->second.response) {
                    break;
                }
                co_await to_clients_.send(*it->second.response);
                replied_length_ = s;
            }
        };

        auto discard_undecided_suffix = [&](paxos_slot from_slot) {
            if (from_slot < truncate_before_) {
                from_slot = truncate_before_;
            }
            for (auto it = log_.begin(); it != log_.end(); ) {
                if (it->first >= from_slot && !it->second.decided) {
                    acked_by_.erase(it->first);
                    it = log_.erase(it);
                } else {
                    ++it;
                }
            }
            if (known_length_ >= from_slot) {
                known_length_ = from_slot - 1;
            }
        };

        // Helper: step down when seeing a higher round
        auto step_down = [&](uint64_t new_round, size_t new_leader) {
            round_ = new_round;
            leader_index_ = new_leader;
            leader_pending_requests.clear();
            batch_deadline.reset();
            in_flight_request_keys_.clear();
            if (election_in_progress_ && election_round_ != new_round) {
                election_in_progress_ = false;
                prepare_responses_.clear();
            }
        };

        auto arm_failure_detector = [&]() {
            fd_deadline = cot::steady_now() + random_fd_timeout();
        };

        // Helper: start a leader election
        auto start_election = [&]() -> cot::task<> {
            uint64_t new_round = next_round();
            round_ = new_round;
            election_in_progress_ = true;
            election_round_ = new_round;
            prepare_responses_.clear();
            arm_failure_detector();
            // Include our own PREPARE response
            prepare_responses_[index_] = make_prepare(new_round);
            // Tentatively point leader to ourselves for redirections
            leader_index_ = index_;
            // Send PROBE to all other replicas
            for (size_t s = 0; s != nreplicas_; ++s) {
                if (s == index_) continue;
                co_await to_replicas_[s]->send(
                    paxos_message{paxos_probe{index_, new_round}});
            }
        };

        // Helper: complete election after collecting majority PREPAREs.
        // For each slot, adopt the value with the highest accepted_round seen
        // across PREPARE responses (Paxos phase-1 rule).
        auto complete_election = [&]() {
            paxos_slot max_decided = decided_length_;
            paxos_slot max_known = known_length_;
            paxos_slot max_truncate_before = truncate_before_;
            std::unordered_map<
                paxos_slot,
                std::tuple<uint64_t, pancy::request,
                           std::optional<std::vector<std::uint8_t>>>>
                best_entry_by_slot;
            for (auto& [_, p] : prepare_responses_) {
                max_decided = std::max(max_decided, p.decided_length);
                max_known = std::max(max_known, p.known_length);
                max_truncate_before = std::max(max_truncate_before,
                                               p.truncate_before);
                for (auto& [slot, accepted_round, req, blob] : p.entries) {
                    if (slot < max_truncate_before) continue;
                    auto it = best_entry_by_slot.find(slot);
                    if (it == best_entry_by_slot.end()
                        || accepted_round > std::get<0>(it->second)) {
                        best_entry_by_slot[slot] = {accepted_round, req, blob};
                    }
                }
            }

            // Adopt truncation from quorum knowledge.
            if (max_truncate_before > truncate_before_) {
                truncate_log(max_truncate_before - 1);
            }

            // Clear undecided entries (may conflict with new round's entries)
            for (auto it = log_.begin(); it != log_.end(); ) {
                if (it->first >= truncate_before_ && !it->second.decided) {
                    it = log_.erase(it);
                } else {
                    ++it;
                }
            }
            // Insert authoritative per-slot adopted entries.
            for (auto& [slot, best] : best_entry_by_slot) {
                if (slot < truncate_before_) continue;
                if (!log_.contains(slot)) {
                    const auto& [accepted_round, req, blob] = best;
                    log_.emplace(slot, paxos_log_entry{
                        req, accepted_round, false, false, std::nullopt, blob
                    });
                }
            }

            // Update lengths
            known_length_ = std::max(known_length_, max_known);
            update_known_length();
            decided_length_ = std::min(max_decided, known_length_);
            // Set next_slot past ALL entries in the log to avoid overlap
            next_slot_ = std::max(next_slot_, known_length_ + 1);
            for (auto& [slot, _] : log_) {
                next_slot_ = std::max(next_slot_, slot + 1);
            }

            // Mark decided entries
            for (paxos_slot s = std::max(truncate_before_, applied_length_ + 1);
                 s <= decided_length_; ++s) {
                auto it = log_.find(s);
                if (it != log_.end()) {
                    it->second.decided = true;
                }
            }
            apply_decided_prefix();

            // Set round state: we are now the leader in this round
            leader_index_ = index_;
            ack_round_ = round_;
            // Our adopted undecided suffix is now this round's proposal set.
            // Record local acceptance in the new round so quorum accounting
            // doesn't mix old-round accepted entries with this round.
            for (paxos_slot s = std::max(truncate_before_, decided_length_ + 1);
                 s < next_slot_; ++s) {
                auto it = log_.find(s);
                if (it != log_.end() && !it->second.decided) {
                    it->second.accepted_round = round_;
                }
            }

            // Reset ack tracking: only we have acked our own entries
            acked_by_.clear();
            for (paxos_slot s = std::max(truncate_before_, decided_length_ + 1);
                 s < next_slot_; ++s) {
                auto it = log_.find(s);
                if (it != log_.end() && it->second.accepted_round == round_) {
                    acked_by_[s].insert(index_);
                }
            }

            // Reset replica progress tracking
            replica_known_length_.assign(nreplicas_, 0);
            replica_applied_length_.assign(nreplicas_, 0);
            for (auto& [rid, prep] : prepare_responses_) {
                replica_known_length_[rid] = std::min(prep.known_length,
                                                      known_length_);
            }
            replica_known_length_[index_] = known_length_;
            replica_applied_length_[index_] = applied_length_;

            election_in_progress_ = false;
            prepare_responses_.clear();
        };

        // Helper: process a PROPOSE as a follower
        auto handle_propose = [&](const paxos_propose& prop) -> cot::task<> {
            if (prop.truncate_before > truncate_before_) {
                truncate_log(prop.truncate_before - 1);
            }
            uint64_t previous_ack_round = ack_round_;
            if (prop.round > previous_ack_round) {
                discard_undecided_suffix(prop.start_slot);
            }
            ack_round_ = prop.round;

            paxos_slot expected = std::max(known_length_ + 1, truncate_before_);
            if (prop.start_slot > expected) {
                co_await to_replicas_[leader_index_]->send(paxos_ack{
                    ack_round_, index_, known_length_, applied_length_
                });
                co_return;
            }

            for (const auto& [slot, request, blob] : prop.suffix) {
                if (slot < expected) {
                    continue;
                }
                if (slot != expected) {
                    // Reject non-contiguous suffixes (no holes).
                    break;
                }
                auto it = log_.find(slot);
                if (it == log_.end()) {
                    log_.emplace(slot, paxos_log_entry{
                        request, prop.round, false, false, std::nullopt, blob
                    });
                } else if (!it->second.decided) {
                    // Overwrite only undecided entries.
                    it->second.request = request;
                    it->second.blob = blob;
                    it->second.accepted_round = prop.round;
                }
                ++expected;
            }
            if (expected > 0) {
                known_length_ = std::max(known_length_, expected - 1);
            }
            update_known_length();
            paxos_slot target_decided =
                std::min(prop.decided_length, known_length_);
            paxos_slot safe_decided = decided_length_;
            while (safe_decided < target_decided) {
                paxos_slot next = safe_decided + 1;
                auto it = log_.find(next);
                if (it == log_.end() || it->second.accepted_round != prop.round) {
                    break;
                }
                ++safe_decided;
            }
            decided_length_ = std::max(decided_length_, safe_decided);
            for (paxos_slot s = std::max(truncate_before_, applied_length_ + 1);
                 s <= decided_length_; ++s) {
                auto it = log_.find(s);
                if (it != log_.end()) {
                    it->second.decided = true;
                }
            }
            apply_decided_prefix();
            co_await to_replicas_[leader_index_]->send(paxos_ack{
                ack_round_, index_, known_length_, applied_length_
            });
        };

        // Helper: process a DECIDE as a follower
        auto handle_decide = [&](const paxos_decide& dec) -> cot::task<> {
            if (dec.truncate_before > truncate_before_) {
                truncate_log(dec.truncate_before - 1);
            }
            update_known_length();
            paxos_slot target_decided =
                std::min(dec.decided_length, known_length_);
            paxos_slot safe_decided = decided_length_;
            while (safe_decided < target_decided) {
                paxos_slot next = safe_decided + 1;
                auto it = log_.find(next);
                if (it == log_.end() || it->second.accepted_round != dec.round) {
                    break;
                }
                ++safe_decided;
            }
            decided_length_ = std::max(decided_length_, safe_decided);
            for (paxos_slot s = std::max(truncate_before_, applied_length_ + 1);
                 s <= decided_length_; ++s) {
                auto it = log_.find(s);
                if (it != log_.end()) {
                    it->second.decided = true;
                }
            }
            apply_decided_prefix();
            co_await to_replicas_[leader_index_]->send(paxos_ack{
                ack_round_, index_, known_length_, applied_length_
            });
        };

        while (true) {
            bool am_leader = (index_ == leader_index_) && !election_in_progress_;

            if (am_leader) {
                // ===== LEADER LOGIC =====
                auto leader_wait = resend_deadline > cot::steady_now()
                    ? resend_deadline - cot::steady_now()
                    : cot::duration::zero();
                if (batch_deadline) {
                    auto bw = *batch_deadline > cot::steady_now()
                        ? *batch_deadline - cot::steady_now()
                        : cot::duration::zero();
                    if (bw < leader_wait) {
                        leader_wait = bw;
                    }
                }
                if (inst_->bridge_) {
                    inst_->pending_bridge_blobs_event.arm();
                    // Blobs may have been moved to pending_bridge_blobs while we were
                    // not waiting on first (e.g. inside co_await send). A trigger on the
                    // old event body is dropped when arm() replaces a triggered body;
                    // re-signal so first() observes index 2 when the queue is non-empty.
                    if (!inst_->pending_bridge_blobs.empty()) {
                        inst_->pending_bridge_blobs_event.trigger();
                    }
                }
                auto lev = co_await cot::first(
                    from_clients_.receive_with_id(),
                    from_replicas_.receive_with_id(),
                    inst_->pending_bridge_blobs_event,
                    cot::after(leader_wait));

                if (lev.index() == 0) {
                    // Client request: enqueue for batching.
                    auto req = std::get<0>(lev).first;
                    request_key key = make_request_key(req);
                    // Fast path: completed duplicate, reply immediately.
                    auto cit = completed_request_cache_.find(key);
                    if (cit != completed_request_cache_.end()) {
                        co_await to_clients_.send(cit->second);
                        goto leader_respond;
                    }
                    // Coalesce retries already accepted by this leader.
                    if (in_flight_request_keys_.contains(key)) {
                        goto leader_respond;
                    }
                    in_flight_request_keys_.insert(key);
                    bool was_empty = leader_pending_requests.empty();
                    leader_pending_requests.push_back(std::move(req));
                    if (was_empty) {
                        batch_deadline = cot::steady_now() + batch_interval;
                    }
                    if (leader_pending_requests.size() >= max_batch_size) {
                        co_await leader_flush_pending();
                    }
                } else if (lev.index() == 1) {
                    auto msg = std::get<1>(lev).first;

                    if (auto* probe = std::get_if<paxos_probe>(&msg)) {
                        if (probe->round > round_) {
                            // Higher round: step down, respond with PREPARE
                            auto prep = make_prepare(probe->round);
                            step_down(probe->round, probe->from_replica);
                            arm_failure_detector();
                            co_await to_replicas_[probe->from_replica]->send(
                                paxos_message{std::move(prep)});
                            continue;
                        }
                    } else if (auto* ack = std::get_if<paxos_ack>(&msg)) {
                        if (ack->round != round_
                            || ack->from_replica >= nreplicas_) {
                            goto leader_respond;
                        }
                        replica_known_length_[ack->from_replica] =
                            std::max(replica_known_length_[ack->from_replica],
                                     ack->acked_length);
                        replica_applied_length_[ack->from_replica] =
                            std::max(replica_applied_length_[ack->from_replica],
                                     ack->applied_length);

                        paxos_slot upto = std::min(ack->acked_length,
                                                    known_length_);
                        for (paxos_slot s =
                                 std::max(decided_length_ + 1, truncate_before_);
                             s <= upto; ++s) {
                            auto le = log_.find(s);
                            if (le != log_.end()
                                && le->second.accepted_round == round_) {
                                acked_by_[s].insert(ack->from_replica);
                            }
                        }

                        leader_advance_decisions();
                        replica_applied_length_[index_] = applied_length_;

                        paxos_slot w = gc_watermark();
                        if (w >= truncate_before_) {
                            truncate_log(w);
                        }
                    } else if (auto* prop = std::get_if<paxos_propose>(&msg)) {
                        // PROPOSE from a newer leader
                        if (prop->round > round_) {
                            size_t new_leader = prop->round % nreplicas_;
                            step_down(prop->round, new_leader);
                            arm_failure_detector();
                            co_await handle_propose(*prop);
                            continue;
                        }
                    } else if (auto* dec = std::get_if<paxos_decide>(&msg)) {
                        // DECIDE from a newer leader
                        if (dec->round > round_) {
                            size_t new_leader = dec->round % nreplicas_;
                            step_down(dec->round, new_leader);
                            arm_failure_detector();
                            continue;
                        }
                        if (dec->round == ack_round_) {
                            co_await handle_decide(*dec);
                            continue;
                        }
                    }
                } else if (lev.index() == 2) {
                    while (!inst_->pending_bridge_blobs.empty()) {
                        auto blob = std::move(inst_->pending_bridge_blobs.front());
                        inst_->pending_bridge_blobs.pop_front();
                        pancy::request req = pancy::request{pancy::get_request{
                            {++next_bridge_blob_serial_}, ""}};
                        request_key key = make_request_key(req);
                        if (in_flight_request_keys_.contains(key)) {
                            goto leader_respond;
                        }
                        in_flight_request_keys_.insert(key);
                        paxos_slot slot = next_slot_;
                        while (log_.contains(slot)) {
                            ++slot;
                        }
                        next_slot_ = slot + 1;
                        const paxos_slot first_slot = slot;
                        std::println(std::cerr,
                            "[Paxos] leader replica {}: replicating bridge blob ({} bytes) "
                            "→ log slot {} (round {})",
                            index_, blob.size(), first_slot, round_);
                        log_.emplace(slot, paxos_log_entry{std::move(req), round_,
                            false, false, std::nullopt, std::move(blob)});
                        acked_by_[slot].insert(index_);
                        update_known_length();
                        replica_known_length_[index_] = known_length_;
                        for (size_t s = 0; s != nreplicas_; ++s) {
                            if (s == index_) continue;
                            co_await leader_send_suffix_to(s, first_slot);
                        }
                    }
                } else if (lev.index() == 3) {
                    auto now = cot::steady_now();
                    if (batch_deadline && now >= *batch_deadline) {
                        co_await leader_flush_pending();
                    }
                    // Resend timer: catch up all followers
                    if (now >= resend_deadline) {
                        for (size_t s = 0; s != nreplicas_; ++s) {
                            if (s == index_) continue;
                            co_await leader_resend_to(s);
                        }
                        resend_deadline = now + resend_interval;
                    }
                }

            leader_respond:
                // Send responses for applied entries
                co_await send_client_responses();

            } else {
                // ===== NON-LEADER / ELECTION LOGIC =====
                auto now = cot::steady_now();
                auto fd_timeout = fd_deadline > now
                    ? fd_deadline - now
                    : cot::duration::zero();

                auto ret = co_await cot::first(
                    from_clients_.receive_with_id(),
                    from_replicas_.receive_with_id(),
                    cot::after(fd_timeout)
                );

                if (ret.index() == 0) {
                    // Client request: redirect to current leader
                    auto req = std::get<0>(ret).first;
                    co_await to_clients_.send(pancy::redirection_response{
                        pancy::response_header(req, pancy::errc::redirect),
                        leader_index_
                    });
                    continue;
                }

                if (ret.index() == 2) {
                    // Failure detector timeout: start election
                    co_await start_election();
                    continue;
                }

                // Replica message
                auto msg = std::get<1>(ret).first;

                if (auto* probe = std::get_if<paxos_probe>(&msg)) {
                    if (probe->round > round_) {
                        auto prep = make_prepare(probe->round);
                        step_down(probe->round, probe->from_replica);
                        arm_failure_detector();
                        co_await to_replicas_[probe->from_replica]->send(
                            paxos_message{std::move(prep)});
                    }
                } else if (auto* prep = std::get_if<paxos_prepare>(&msg)) {
                    // Collect PREPAREs during our election
                    if (election_in_progress_
                        && prep->round == election_round_) {
                        arm_failure_detector();
                        prepare_responses_[prep->from_replica] = *prep;
                        if (prepare_responses_.size() >= majority) {
                            complete_election();
                            // Immediately sync followers
                            for (size_t s = 0; s != nreplicas_; ++s) {
                                if (s == index_) continue;
                                co_await leader_resend_to(s);
                            }
                        }
                    }
                } else if (auto* prop = std::get_if<paxos_propose>(&msg)) {
                    if (prop->round < round_) continue; // stale
                    if (prop->round > round_) {
                        size_t new_leader = prop->round % nreplicas_;
                        step_down(prop->round, new_leader);
                    } else {
                        // Same round: update leader_index in case we
                        // learned this round via PROBE but not who leads
                        leader_index_ = prop->round % nreplicas_;
                    }
                    arm_failure_detector();
                    co_await handle_propose(*prop);
                } else if (auto* dec = std::get_if<paxos_decide>(&msg)) {
                    if (dec->round > round_) {
                        step_down(dec->round, dec->round % nreplicas_);
                    }
                    if (dec->round != ack_round_) continue;
                    arm_failure_detector();
                    co_await handle_decide(*dec);
                }
            }
        }
    } catch (const cotamer::detail::clearing_exception&) {
        co_return;
    }
}

// ******** end Pancy service code ********



// Failure schedule helpers

static void fail_replica(pt_paxos_instance& inst, size_t idx) {
    size_t n = inst.replicas.size();
    for (size_t i = 0; i < n; ++i) {
        inst.replicas[idx]->to_replicas_[i]->set_loss(1.0);
        inst.replicas[i]->to_replicas_[idx]->set_loss(1.0);
    }
    inst.clients.request_channel(idx).set_loss(1.0);
    inst.replicas[idx]->to_clients_.set_loss(1.0);
}

static void recover_replica(pt_paxos_instance& inst, size_t idx, double base_loss) {
    size_t n = inst.replicas.size();
    for (size_t i = 0; i < n; ++i) {
        inst.replicas[idx]->to_replicas_[i]->set_loss(base_loss);
        inst.replicas[i]->to_replicas_[idx]->set_loss(base_loss);
    }
    inst.clients.request_channel(idx).set_loss(base_loss);
    inst.replicas[idx]->to_clients_.set_loss(base_loss);
}

static void set_replica_channel_loss(pt_paxos_instance& inst, size_t idx, double loss) {
    size_t n = inst.replicas.size();
    for (size_t i = 0; i < n; ++i) {
        inst.replicas[idx]->to_replicas_[i]->set_loss(loss);
        inst.replicas[i]->to_replicas_[idx]->set_loss(loss);
    }
    inst.clients.request_channel(idx).set_loss(loss);
    inst.replicas[idx]->to_clients_.set_loss(loss);
}

static void set_partition_loss(pt_paxos_instance& inst,
                               const std::vector<size_t>& left,
                               const std::vector<size_t>& right,
                               double loss) {
    for (size_t l : left) {
        for (size_t r : right) {
            inst.replicas[l]->to_replicas_[r]->set_loss(loss);
            inst.replicas[r]->to_replicas_[l]->set_loss(loss);
        }
    }
}


// Failure schedule coroutines

// Scenario 1: permanent leader failure
cot::task<> failure_permanent_leader(pt_paxos_instance& inst, cot::duration after) {
    co_await cot::after(after);
    fail_replica(inst, inst.tester.initial_leader);
}

// Scenario 2: temporary leader failure
cot::task<> failure_temporary_leader(pt_paxos_instance& inst,
                                      cot::duration fail_after,
                                      cot::duration down_duration) {
    co_await cot::after(fail_after);
    fail_replica(inst, inst.tester.initial_leader);
    co_await cot::after(down_duration);
    recover_replica(inst, inst.tester.initial_leader, inst.tester.loss);
}

// Scenario 3: network partition (split brain)
cot::task<> failure_split_brain(pt_paxos_instance& inst,
                                 cot::duration after,
                                 cot::duration duration) {
    co_await cot::after(after);
    size_t n = inst.replicas.size();
    size_t mid = n / 2;
    // Partition: [0, mid) <-> [mid, n) links set to 100% loss
    for (size_t i = 0; i < mid; ++i) {
        for (size_t j = mid; j < n; ++j) {
            inst.replicas[i]->to_replicas_[j]->set_loss(1.0);
            inst.replicas[j]->to_replicas_[i]->set_loss(1.0);
        }
    }
    co_await cot::after(duration);
    // Heal partition
    double base_loss = inst.tester.loss;
    for (size_t i = 0; i < mid; ++i) {
        for (size_t j = mid; j < n; ++j) {
            inst.replicas[i]->to_replicas_[j]->set_loss(base_loss);
            inst.replicas[j]->to_replicas_[i]->set_loss(base_loss);
        }
    }
}

// Failure model 5: by Ethan Edwards
// Leader flaps up/down; half of non-leaders also flap.
// Remaining non-leaders are partitioned away from that group.
cot::task<> flap_replica_forever(pt_paxos_instance& inst,
                                 size_t replica,
                                 cot::duration period) {
    if (replica >= inst.tester.nreplicas) {
        co_return;
    }
    while (true) {
        co_await cot::after(
            inst.tester.randomness.uniform(period / 2, period * 3 / 2)
        );
        set_replica_channel_loss(inst, replica, 1.0);
        co_await cot::after(
            inst.tester.randomness.uniform(period, period * 3)
        );
        set_replica_channel_loss(inst, replica, inst.tester.loss);
    }
}

cot::task<> partition_groups_forever(pt_paxos_instance& inst,
                                     std::vector<size_t> left,
                                     std::vector<size_t> right) {
    set_partition_loss(inst, left, right, 1.0);
    co_return;
}

cot::task<> unstable_leader_mixed_schedule(pt_paxos_instance& inst,
                                           cot::duration flap_period = 3s) {
    std::vector<size_t> followers;
    followers.reserve(inst.tester.nreplicas - 1);
    for (size_t i = 0; i != inst.tester.nreplicas; ++i) {
        if (i != inst.tester.initial_leader) {
            followers.push_back(i);
        }
    }
    std::shuffle(followers.begin(), followers.end(), inst.tester.randomness.engine());

    size_t flapping_count = followers.size() / 2;
    std::vector<size_t> flapping_followers(
        followers.begin(), followers.begin() + flapping_count
    );
    std::vector<size_t> partitioned_followers(
        followers.begin() + flapping_count, followers.end()
    );

    std::vector<size_t> connected_group{inst.tester.initial_leader};
    connected_group.insert(connected_group.end(),
                           flapping_followers.begin(),
                           flapping_followers.end());

    partition_groups_forever(inst, connected_group, partitioned_followers).detach();
    flap_replica_forever(inst, inst.tester.initial_leader, flap_period).detach();
    for (size_t r : flapping_followers) {
        flap_replica_forever(inst, r, flap_period).detach();
    }
    co_await cot::after(1h);
}


// Test functions

static cot::task<> bridge_incoming_drainer(pt_paxos_instance& inst,
                                            client_bridge& bridge) {
    while (true) {
        bridge.incoming_ready.arm();
        co_await bridge.incoming_ready;
        while (!bridge.incoming_blobs.empty()) {
            inst.pending_bridge_blobs.push_back(
                std::move(bridge.incoming_blobs.front()));
            bridge.incoming_blobs.pop_front();
        }
        inst.pending_bridge_blobs_event.trigger();
    }
}

static cot::task<> run_no_consensus_server() {
    client_bridge bridge;
    run_no_consensus_fcfs(bridge).detach();
    co_await run_websocket_server(bridge);
}

cot::task<> clear_after(cot::duration d) {
    co_await cot::after(d);
    cot::clear();
}

cot::task<> stop_clients_after(client_model& clients, cot::duration d) {
    co_await cot::after(d);
    clients.stop();
}

bool try_one_seed(testinfo& tester, unsigned long seed, client_bridge* bridge) {
    cot::reset();
    if (bridge) {
        cot::set_clock(cot::clock::real_time);
    } else {
        cot::set_clock(cot::clock::virtual_time);
    }
    tester.randomness.seed(seed);

    lockseq_model clients(tester.nreplicas, tester.randomness);
    pt_paxos_instance inst(tester, clients, bridge);

    if (bridge) {
        run_websocket_server(*bridge).detach();
        bridge_incoming_drainer(inst, *bridge).detach();
    }

    clients.start();
    std::vector<cot::task<>> tasks;
    for (size_t s = 0UL; s != tester.nreplicas; ++s) {
        tasks.push_back(inst.replicas[s]->run());
    }

    // Set up failure schedule
    std::vector<cot::task<>> failure_tasks;
    int scenario = tester.failure_scenario;
    if (scenario == 4) {
        scenario = tester.randomness.uniform(0, 3);
    }
    switch (scenario) {
    case 1:
        failure_tasks.push_back(failure_permanent_leader(inst,
            std::chrono::milliseconds(tester.randomness.uniform(5000, 30000))));
        break;
    case 2:
        failure_tasks.push_back(failure_temporary_leader(inst,
            std::chrono::milliseconds(tester.randomness.uniform(5000, 25000)),
            std::chrono::milliseconds(tester.randomness.uniform(3000, 15000))));
        break;
    case 3:
        failure_tasks.push_back(failure_split_brain(inst,
            std::chrono::milliseconds(tester.randomness.uniform(5000, 25000)),
            std::chrono::milliseconds(tester.randomness.uniform(5000, 20000))));
        break;
    case 5:
        failure_tasks.push_back(unstable_leader_mixed_schedule(inst));
        break;
    default:
        break;
    }

    cot::task<> stop_task = stop_clients_after(clients, 85s);
    cot::task<> timeout_task = clear_after(100s);

    cot::loop();

    // Check database
    std::print("{} lock, {} write, {} clear, {} unlock\n",
               clients.lock_complete, clients.write_complete,
               clients.clear_complete, clients.unlock_complete);
    std::print("e2e client latency: samples={}, avg_ms={:.3f}\n",
               clients.end_to_end_latency_sample_count(),
               clients.end_to_end_latency_average_ms());

    // Find the replica with the most progress for checking
    size_t best = 0;
    for (size_t i = 1; i < inst.replicas.size(); ++i) {
        if (inst.replicas[i]->applied_length_ > inst.replicas[best]->applied_length_) {
            best = i;
        }
    }

    pancy::pancydb& db = inst.replicas[best]->db_;
    if (auto problem = clients.check(db)) {
        std::print(std::clog, "*** FAILURE on seed {} at key {} (checked replica {})\n",
                   seed, *problem, best);
        db.print_near(*problem, std::clog);
        return false;
    }

    // Check replica convergence
    for (size_t i = 0; i < inst.replicas.size(); ++i) {
        if (i == best) continue;
        // Skip replicas far behind (likely permanently failed)
        if (inst.replicas[best]->applied_length_ > 0
            && inst.replicas[i]->applied_length_ * 2
               < inst.replicas[best]->applied_length_) {
            continue;
        }
        paxos_slot skew = inst.replicas[best]->applied_length_
                          - inst.replicas[i]->applied_length_;
        if (auto diff_key = db.diff(inst.replicas[i]->db_, skew + 1000)) {
            std::print(std::clog,
                "*** REPLICA DIVERGENCE on seed {} between replica {} "
                "and replica {} at key {}\n",
                seed, best, i, *diff_key);
            db.print_near(*diff_key, std::clog);
            inst.replicas[i]->db_.print_near(*diff_key, std::clog);
            return false;
        }
    }

    if (tester.print_db) {
        db.print(std::cout);
    }
    return true;
}


// Argument parsing

static struct option options[] = {
    { "count", required_argument, nullptr, 'n' },
    { "seed", required_argument, nullptr, 'S' },
    { "random-seeds", required_argument, nullptr, 'R' },
    { "no-consensus", no_argument, nullptr, 'N' },
    { "loss", required_argument, nullptr, 'l' },
    { "failure", required_argument, nullptr, 'f' },
    { "verbose", no_argument, nullptr, 'V' },
    { "print-db", no_argument, nullptr, 'p' },
    { "quiet", no_argument, nullptr, 'q' },
    { "websocket", no_argument, nullptr, 'W' },
    { nullptr, 0, nullptr, 0 }
};

int main(int argc, char* argv[]) {
    testinfo tester;

    std::optional<unsigned long> first_seed;
    unsigned long seed_count = 1;
    bool websocket_mode = false;
    bool no_consensus_mode = false;

    auto shortopts = short_options_for(options);
    int ch;
    while ((ch = getopt_long(argc, argv, shortopts.c_str(), options, nullptr)) != -1) {
        if (ch == 'S') {
            first_seed = from_str_chars<unsigned long>(optarg);
        } else if (ch == 'R') {
            seed_count = from_str_chars<unsigned long>(optarg);
        } else if (ch == 'W') {
            websocket_mode = true;
        } else if (ch == 'N') {
            no_consensus_mode = true;
        } else if (ch == 'l') {
            tester.loss = from_str_chars<double>(optarg);
        } else if (ch == 'n') {
            tester.nreplicas = from_str_chars<size_t>(optarg);
        } else if (ch == 'f') {
            tester.failure_scenario = from_str_chars<int>(optarg);
        } else if (ch == 'V') {
            tester.verbose = true;
        } else if (ch == 'p') {
            tester.print_db = true;
        } else {
            std::print(std::cerr, "Unknown option\n");
            return 1;
        }
    }

    if (no_consensus_mode) {
        if (websocket_mode) {
            std::print(std::cerr,
                "pt-paxos: choose either --websocket or --no-consensus, not both\n");
            return 1;
        }
        cot::reset();
        cot::set_clock(cot::clock::real_time);
        run_no_consensus_server().detach();
        cot::loop();
        return EXIT_SUCCESS;
    }

    std::optional<client_bridge> bridge_storage;
    client_bridge* bridge_ptr = nullptr;
    if (websocket_mode) {
        if (seed_count > 1) {
            std::print(std::cerr,
                "pt-paxos: --websocket / -W requires a single run (do not use -R > 1)\n");
            return 1;
        }
        bridge_storage.emplace();
        bridge_ptr = &*bridge_storage;
    }

    bool ok;
    if (first_seed) {
        ok = try_one_seed(tester, *first_seed, bridge_ptr);
    } else {
        std::mt19937_64 seed_generator = randomly_seeded<std::mt19937_64>();
        for (unsigned long i = 0; i != seed_count; ++i) {
            if (i > 0 && i % 1000 == 0) {
                std::print(std::cerr, ".");
            }
            unsigned long seed = seed_generator();
            ok = try_one_seed(tester, seed, bridge_ptr);
            if (!ok) {
                break;
            }
        }
        if (ok && seed_count >= 1000) {
            std::print(std::cerr, "\n");
        }
    }
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
#include "networking/websocket_server.hh"
#include "networking/ws_sha1.hh"
#include "cotamer/cotamer.hh"
#include "cotamer/io.hh"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstring>
#include <memory>
#include <optional>
#include <print>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace cot = cotamer;

constexpr int k_listen_port = 5050;
constexpr const char* k_ws_guid = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

struct ws_hub {
    struct ws_client {
        cot::fd socket;
        std::string id;
        std::string color;
        std::optional<size_t> cursor_index;
    };

    std::vector<ws_client> clients;
    size_t next_client_serial = 1;

    static std::string color_for_index(size_t i) {
        static constexpr std::array<const char*, 12> palette = {
            "#2563eb", "#dc2626", "#16a34a", "#d97706", "#7c3aed", "#0891b2",
            "#db2777", "#65a30d", "#ea580c", "#4f46e5", "#0d9488", "#be123c"
        };
        return palette[i % palette.size()];
    }

    ws_client* add(cot::fd f) {
        ws_client c;
        c.id = std::format("client-{}", next_client_serial);
        c.color = color_for_index(next_client_serial - 1);
        ++next_client_serial;
        c.socket = std::move(f);
        clients.push_back(std::move(c));
        return &clients.back();
    }

    ws_client* find_by_fileno(int fileno) {
        for (auto& c : clients) {
            if (c.socket.fileno() == fileno) return &c;
        }
        return nullptr;
    }

    void remove(int fileno) {
        clients.erase(std::remove_if(clients.begin(), clients.end(),
                         [fileno](const ws_client& c) {
                             return c.socket.fileno() == fileno;
                         }),
            clients.end());
    }
};

static cot::task<> send_ws_frame(cot::fd& conn, std::uint8_t opcode,
                                 const std::uint8_t* payload, std::uint64_t len);

static cot::task<> broadcast_presence_state(const std::shared_ptr<ws_hub>& hub) {
    for (auto& recipient : hub->clients) {
        std::string json = std::format(
            "{{\"type\":\"presence\",\"self\":\"{}\",\"clients\":[",
            recipient.id);
        bool first = true;
        for (const auto& c : hub->clients) {
            if (!first) {
                json += ",";
            }
            first = false;
            std::string cursor = c.cursor_index
                ? std::format("{}", *c.cursor_index)
                : "null";
            json += std::format(
                "{{\"id\":\"{}\",\"color\":\"{}\",\"cursor\":{}}}",
                c.id, c.color, cursor);
        }
        json += "]}";
        const auto* payload = reinterpret_cast<const std::uint8_t*>(json.data());
        try {
            co_await send_ws_frame(recipient.socket, 0x01, payload, json.size());
        } catch (const std::exception& ex) {
            std::println(std::cerr, "WebSocket presence skip fd {}: {}",
                recipient.socket.fileno(), ex.what());
        } catch (...) {
            std::println(std::cerr,
                "WebSocket presence skip fd {}: unknown error",
                recipient.socket.fileno());
        }
    }
}

static std::string trim_http_value(std::string_view v) {
    while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) {
        v.remove_prefix(1);
    }
    while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) {
        v.remove_suffix(1);
    }
    return std::string(v);
}

static std::optional<std::string> header_value(std::string_view headers,
                                                std::string_view name_lc) {
    while (!headers.empty()) {
        auto line_end = headers.find("\r\n");
        std::string_view line = headers.substr(0, line_end);
        if (line_end == std::string_view::npos) {
            line = headers;
            headers = {};
        } else {
            headers.remove_prefix(line_end + 2);
        }
        auto colon = line.find(':');
        if (colon == std::string_view::npos) {
            continue;
        }
        std::string key;
        key.reserve(colon);
        for (char c : line.substr(0, colon)) {
            key.push_back(char(std::tolower(static_cast<unsigned char>(c))));
        }
        if (key == name_lc) {
            return trim_http_value(line.substr(colon + 1));
        }
    }
    return std::nullopt;
}

static std::string base64_encode(const std::uint8_t* data, size_t len) {
    static const char* tbl =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        unsigned n = unsigned(data[i]) << 16U;
        if (i + 1 < len) {
            n |= unsigned(data[i + 1]) << 8U;
        }
        if (i + 2 < len) {
            n |= unsigned(data[i + 2]);
        }
        out += tbl[(n >> 18) & 63U];
        out += tbl[(n >> 12) & 63U];
        if (i + 1 < len) {
            out += tbl[(n >> 6) & 63U];
        } else {
            out += '=';
        }
        if (i + 2 < len) {
            out += tbl[n & 63U];
        } else {
            out += '=';
        }
    }
    return out;
}

static cot::task<std::string> read_http_headers(cot::fd& conn) {
    std::string buf;
    buf.reserve(2048);
    char tmp[2048];
    while (buf.size() < 32768) {
        size_t n = co_await cot::read_once(conn, tmp, sizeof(tmp));
        if (n == 0) {
            break;
        }
        buf.append(tmp, n);
        if (buf.find("\r\n\r\n") != std::string::npos) {
            break;
        }
    }
    co_return buf;
}

static cot::task<bool> websocket_handshake(cot::fd& conn) {
    std::string headers = co_await read_http_headers(conn);
    auto key = header_value(headers, "sec-websocket-key");
    if (!key || key->size() > 128) {
        co_return false;
    }
    std::string concat = *key + k_ws_guid;
    std::array<std::uint8_t, 20> digest{};
    ws_sha1_digest(reinterpret_cast<const std::uint8_t*>(concat.data()),
        concat.size(), digest.data());
    std::string accept = base64_encode(digest.data(), digest.size());

    std::string response = std::format(
        "HTTP/1.1 101 Switching Protocols\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Accept: {}\r\n"
        "\r\n",
        accept);
    size_t nw = co_await cot::write(conn, response.data(), response.size());
    co_return nw == response.size();
}

static cot::task<> send_ws_frame(cot::fd& conn, std::uint8_t opcode,
                                 const std::uint8_t* payload, std::uint64_t len) {
    std::uint8_t hdr[14];
    size_t hlen = 2;
    hdr[0] = std::uint8_t(0x80U | (opcode & 0x0fU));
    hdr[1] = 0; // server: no mask
    if (len < 126) {
        hdr[1] = std::uint8_t(len);
    } else if (len < 65536) {
        hdr[1] = 126;
        hdr[2] = std::uint8_t((len >> 8) & 0xffU);
        hdr[3] = std::uint8_t(len & 0xffU);
        hlen = 4;
    } else {
        hdr[1] = 127;
        for (int i = 0; i < 8; ++i) {
            hdr[2 + i] = std::uint8_t((len >> (56 - 8 * i)) & 0xffU);
        }
        hlen = 10;
    }
    co_await cot::write(conn, hdr, hlen);
    if (len > 0) {
        co_await cot::write(conn, payload, size_t(len));
    }
}

/** Read one frame payload (possibly empty), unmasking client frames; appends to `out`. */
static cot::task<bool> read_masked_payload(cot::fd& conn, std::uint64_t plen, bool masked,
    const std::array<std::uint8_t, 4>& mask_key, std::array<std::uint8_t, 8192>& chunk_buf,
    std::vector<std::uint8_t>& out, std::uint64_t max_message_bytes) {
    if (plen > max_message_bytes || out.size() > max_message_bytes - plen) {
        co_return false;
    }
    std::uint64_t remain = plen;
    std::uint64_t unmask_offset = 0;
    while (remain > 0) {
        std::size_t n = size_t(std::min<std::uint64_t>(remain, chunk_buf.size()));
        if (co_await cot::read(conn, chunk_buf.data(), n) < n) {
            co_return false;
        }
        if (masked) {
            for (std::size_t i = 0; i < n; ++i) {
                chunk_buf[i] ^= mask_key[(unmask_offset + i) % 4U];
            }
        }
        unmask_offset += n;
        remain -= n;
        out.insert(out.end(), chunk_buf.begin(),
            chunk_buf.begin() + static_cast<std::ptrdiff_t>(n));
    }
    co_return true;
}

/** One complete text or binary message after reassembly (RFC 6455 fragmentation). */
static cot::task<> enqueue_complete_data_message(cot::fd& conn, client_bridge& bridge,
    const std::shared_ptr<ws_hub>& hub, std::uint8_t msg_opcode,
    std::vector<std::uint8_t> message) {
    if (msg_opcode == 0x1) {
        std::string text(message.begin(), message.end());
        constexpr std::string_view kCursorPrefix = "cursor:";
        if (text.rfind(kCursorPrefix, 0) == 0) {
            auto cursor_text = text.substr(kCursorPrefix.size());
            auto* client = hub->find_by_fileno(conn.fileno());
            if (client) {
                try {
                    size_t pos = static_cast<size_t>(std::stoull(cursor_text));
                    client->cursor_index = pos;
                    co_await broadcast_presence_state(hub);
                } catch (...) {
                    // Ignore malformed cursor updates from clients.
                }
            }
            co_return;
        }
    }
    const std::size_t nbytes = message.size();
    bridge.incoming_blobs.push_back(std::move(message));
    bridge.incoming_ready.trigger();
    std::println(std::cerr,
        "[WebSocket] from browser fd={} {} frame, {} byte{} queued (incoming_blobs)",
        conn.fileno(), msg_opcode == 0x1 ? "text" : "binary", nbytes,
        nbytes == 1 ? "" : "s");
}

static cot::task<> drain_client_frames(cot::fd& conn, client_bridge& bridge,
                                       const std::shared_ptr<ws_hub>& hub) {
    std::array<std::uint8_t, 4> mask_key{};
    std::array<std::uint8_t, 8192> chunk_buf{};
    constexpr std::uint64_t k_max_message = 64ULL * 1024ULL * 1024ULL;

    std::optional<std::uint8_t> fragmented_msg_opcode;
    std::vector<std::uint8_t> fragmented_payload;

    while (true) {
        std::uint8_t b0 = 0, b1 = 0;
        if (co_await cot::read(conn, &b0, 1) < 1) {
            co_return;
        }
        if (co_await cot::read(conn, &b1, 1) < 1) {
            co_return;
        }
        bool fin = (b0 & 0x80U) != 0;
        int opcode = int(b0 & 0x0fU);
        if ((b0 & 0x70U) != 0) {
            co_return;
        }

        bool masked = (b1 & 0x80U) != 0;
        std::uint64_t plen = b1 & 0x7fU;
        if (plen == 126) {
            std::uint8_t e[2];
            if (co_await cot::read(conn, e, 2) < 2) {
                co_return;
            }
            plen = (std::uint64_t(e[0]) << 8) | e[1];
        } else if (plen == 127) {
            std::uint8_t e[8];
            if (co_await cot::read(conn, e, 8) < 8) {
                co_return;
            }
            plen = 0;
            for (int i = 0; i < 8; ++i) {
                plen = (plen << 8) | e[i];
            }
        }
        if (masked) {
            if (co_await cot::read(conn, mask_key.data(), mask_key.size()) < mask_key.size()) {
                co_return;
            }
        } else if (plen > 0) {
            co_return;
        }

        if (opcode == 0x8) {
            if (!fin) {
                co_return;
            }
            std::vector<std::uint8_t> discard;
            if (!co_await read_masked_payload(conn, plen, masked, mask_key, chunk_buf, discard,
                    k_max_message)) {
                co_return;
            }
            co_return;
        }

        if (opcode == 0x9) {
            if (!fin) {
                co_return;
            }
            if (plen > 125) {
                co_return;
            }
            std::vector<std::uint8_t> ping_body;
            if (!co_await read_masked_payload(conn, plen, masked, mask_key, chunk_buf, ping_body,
                    k_max_message)) {
                co_return;
            }
            co_await send_ws_frame(conn, 0x0a, ping_body.data(), ping_body.size());
            continue;
        }

        if (opcode == 0xa) {
            if (!fin) {
                co_return;
            }
            if (plen > 125) {
                co_return;
            }
            std::vector<std::uint8_t> discard;
            if (!co_await read_masked_payload(conn, plen, masked, mask_key, chunk_buf, discard,
                    k_max_message)) {
                co_return;
            }
            continue;
        }

        if ((opcode >= 0x3 && opcode <= 0x7) || opcode >= 0xb) {
            co_return;
        }

        if (opcode != 0x0 && opcode != 0x1 && opcode != 0x2) {
            co_return;
        }

        if (opcode == 0x1 || opcode == 0x2) {
            if (fragmented_msg_opcode) {
                co_return;
            }
            if (!co_await read_masked_payload(conn, plen, masked, mask_key, chunk_buf,
                    fragmented_payload, k_max_message)) {
                co_return;
            }
            if (fin) {
                co_await enqueue_complete_data_message(conn, bridge, hub,
                    std::uint8_t(opcode), std::move(fragmented_payload));
                fragmented_payload.clear();
            } else {
                fragmented_msg_opcode = std::uint8_t(opcode);
            }
            continue;
        }

        if (!fragmented_msg_opcode) {
            co_return;
        }
        if (!co_await read_masked_payload(conn, plen, masked, mask_key, chunk_buf,
                fragmented_payload, k_max_message)) {
            co_return;
        }
        if (fin) {
            co_await enqueue_complete_data_message(conn, bridge, hub, *fragmented_msg_opcode,
                std::move(fragmented_payload));
            fragmented_payload.clear();
            fragmented_msg_opcode.reset();
        }
    }
}

// STUB: when outgoing_blobs is populated and outgoing_ready fires, encode WS
// binary frames and write to every socket in hub.
static cot::task<> outgoing_broadcast_stub(client_bridge& bridge,
                                          std::shared_ptr<ws_hub> hub) {
    while (true) {
        bridge.outgoing_ready.arm();
        co_await bridge.outgoing_ready;
        while (!bridge.outgoing_blobs.empty()) {
            auto blob = std::move(bridge.outgoing_blobs.front());
            bridge.outgoing_blobs.pop_front();
            for (auto& c : hub->clients) {
                try {
                    co_await send_ws_frame(c.socket, 0x02, blob.data(), blob.size());
                } catch (const std::exception& ex) {
                    std::println(std::cerr, "WebSocket broadcast skip fd {}: {}",
                        c.socket.fileno(), ex.what());
                } catch (...) {
                    std::println(std::cerr,
                        "WebSocket broadcast skip fd {}: unknown error",
                        c.socket.fileno());
                }
            }
        }
    }
}

static cot::task<> handle_ws_client(cot::fd conn, client_bridge& bridge,
                                    std::shared_ptr<ws_hub> hub) {
    if (!co_await websocket_handshake(conn)) {
        co_return;
    }
    std::println("Client connected");

    // Cotamer runs these coroutines cooperatively on one driver thread, so bridge
    // state updates are serialized around co_await points and do not need locking.
    std::size_t replayed = 0;
    while (true) {
        const std::size_t available = bridge.committed_blob_log.size();
        while (replayed < available) {
            // Copy before co_await to avoid holding pointers into a vector that may
            // reallocate if new committed blobs are appended while we yield.
            const auto blob = bridge.committed_blob_log[replayed];
            co_await send_ws_frame(conn, 0x02, blob.data(), blob.size());
            ++replayed;
        }
        if (bridge.committed_blob_log.size() == replayed) {
            break;
        }
    }
    if (replayed > 0) {
        std::println("Client catch-up: replayed {} blobs to new client", replayed);
    }

    auto* inserted = hub->add(std::move(conn));
    co_await broadcast_presence_state(hub);
    cot::fd peer = inserted->socket;
    int peer_fn = peer.fileno();
    co_await drain_client_frames(peer, bridge, hub);
    hub->remove(peer_fn);
    co_await broadcast_presence_state(hub);
}

struct relay_latency_stats {
    std::uint64_t samples = 0;
    double total_ms = 0.0;
};

static void log_relay_latency_sample(relay_latency_stats& stats,
                                     std::chrono::duration<double, std::milli> elapsed) {
    stats.samples += 1;
    stats.total_ms += elapsed.count();
    if (stats.samples % 100 == 0) {
        std::print("e2e client latency: samples={}, avg_ms={:.3f}\n",
            stats.samples, stats.total_ms / double(stats.samples));
    }
}

static cot::task<> relay_complete_data_message(cot::fd& conn,
                                               const std::shared_ptr<ws_hub>& hub,
                                               std::uint8_t msg_opcode,
                                               const std::vector<std::uint8_t>& message,
                                               relay_latency_stats& stats) {
    auto started = std::chrono::steady_clock::now();
    int sender_fd = conn.fileno();
    for (auto& c : hub->clients) {
        if (c.socket.fileno() == sender_fd) {
            continue;
        }
        try {
            co_await send_ws_frame(c.socket, msg_opcode, message.data(), message.size());
        } catch (const std::exception& ex) {
            std::println(std::cerr, "WebSocket relay skip fd {}: {}",
                c.socket.fileno(), ex.what());
        } catch (...) {
            std::println(std::cerr, "WebSocket relay skip fd {}: unknown error",
                c.socket.fileno());
        }
    }
    log_relay_latency_sample(stats, std::chrono::steady_clock::now() - started);
}

static cot::task<> drain_client_frames_relay(cot::fd& conn,
                                             const std::shared_ptr<ws_hub>& hub,
                                             relay_latency_stats& stats) {
    std::array<std::uint8_t, 4> mask_key{};
    std::array<std::uint8_t, 8192> chunk_buf{};
    constexpr std::uint64_t k_max_message = 64ULL * 1024ULL * 1024ULL;

    std::optional<std::uint8_t> fragmented_msg_opcode;
    std::vector<std::uint8_t> fragmented_payload;

    while (true) {
        std::uint8_t b0 = 0, b1 = 0;
        if (co_await cot::read(conn, &b0, 1) < 1) {
            co_return;
        }
        if (co_await cot::read(conn, &b1, 1) < 1) {
            co_return;
        }
        bool fin = (b0 & 0x80U) != 0;
        int opcode = int(b0 & 0x0fU);
        if ((b0 & 0x70U) != 0) {
            co_return;
        }

        bool masked = (b1 & 0x80U) != 0;
        std::uint64_t plen = b1 & 0x7fU;
        if (plen == 126) {
            std::uint8_t e[2];
            if (co_await cot::read(conn, e, 2) < 2) {
                co_return;
            }
            plen = (std::uint64_t(e[0]) << 8) | e[1];
        } else if (plen == 127) {
            std::uint8_t e[8];
            if (co_await cot::read(conn, e, 8) < 8) {
                co_return;
            }
            plen = 0;
            for (int i = 0; i < 8; ++i) {
                plen = (plen << 8) | e[i];
            }
        }
        if (masked) {
            if (co_await cot::read(conn, mask_key.data(), mask_key.size()) < mask_key.size()) {
                co_return;
            }
        } else if (plen > 0) {
            co_return;
        }

        if (opcode == 0x8) {
            std::vector<std::uint8_t> discard;
            if (!co_await read_masked_payload(conn, plen, masked, mask_key, chunk_buf, discard,
                    k_max_message)) {
                co_return;
            }
            co_return;
        }

        if (opcode == 0x9) {
            if (plen > 125) {
                co_return;
            }
            std::vector<std::uint8_t> ping_body;
            if (!co_await read_masked_payload(conn, plen, masked, mask_key, chunk_buf, ping_body,
                    k_max_message)) {
                co_return;
            }
            co_await send_ws_frame(conn, 0x0a, ping_body.data(), ping_body.size());
            continue;
        }

        if (opcode == 0xa) {
            if (plen > 125) {
                co_return;
            }
            std::vector<std::uint8_t> discard;
            if (!co_await read_masked_payload(conn, plen, masked, mask_key, chunk_buf, discard,
                    k_max_message)) {
                co_return;
            }
            continue;
        }

        if ((opcode >= 0x3 && opcode <= 0x7) || opcode >= 0xb) {
            co_return;
        }

        if (opcode == 0x1 || opcode == 0x2) {
            if (fragmented_msg_opcode) {
                co_return;
            }
            fragmented_payload.clear();
            if (!co_await read_masked_payload(conn, plen, masked, mask_key, chunk_buf,
                    fragmented_payload, k_max_message)) {
                co_return;
            }
            if (fin) {
                co_await relay_complete_data_message(conn, hub, std::uint8_t(opcode),
                    fragmented_payload, stats);
                fragmented_payload.clear();
            } else {
                fragmented_msg_opcode = std::uint8_t(opcode);
            }
            continue;
        }

        if (opcode != 0x0 || !fragmented_msg_opcode) {
            co_return;
        }
        if (!co_await read_masked_payload(conn, plen, masked, mask_key, chunk_buf,
                fragmented_payload, k_max_message)) {
            co_return;
        }
        if (fin) {
            co_await relay_complete_data_message(conn, hub, *fragmented_msg_opcode,
                fragmented_payload, stats);
            fragmented_payload.clear();
            fragmented_msg_opcode.reset();
        }
    }
}

static cot::task<> handle_ws_relay_client(cot::fd conn,
                                          const std::shared_ptr<ws_hub>& hub,
                                          relay_latency_stats& stats) {
    if (!co_await websocket_handshake(conn)) {
        co_return;
    }
    std::println("Client connected");
    auto* inserted = hub->add(std::move(conn));
    cot::fd peer = inserted->socket;
    int peer_fn = peer.fileno();
    co_await drain_client_frames_relay(peer, hub, stats);
    hub->remove(peer_fn);
}

static cot::task<> accept_loop_relay(cot::fd listen_fd, std::shared_ptr<ws_hub> hub,
                                     relay_latency_stats& stats) {
    while (true) {
        cot::fd conn = co_await cot::tcp_accept(listen_fd);
        handle_ws_relay_client(std::move(conn), hub, stats).detach();
    }
}

static cot::task<> accept_loop(client_bridge& bridge, cot::fd listen_fd,
                               std::shared_ptr<ws_hub> hub) {
    while (true) {
        cot::fd conn = co_await cot::tcp_accept(listen_fd);
        handle_ws_client(std::move(conn), bridge, hub).detach();
    }
}

} // namespace

cot::task<> run_websocket_server(client_bridge& bridge) {
    auto hub = std::make_shared<ws_hub>();
    outgoing_broadcast_stub(bridge, hub).detach();

    std::string addr = std::format("0.0.0.0:{}", k_listen_port);
    cot::fd listen_fd = co_await cot::tcp_listen(addr);
    std::println("WebSocket listening on ws://127.0.0.1:{}/", k_listen_port);
    co_await accept_loop(bridge, std::move(listen_fd), std::move(hub));
}

cot::task<> run_websocket_relay_server() {
    auto hub = std::make_shared<ws_hub>();
    relay_latency_stats latency_stats{};

    std::string addr = std::format("0.0.0.0:{}", k_listen_port);
    cot::fd listen_fd = co_await cot::tcp_listen(addr);
    std::println("WebSocket relay listening on ws://127.0.0.1:{}/", k_listen_port);
    co_await accept_loop_relay(std::move(listen_fd), std::move(hub), latency_stats);
}

#pragma once

#include <cstddef>
#include <cstdint>

// SHA-1 digest for WebSocket Sec-WebSocket-Accept (RFC 6455).
// Implementation in ws_sha1.cc (Brad Conte / public domain style).

void ws_sha1_digest(const std::uint8_t* data, std::size_t len, std::uint8_t out_digest[20]);

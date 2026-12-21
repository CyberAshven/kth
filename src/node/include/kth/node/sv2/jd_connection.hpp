// Copyright (c) 2016-present Knuth Project developers.
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef KTH_NODE_SV2_JD_CONNECTION_HPP
#define KTH_NODE_SV2_JD_CONNECTION_HPP

#include <kth/node/sv2/feature.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <system_error>

#include <asio/any_io_executor.hpp>
#include <asio/awaitable.hpp>
#include <asio/experimental/concurrent_channel.hpp>
#include <asio/strand.hpp>

#include <kth/infrastructure/hash_define.hpp>
#include <kth/infrastructure/utility/data.hpp>
#include <kth/node/sv2/framing.hpp>

namespace kth::network {
struct sam_session;
} // namespace kth::network

namespace kth::node::sv2 {

// How an upstream connection leaves the node. A pool learns the address a
// miner connects from, and a DNS server learns which pool a node asks for, so
// a node that keeps its peer connections behind Tor or I2P keeps these two
// there as well.
struct jd_route {
    // net.proxy, a numeric SOCKS5 address. When set, every upstream is reached
    // through it, its hostname goes to the proxy unresolved, and a failure of
    // the proxy fails the connection: nothing is dialed directly.
    std::string proxy;
    // net.proxy_randomize: fresh SOCKS5 credentials for each connection, which
    // Tor keeps on separate circuits.
    bool proxy_randomize = true;
    // The SAM session an .i2p upstream is dialed through, shared for as long
    // as a connection uses it, as the node's I2P peers share theirs.
    std::shared_ptr<network::sam_session> i2p = nullptr;
    // How long opening the stream may take, on top of the connection's own
    // deadline. A Tor circuit to an onion service is built in several round
    // trips, and an I2P session builds its tunnels before its first stream.
    std::chrono::milliseconds proxy_dial_timeout = std::chrono::seconds(20);
    std::chrono::milliseconds i2p_dial_timeout = std::chrono::seconds(90);
};

// One authenticated upstream, with no reconnect. The protocol owner supplies
// complete plaintext frames and consumes them on this connection's strand.
// It must join run() before destroying the connection or its handlers.
struct jd_connection {
    // Received frames, until the upstream grants BCH large templates. 1 MiB
    // holds a consensus-maximum coinbase chunk (1,000,000 bytes plus the chunk
    // header). After the grant, allow_large_frames() raises it to the whole
    // U24 payload. A full U24 payload is always the outbound cap.
    static constexpr uint32_t max_payload_size = 1024 * 1024;
    // Sent frames may fill the whole SV2 frame: ProvideMissingTransactions.Success
    // carries raw transactions, and a frame's msg_length is a U24 (sv2-spec 3.2).
    static constexpr uint32_t max_send_payload_size = u24_max;
    static constexpr size_t max_queued_frames = 8;

    // `handshakes` computes the Noise key generation and ECDH, off this
    // connection's strand: `executor` when empty.
    jd_connection(::asio::any_io_executor executor, std::string host,
        uint16_t port, hash_digest authority,
        std::chrono::milliseconds timeout = std::chrono::seconds(10),
        ::asio::any_io_executor handshakes = {}, jd_route route = {});

    // A false handler result ends the connection. The return value explains
    // its terminal outcome; it is also delivered for failures before ready.
    [[nodiscard]] ::asio::awaitable<std::string> run(
        std::function<bool()> ready, std::function<bool(data_chunk)> received);

    // Neither the template producer nor a downstream miner waits for socket
    // space. A full queue is a terminal failure for the caller to handle.
    // `frames` is one or more complete plaintext frames, queued as one entry
    // and written in order.
    [[nodiscard]] bool send(data_chunk frames);
    // Read after run() has joined. Handshake failures need a longer hold than
    // an unreachable address, including a peer that never finishes Noise.
    [[nodiscard]] bool authentication_failed() const;
    void stop();

    // Take frames up to the whole U24 payload from the next frame header on, as
    // a connection that negotiated BCH large templates must (CHIP-2026-12,
    // 0x4C54 frame size rule 1). Called on this connection's strand, from the
    // `received` handler of run().
    void allow_large_frames();

private:
    ::asio::awaitable<std::string> run_owned(
        std::function<bool()> ready, std::function<bool(data_chunk)> received);

    ::asio::strand<::asio::any_io_executor> owner_;
    ::asio::any_io_executor const handshakes_;
    std::string const host_;
    uint16_t const port_;
    hash_digest const authority_;
    std::chrono::milliseconds const timeout_;
    jd_route const route_;
    // The bound on received frame payloads. Only the owner strand uses it.
    uint32_t receive_cap_ = max_payload_size;
    std::atomic_bool accepting_{true};
    std::atomic_bool started_{false};
    bool authentication_failed_ = false;
    ::asio::experimental::concurrent_channel<void(std::error_code, data_chunk)> outgoing_;
    ::asio::experimental::concurrent_channel<void(std::error_code, int)> stopping_;
};

} // namespace kth::node::sv2

#endif // KTH_NODE_SV2_JD_CONNECTION_HPP

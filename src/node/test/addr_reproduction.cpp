// Copyright (c) 2016-present Knuth Project developers.
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// TEST ONLY: reproductions for an issue about the addresses peers send. Not
// part of any pull request.

#include <test_helpers.hpp>

#include <optional>
#include <string>
#include <asio/read.hpp>
#include <asio/use_future.hpp>
#include <kth/domain/message/addrv2.hpp>
#include <kth/infrastructure/utility/timer.hpp>
#include <kth/network/protocols_coro.hpp>
#include <kth/node/p2p_node.hpp>
#include <kth/node/detail/p2p_node_test_seam.hpp>

#include "child_process_harness.hpp"

using namespace kth;
using namespace kth::test;
using namespace std::chrono_literals;

namespace {
using tcp = ::asio::ip::tcp;

struct directory_cleanup {
    std::filesystem::path path;
    ~directory_cleanup() {
        std::error_code ignored;
        std::filesystem::remove_all(path, ignored);
    }
};

network::settings reproduction_settings(std::filesystem::path const& dir) {
    network::settings settings(domain::config::network::regtest);
    settings.user_agent = "/AddrReproduction:1/";
    settings.inbound_port = 0;
    settings.outbound_connections = 0;
    settings.threads = 2;
    settings.seeds.clear();
    settings.peers.clear();
    settings.peers_file = dir / "peers.dat";
    settings.hosts_file = dir / "hosts.dat";
    settings.banlist_file = dir / "bans.dat";
    settings.channel_handshake_seconds = 2;
    settings.relay_transactions = false;
    return settings;
}

::asio::awaitable<network::peer_session::ptr> complete_handshake(
        tcp::socket socket, network::settings const& settings, uint64_t nonce) {
    auto peer = std::make_shared<network::peer_session>(std::move(socket), settings, true);
    auto config = network::make_handshake_config(settings, 100, nonce);
    config.ws_discovery = false;
    auto result = co_await network::perform_handshake_direct(*peer, config);
    if ( ! result) {
        peer->stop();
        co_return nullptr;
    }
    auto const deadline = std::chrono::steady_clock::now() + 8s;
    while (true) {
        auto message = co_await peer->read_message_direct(deadline);
        if ( ! message) {
            peer->stop();
            co_return nullptr;
        }
        if (message->heading.command() == domain::message::send_headers::command) break;
    }
    co_return peer;
}

infrastructure::message::network_address announced(std::string const& ip) {
    auto address = infrastructure::config::authority::parse_from(ip, 8333);
    REQUIRE(address);
    auto message = address->to_network_address();
    message.set_services(domain::message::version::service::node_network);
    message.set_timestamp(uint32_t(zulu_time()));
    return message;
}

// The node with one inbound session, the other end of which `client` plays.
template <typename Client>
void with_inbound_peer(network::settings settings, Client client) {
    ::asio::io_context context;
    tcp::acceptor listener(context, {::asio::ip::address_v4::loopback(), 0});
    auto remote_settings = settings;
    remote_settings.services = domain::message::version::service::node_network;
    node::p2p_node node(settings);
    REQUIRE(node.peer_db().store_address(announced("8.8.4.4")));
    auto scenario = ::asio::co_spawn(context, [&]() -> ::asio::awaitable<void> {
        if (co_await node.start()) co_return;
        task_group tasks("addr_reproduction", context.get_executor());
        tasks.spawn("node", node.run());
        tcp::socket client_socket(context);
        co_await client_socket.async_connect(listener.local_endpoint(), ::asio::use_awaitable);
        auto accepted = co_await listener.async_accept(::asio::use_awaitable);
        co_await node::detail::p2p_node_test_seam::admit_peer(node,
            std::make_shared<network::peer_session>(std::move(accepted), settings, true),
            node::peer_direction::inbound);
        if (auto peer = co_await complete_handshake(std::move(client_socket), remote_settings, 112)) {
            co_await client(*peer);
            peer->stop();
        }
        node.stop();
        co_await tasks.join();
    }, ::asio::use_future);
    context.run();
    scenario.get();
    node.join();
}

} // namespace

TEST_CASE("addr reproduction child: a peer that sends eleven addr messages unasked gets its ping answered",
          "[.addr-reproduction-child]") {
    watchdog guard(60s, "unsolicited addr");
    auto const dir = claimed_dir("kth_addr_unsolicited");
    directory_cleanup cleanup{dir};
    size_t sent = 0;
    bool ponged = false;
    with_inbound_peer(reproduction_settings(dir), [&](network::peer_session& peer) -> ::asio::awaitable<void> {
        // Eleven: one more than the mailbox they go to holds.
        for (size_t i = 1; i <= 11; ++i) {
            auto const message = domain::message::address::create({announced("8.8.8." + std::to_string(i))});
            if (message && ! co_await peer.send_direct(*message)) ++sent;
        }
        if (co_await peer.send_direct(domain::message::ping{4242})) co_return;
        auto const deadline = std::chrono::steady_clock::now() + 8s;
        while (auto message = co_await peer.read_message_direct(deadline)) {
            if (message->heading.command() != domain::message::pong::command) continue;
            byte_reader reader(message->payload);
            auto const pong = domain::message::pong::from_data(reader, peer.negotiated_version());
            if (pong && pong->nonce() == 4242) {
                ponged = true;
                break;
            }
        }
    });
    CHECK(sent == 11);
    CHECK(ponged);
    announce_completion();
}

TEST_CASE("a peer that sends eleven addr messages unasked gets its ping answered", "[node][addr-reproduction]") {
    require_clean_child(run_child("addr reproduction child: a peer that sends eleven addr messages unasked gets its ping answered"));
}

TEST_CASE("addr reproduction child: the reply to getaddr carries the services and time stored for an address",
          "[.addr-reproduction-child]") {
    watchdog guard(60s, "getaddr reply");
    auto const dir = claimed_dir("kth_addr_getaddr");
    directory_cleanup cleanup{dir};
    auto const stored = announced("8.8.4.4");
    std::optional<infrastructure::message::network_address> entry;
    size_t listed = 0;
    with_inbound_peer(reproduction_settings(dir), [&](network::peer_session& peer) -> ::asio::awaitable<void> {
        if (co_await peer.send_direct(domain::message::get_address{})) co_return;
        auto const deadline = std::chrono::steady_clock::now() + 8s;
        while (auto message = co_await peer.read_message_direct(deadline)) {
            byte_reader reader(message->payload);
            infrastructure::message::network_address::list addresses;
            if (message->heading.command() == domain::message::addrv2::command) {
                auto parsed = domain::message::addrv2::from_data(reader, peer.negotiated_version());
                if (parsed) addresses = parsed->to_network_addresses();
            } else if (message->heading.command() == domain::message::address::command) {
                auto parsed = domain::message::address::from_data(reader, peer.negotiated_version());
                if (parsed) addresses = parsed->addresses();
            } else {
                continue;
            }
            // The reply lists this peer too (its handshake made a record), so
            // the stored address is looked up, not taken first.
            listed = addresses.size();
            for (auto const& address : addresses) {
                if (address.ip() == stored.ip()) entry = address;
            }
            break;
        }
    });
    INFO("entries in the reply: " << listed);
    REQUIRE(entry);
    // What the node stored: node_network, and a time in the last minutes.
    INFO("services " << entry->services() << ", timestamp " << entry->timestamp());
    CHECK(entry->services() == domain::message::version::service::node_network);
    CHECK(entry->timestamp() != 0);
    announce_completion();
}

TEST_CASE("the reply to getaddr carries the services and time stored for an address", "[node][addr-reproduction]") {
    require_clean_child(run_child("addr reproduction child: the reply to getaddr carries the services and time stored for an address"));
}

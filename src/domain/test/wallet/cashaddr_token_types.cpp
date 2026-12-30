// Copyright (c) 2022-present The Bitcoin developers
// Copyright (c) 2016-present Knuth Project developers.
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Port of the cashaddr_token_types JSON test of Bitcoin Cash Node
// src/test/cashaddrenc_tests.cpp (MIT license).

#include <test_helpers.hpp>
#include <kth/domain/wallet/cashaddr.hpp>

#include <fmt/format.h>

using namespace kth;
using namespace kd;
using namespace kth::domain::wallet;

#if defined(KTH_CURRENCY_BCH)

namespace {

struct cashaddr_token_type_vector {
    size_t payload_size;
    uint8_t type;
    std::string_view cashaddr;
    std::string_view payload;
};

#include "cashaddr_token_type_vectors.ipp"

// CashAddr spec, version byte: the low three bits select the hash size.
constexpr size_t cashaddr_hash_sizes[] = {20, 24, 28, 32, 40, 48, 56, 64};

// CashAddr spec: 5-bit groups to bytes, dropping the zero padding.
data_chunk to_bytes(data_chunk const& groups) {
    data_chunk out;
    uint32_t acc = 0;
    size_t bits = 0;
    for (auto const group : groups) {
        acc = (acc << 5) | group;
        bits += 5;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(uint8_t(acc >> bits));
        }
    }
    return out;
}

std::optional<config::network> network_of(std::string_view prefix) {
    if (prefix == "bitcoincash") return config::network::mainnet;
    if (prefix == "bchtest") return config::network::testnet;
    if (prefix == "bchreg") return config::network::regtest;
    return std::nullopt;
}

} // namespace

TEST_CASE("bchn cashaddr token type vectors decode to their type and payload", "[token_tests][cashaddr_token_types]") {
    for (auto const& v : cashaddr_token_type_vectors) {
        INFO(v.cashaddr);
        auto const decoded = cashaddr::decode_checked(v.cashaddr, "");
        REQUIRE(decoded);
        CHECK(decoded->first == v.cashaddr.substr(0, v.cashaddr.find(':')));

        auto const content = to_bytes(decoded->second);
        REQUIRE( ! content.empty());
        uint8_t const version = content[0];
        CHECK(int(version >> 3) == int(v.type));
        CHECK(cashaddr_hash_sizes[version & 0x07] == v.payload_size);
        CHECK(encode_base16(byte_span(content).subspan(1)) == v.payload);
        CHECK(cashaddr::encode(decoded->first, decoded->second) == v.cashaddr);
    }
}

TEST_CASE("bchn cashaddr token type vectors parse as payment addresses", "[token_tests][cashaddr_token_types]") {
    size_t checked = 0;
    for (auto const& v : cashaddr_token_type_vectors) {
        auto const prefix = v.cashaddr.substr(0, v.cashaddr.find(':'));
        auto const net = network_of(prefix);
        bool const is_script = v.type == 1 || v.type == 3;
        bool const supported = net && v.type <= 3
            && (v.payload_size == 20 || (is_script && v.payload_size == 32));
        if ( ! supported) continue;

        INFO(v.cashaddr);
        auto const address = payment_address::parse_from(v.cashaddr);
        REQUIRE(address);
        CHECK(encode_base16(address->hash_span()) == v.payload);
        CHECK(address->encoded_cashaddr(*net, v.type >= 2) == v.cashaddr);
        ++checked;
    }
    // The other vectors carry types or hash sizes that are not P2PKH/P2SH
    // payment addresses, or prefixes of no network.
    CHECK(checked == 36);
}

#endif // KTH_CURRENCY_BCH

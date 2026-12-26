// Copyright (c) 2022-present The Bitcoin developers
// Copyright (c) 2016-present Knuth Project developers.
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// Port of Bitcoin Cash Node src/test/token_tests.cpp (MIT license), onto the
// Knuth equivalents: token::encoding::from_data / to_data for the prefix
// encoding, and transaction::validate_tokens / validate_token_birth for
// CheckTxTokens.

#include <test_helpers.hpp>

#include <functional>

#include <fmt/format.h>

using namespace kth;
using namespace kd;

#if defined(KTH_CURRENCY_BCH)

namespace {

struct token_prefix_valid_vector {
    std::string_view prefix;
    std::string_view category;
    uint64_t amount;
    bool has_nft;
    std::string_view capability;
    std::string_view commitment;
};

struct token_prefix_invalid_vector {
    std::string_view prefix;
    std::string_view bchn_exception_message;
};

#include "token_prefix_vectors.ipp"

// BCHN: token::MAX_CONSENSUS_COMMITMENT_LENGTH_UPGRADE9 and _UPGRADE12.
constexpr size_t bchn_commitment_limit_upgrade9 = 40;
constexpr size_t bchn_commitment_limit_upgrade12 = 128;

// BCHN chainparams.cpp, mainnet: upgrade9Height = 792772. CheckTxTokens
// rejects token UTXOs created below upgrade9Height + 1.
constexpr size_t bchn_mainnet_first_token_height = 792772 + 1;

// The largest commitment the Knuth prefix decoder reads
// (token::encoding::max_commitment_size). Longer commitments are a found
// divergence: BCHN decodes them and rejects them later as oversized.
constexpr size_t knuth_max_decoded_commitment = 520;

// A P2PKH locking script that follows the token prefix in the BCHN vectors
// built from GenRandomScriptPubKeyHexForAStandardDestination(); fixed here so
// the test is deterministic.
constexpr std::string_view p2pkh_hex = "76a914905f933de850988603aafeeb2fd7fce61e66fe5d88ac";

data_chunk from_hex(std::string_view hex) {
    auto decoded = decode_base16(hex);
    REQUIRE(decoded);
    return std::move(*decoded);
}

hash_digest make_hash(uint8_t fill) {
    hash_digest h{};
    h.fill(fill);
    return h;
}

chain::capability_t to_capability(std::string_view name) {
    if (name == "mutable") return chain::capability_t::mut;
    if (name == "minting") return chain::capability_t::minting;
    REQUIRE(name == "none");
    return chain::capability_t::none;
}

// The Knuth error for each failure class BCHN reports in
// token_tests_prefix_invalid.json ("bchn_exception_message").
code expected_error(std::string_view bchn_message) {
    if (bchn_message.starts_with("Invalid token bitfield")) return error::invalid_bitfield;
    if (bchn_message == "end of data") return error::read_past_end_of_buffer;
    if (bchn_message == "non-canonical ReadCompactSize") return error::invalid_size;
    if (bchn_message == "token commitment may not be empty") return error::token_commitment_bitfield_mismatch;
    if (bchn_message == "token amount may not be 0") return error::token_amount_bitfield_mismatch;
    if (bchn_message == "amount out of range") return error::token_amount_overflow;
    FAIL(fmt::format("unmapped BCHN exception message: {}", bchn_message));
    return error::success;
}

// Decode the token prefix of a locking script that starts with PREFIX_BYTE.
// Returns the token and the bytes left after it.
std::pair<expect<chain::token_data_t>, data_chunk> decode_prefix(data_chunk const& locking) {
    REQUIRE( ! locking.empty());
    REQUIRE(locking.front() == chain::encoding::PREFIX_BYTE);
    byte_reader reader(byte_span(locking).subspan(1));
    auto token = chain::token::encoding::from_data(reader);
    data_chunk rest;
    if (token) {
        auto const tail = reader.read_remaining_bytes();
        REQUIRE(tail);
        rest.assign(tail->begin(), tail->end());
    }
    return {std::move(token), std::move(rest)};
}

data_chunk encode_prefix(chain::token_data_t const& token, data_chunk const& script) {
    data_chunk out{chain::encoding::PREFIX_BYTE};
    extend_data(out, chain::token::encoding::to_data(token));
    extend_data(out, script);
    return out;
}

// What a node reads off the wire for an output with these locking bytes.
chain::output parse_wire_output(uint64_t value, data_chunk const& locking) {
    chain::output const raw(value, chain::script(locking, false), chain::token_data_opt{});
    auto const wire = to_data_chunk(raw, true);
    byte_reader reader(wire);
    auto parsed = chain::output::from_data(reader, true);
    REQUIRE(parsed);
    REQUIRE(reader.is_exhausted());
    return std::move(*parsed);
}

void check_valid_vector(token_prefix_valid_vector const& v) {
    auto const payload = from_hex(v.prefix);
    auto const [token, rest] = decode_prefix(payload);
    REQUIRE(token);
    CHECK(rest.empty());
    // The JSON category is the big-endian (display) form of the id.
    CHECK(encode_hash(token->id) == v.category);
    CHECK(uint64_t(chain::get_amount(*token)) == v.amount);
    CHECK(chain::has_nft(*token) == v.has_nft);
    if (v.has_nft) {
        CHECK(chain::get_nft_capability(*token) == to_capability(v.capability));
        CHECK(encode_base16(chain::get_nft_commitment(*token)) == v.commitment);
    }
    CHECK(encode_prefix(*token, {}) == payload);

    auto const output = parse_wire_output(1000, payload);
    REQUIRE(output.token_data());
    CHECK(*output.token_data() == *token);
    CHECK(output.script().bytes().empty());
}

struct token_prefix_extra_valid_vector {
    std::string_view name;
    chain::capability_t capability;
    uint64_t amount;
    size_t commitment_size;    // commitment is commitment_size bytes of 0xcc
    std::string_view head;     // PREFIX_BYTE, category, bitfield, commitment length
    std::string_view tail;     // amount
};

constexpr std::string_view bb_category = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";

// GenVectors_PrefixTokenEncoding_Valid() entries that are not in
// token_tests_prefix_valid.json.
token_prefix_extra_valid_vector const extra_valid_vectors[] = {
    {"2-byte immutable NFT; 253 fungible", chain::capability_t::none, 253, 2,
        "efbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb7002", "fdfd00"},
    {"80-byte OUT OF CONSENSUS immutable NFT; 65536 fungible", chain::capability_t::none, 65536, 80,
        "efbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb7050", "fe00000100"},
    {"520-byte, mutable NFT; 4294967296 fungible", chain::capability_t::mut, 4294967296, 520,
        "efbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb71fd0802", "ff0000000001000000"},
    {"32 MiB, mutable NFT; 4294967296 fungible", chain::capability_t::mut, 4294967296, 0x2000000,
        "efbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb71fe00000002", "ff0000000001000000"},
    {"400-byte, minting NFT; 9223372036854775807 fungible", chain::capability_t::minting, 9223372036854775807, 400,
        "efbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb72fd9001", "ffffffffffffffff7f"},
    {"520-byte, minting NFT; 9223372036854775807 fungible", chain::capability_t::minting, 9223372036854775807, 520,
        "efbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb72fd0802", "ffffffffffffffff7f"},
    {"32 MiB, minting NFT; 9223372036854775807 fungible", chain::capability_t::minting, 9223372036854775807, 0x2000000,
        "efbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb72fe00000002", "ffffffffffffffff7f"},
};

void check_extra_valid_vector(token_prefix_extra_valid_vector const& v) {
    auto const spk = from_hex(p2pkh_hex);
    data_chunk const commitment(v.commitment_size, 0xcc);
    auto payload = from_hex(v.head);
    extend_data(payload, commitment);
    extend_data(payload, from_hex(v.tail));
    extend_data(payload, spk);

    auto const [token, rest] = decode_prefix(payload);
    REQUIRE(token);
    CHECK(rest == spk);
    CHECK(encode_hash(token->id) == bb_category);
    CHECK(uint64_t(chain::get_amount(*token)) == v.amount);
    CHECK(chain::get_nft_capability(*token) == v.capability);
    CHECK(chain::get_nft_commitment(*token) == commitment);
    CHECK(encode_prefix(*token, spk) == payload);
}

} // namespace

TEST_CASE("bchn token prefix json vectors valid", "[token_tests][token_prefix]") {
    size_t checked = 0;
    for (auto const& v : token_prefix_valid_vectors) {
        if (v.commitment.size() / 2 > knuth_max_decoded_commitment) continue;
        INFO(v.prefix.substr(0, 200));
        check_valid_vector(v);
        ++checked;
    }
    CHECK(checked == std::size(token_prefix_valid_vectors) - 1);
}

// Divergence: BCHN decodes commitments up to MAX_SIZE (32 MiB) and rejects
// the ones above the consensus limit later, in CheckTxTokens. Knuth's decoder
// stops at 520 bytes, so these outputs stay unparsed locking bytecode.
TEST_CASE("bchn token prefix vectors valid with commitments over 520 bytes", "[token_tests][token_prefix][!shouldfail]") {
    for (auto const& v : token_prefix_valid_vectors) {
        if (v.commitment.size() / 2 <= knuth_max_decoded_commitment) continue;
        check_valid_vector(v);
    }
    for (auto const& v : extra_valid_vectors) {
        if (v.commitment_size <= knuth_max_decoded_commitment) continue;
        INFO(v.name);
        check_extra_valid_vector(v);
    }
}

TEST_CASE("bchn token prefix vectors valid", "[token_tests][token_prefix]") {
    for (auto const& v : extra_valid_vectors) {
        if (v.commitment_size > knuth_max_decoded_commitment) continue;
        INFO(v.name);
        check_extra_valid_vector(v);
    }
}

TEST_CASE("bchn token prefix json vectors invalid", "[token_tests][token_prefix]") {
    for (auto const& v : token_prefix_invalid_vectors) {
        INFO(fmt::format("{} ({})", v.prefix, v.bchn_exception_message));
        auto const payload = from_hex(v.prefix);
        auto const [token, rest] = decode_prefix(payload);
        REQUIRE_FALSE(token);
        CHECK(token.error() == expected_error(v.bchn_exception_message));

        // Unparseable prefixes stay raw locking bytecode, byte for byte.
        auto const output = parse_wire_output(1000, payload);
        CHECK_FALSE(output.token_data());
        CHECK(output.script().bytes() == payload);
    }
}

TEST_CASE("bchn token prefix vectors invalid", "[token_tests][token_prefix]") {
    // prefix_token_encoding_test_vectors_invalid entries that are not in
    // token_tests_prefix_invalid.json.
    SECTION("Has commitment length without NFT (1 fungible)") {
        auto const payload = from_hex("efbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb5001cc01");
        auto const [token, rest] = decode_prefix(payload);
        REQUIRE_FALSE(token);
        CHECK(token.error() == error::invalid_bitfield);
    }
    SECTION("Commitment length must not be larger than 32 MiB") {
        // BCHN fails with "ReadCompactSize(): size too large"; Knuth rejects
        // any commitment length over 520 bytes before reading it.
        auto const payload = from_hex(fmt::format("{}{}fc",
            "efbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb70fe01000002", std::string(42 * 2, 'c')));
        auto const [token, rest] = decode_prefix(payload);
        REQUIRE_FALSE(token);
        CHECK(token.error() == error::invalid_script_size);
    }
}

// check_consensus_misc_activation
// ---------------------------------------------------------------------------

namespace {

constexpr uint8_t bitfield_amount = 0x10;
constexpr uint8_t bitfield_nft = 0x20;
constexpr uint8_t bitfield_commitment = 0x40;
constexpr uint8_t capability_minting = 0x02;

data_chunk compact_size(uint64_t n) {
    if (n < 0xfd) return {uint8_t(n)};
    REQUIRE(n <= 0xffff);
    return {0xfd, uint8_t(n), uint8_t(n >> 8)};
}

// PREFIX_BYTE + category + bitfield [+ commitment] + amount 0x42 + P2PKH,
// built byte by byte as in the BCHN test.
data_chunk token_locking(hash_digest const& category, uint8_t bitfield, data_chunk const& commitment) {
    data_chunk out{chain::encoding::PREFIX_BYTE};
    extend_data(out, category);
    out.push_back(bitfield);
    if ( ! commitment.empty()) {
        extend_data(out, compact_size(commitment.size()));
        extend_data(out, commitment);
    }
    out.push_back(0x42);
    extend_data(out, from_hex(p2pkh_hex));
    return out;
}

chain::transaction make_tx(chain::output_point const& prevout, chain::output const& prev, chain::output const& out) {
    chain::input::list inputs;
    inputs.emplace_back(prevout, chain::script{}, 0xffffffff);
    chain::transaction tx(2, 0, std::move(inputs), chain::output::list{out});
    tx.inputs()[0].previous_output().validation.cache = prev;
    tx.inputs()[0].previous_output().validation.height = bchn_mainnet_first_token_height;
    return tx;
}

chain::output p2pkh_output(chain::token_data_opt token = {}) {
    return chain::output(0x030201, chain::script(from_hex(p2pkh_hex), false), std::move(token));
}

// A tx spending the token output it creates: the prevout carries the same
// token data under a P2PKH script.
chain::transaction make_token_spend_tx(chain::output const& out, uint8_t prevout_fill) {
    return make_tx({make_hash(prevout_fill), 7}, p2pkh_output(out.token_data()), out);
}

script_flags_t const pre_tokens = to_flags(machine::upgrade::bch_gauss);
script_flags_t const descartes = to_flags(machine::upgrade::bch_descartes);
script_flags_t const leibniz = to_flags(machine::upgrade::bch_leibniz);

} // namespace

TEST_CASE("bchn token consensus misc activation", "[token_tests][token_activation]") {
    auto const regular = make_tx({make_hash(0x01), 3}, p2pkh_output(), p2pkh_output());

    auto const spend_out = parse_wire_output(0x030201,
        token_locking(make_hash(0x02), bitfield_amount | bitfield_nft | bitfield_commitment | capability_minting,
            data_chunk(32, 0x5a)));
    REQUIRE(spend_out.token_data());
    CHECK(chain::get_amount(*spend_out.token_data()) == 0x42);
    CHECK(spend_out.script().bytes() == from_hex(p2pkh_hex));
    auto const good_spend = make_token_spend_tx(spend_out, 0x03);

    auto const empty_commitment_out = parse_wire_output(0x030201,
        token_locking(make_hash(0x04), bitfield_amount | bitfield_nft, {}));
    REQUIRE(empty_commitment_out.token_data());
    CHECK(chain::get_nft_commitment(*empty_commitment_out.token_data()).empty());
    auto const good_spend_empty_commitment = make_token_spend_tx(empty_commitment_out, 0x05);

    // Genesis: the category is the txid of an input spending output 0.
    auto const mint_txid = make_hash(0x06);
    auto const mint_out = parse_wire_output(0x030201,
        token_locking(mint_txid, bitfield_amount | bitfield_nft | bitfield_commitment | capability_minting,
            data_chunk(32, 0x5b)));
    REQUIRE(mint_out.token_data());
    auto const good_mint = make_tx({mint_txid, 0}, p2pkh_output(), mint_out);
    auto const bad_mint = make_tx({mint_txid, 1}, p2pkh_output(), mint_out);

    auto const oversized = [](size_t size, uint8_t fill) {
        return parse_wire_output(0x030201,
            token_locking(make_hash(fill), bitfield_amount | bitfield_nft | bitfield_commitment | capability_minting,
                data_chunk(size, 0xcc)));
    };
    auto const oversized9_out = oversized(bchn_commitment_limit_upgrade9 + 1, 0x07);
    auto const oversized12_out = oversized(bchn_commitment_limit_upgrade12 + 1, 0x08);
    REQUIRE(oversized9_out.token_data());
    REQUIRE(oversized12_out.token_data());
    auto const oversized9 = make_token_spend_tx(oversized9_out, 0x09);
    auto const oversized12 = make_token_spend_tx(oversized12_out, 0x0a);

    // BCHN: MAX_SCRIPT_ELEMENT_SIZE_LEGACY * 2. BCHN decodes it and keeps the
    // token on the prevout; Knuth leaves it unparsed, so the prevout is the
    // same raw locking bytecode it would have stored.
    auto const oversized_1040_out = oversized(520 * 2, 0x0b);
    CHECK_FALSE(oversized_1040_out.token_data());
    auto const oversized_1040 = make_tx({make_hash(0x0c), 7}, oversized_1040_out, oversized_1040_out);

    auto bad_output_locking = token_locking(make_hash(0x0d),
        bitfield_amount | bitfield_nft | bitfield_commitment | capability_minting, {});
    // Commitment length 0x0209 with only 33 bytes behind it.
    bad_output_locking.insert(bad_output_locking.begin() + 34, {0xfd, 0x09, 0x02});
    bad_output_locking.insert(bad_output_locking.begin() + 37, 32, 0x5c);
    auto const bad_output_out = parse_wire_output(0x030201, bad_output_locking);
    CHECK_FALSE(bad_output_out.token_data());
    auto const bad_output = make_tx({make_hash(0x0e), 7}, p2pkh_output(), bad_output_out);

    auto bad_input_locking = token_locking(make_hash(0x0f),
        bitfield_amount | bitfield_nft | bitfield_commitment | capability_minting, {});
    // Commitment length 0x26eb with only 33 bytes behind it.
    bad_input_locking.insert(bad_input_locking.begin() + 34, {0xfd, 0xeb, 0x26});
    bad_input_locking.insert(bad_input_locking.begin() + 37, 32, 0x5d);
    auto const bad_input_prev = parse_wire_output(0x030201, bad_input_locking);
    CHECK_FALSE(bad_input_prev.token_data());
    auto const bad_input = make_tx({make_hash(0x10), 7}, bad_input_prev,
        chain::output(0x030201, chain::script(data_chunk{0x51}, false), chain::token_data_opt{}));

    SECTION("before activation") {
        CHECK(regular.validate_tokens(pre_tokens) == error::success);
        // It is possible to create token outputs, even bogus ones.
        CHECK(good_mint.validate_tokens(pre_tokens) == error::success);
        CHECK(bad_mint.validate_tokens(pre_tokens) == error::success);
        CHECK(bad_output.validate_tokens(pre_tokens) == error::success);
        // Inputs with PREFIX_BYTE cannot be spent.
        CHECK(good_spend.validate_tokens(pre_tokens) == error::token_pre_activation_input);
        CHECK(good_spend_empty_commitment.validate_tokens(pre_tokens) == error::token_pre_activation_input);
        CHECK(oversized9.validate_tokens(pre_tokens) == error::token_pre_activation_input);
        CHECK(oversized12.validate_tokens(pre_tokens) == error::token_pre_activation_input);
        CHECK(oversized_1040.validate_tokens(pre_tokens) == error::token_pre_activation_input);
        CHECK(bad_input.validate_tokens(pre_tokens) == error::token_pre_activation_input);
    }

    SECTION("after activation") {
        CHECK(regular.validate_tokens(descartes) == error::success);
        CHECK(good_spend.validate_tokens(descartes) == error::success);
        CHECK(good_spend_empty_commitment.validate_tokens(descartes) == error::success);
        CHECK(good_mint.validate_tokens(descartes) == error::success);
        CHECK(bad_mint.validate_tokens(descartes) == error::token_invalid_category);

        CHECK(oversized9.validate_tokens(descartes) == error::token_commitment_oversized);
        CHECK(oversized12.validate_tokens(descartes) == error::token_commitment_oversized);
        // BCHN: bad-txns-token-commitment-oversized. Knuth rejects the same
        // tx as an unparseable token prefix (see the 520-byte divergence).
        CHECK(oversized_1040.validate_tokens(descartes) == error::token_unparseable_output);

        CHECK(bad_output.validate_tokens(descartes) == error::token_unparseable_output);
        CHECK(bad_input.validate_tokens(descartes) == error::token_unparseable_input);
    }

    SECTION("after upgrade 12 the commitment limit is 128 bytes") {
        CHECK(oversized9.validate_tokens(leibniz) == error::success);
        CHECK(oversized12.validate_tokens(leibniz) == error::token_commitment_oversized);
        CHECK(oversized_1040.validate_tokens(leibniz) == error::token_unparseable_output);
    }

    SECTION("token UTXOs created before activation cannot be spent") {
        auto check_birth = [](chain::transaction const& tx, size_t height) {
            tx.inputs()[0].previous_output().validation.height = height;
            return tx.validate_token_birth(descartes, config::network::mainnet);
        };
        CHECK(check_birth(good_spend, bchn_mainnet_first_token_height) == error::success);
        CHECK(check_birth(good_spend, bchn_mainnet_first_token_height - 1) == error::token_input_created_pre_activation);
        CHECK(check_birth(good_spend_empty_commitment, bchn_mainnet_first_token_height) == error::success);
        CHECK(check_birth(good_spend_empty_commitment, bchn_mainnet_first_token_height - 1) == error::token_input_created_pre_activation);
        // A prevout without token data has no birth restriction.
        CHECK(check_birth(regular, bchn_mainnet_first_token_height - 1) == error::success);
    }
}

// check_tx_tokens_esoteric_failure_modes
// ---------------------------------------------------------------------------

namespace {

// BCHN MakeValidContext: two inputs spending output 0 of distinct txs, each
// carrying 100 tokens (plus a 32-byte minting NFT when has_nft) of its own
// category, and two outputs that carry the same tokens on. Outputs cannot be
// changed once in a transaction, so mutate_output edits them before.
using output_mutator = std::function<void(size_t, chain::token_data_opt&)>;

chain::transaction make_valid_context(bool has_nft, output_mutator const& mutate_output = {}) {
    chain::input::list inputs;
    chain::output::list outputs;
    std::vector<chain::output> prevouts;
    for (uint8_t i = 0; i < 2; ++i) {
        auto const category = make_hash(uint8_t(0x20 + i));
        auto token = has_nft
            ? chain::make_both(category, 100, chain::capability_t::minting, data_chunk(32, uint8_t(0x30 + i)))
            : chain::make_fungible(category, 100);
        inputs.emplace_back(chain::output_point{make_hash(uint8_t(0x40 + i)), 0}, chain::script{}, 0xffffffff);
        prevouts.emplace_back(100'000'000, chain::script(data_chunk{0x51}, false), chain::token_data_opt{token});
        chain::token_data_opt output_token{token};
        if (mutate_output) mutate_output(i, output_token);
        outputs.emplace_back(100'000'000, chain::script(data_chunk{0x51}, false), std::move(output_token));
    }
    chain::transaction tx(2, 0, std::move(inputs), std::move(outputs));
    for (size_t i = 0; i < prevouts.size(); ++i) {
        tx.inputs()[i].previous_output().validation.cache = prevouts[i];
    }
    return tx;
}

// Mutate the token of the first output only.
template <typename F>
output_mutator first_output(F f) {
    return [f](size_t i, chain::token_data_opt& token) {
        if (i != 0) return;
        REQUIRE(token);
        f(*token);
    };
}

chain::token_data_t& input_token(chain::transaction const& tx) {
    auto& token = tx.inputs()[0].previous_output().validation.cache.token_data();
    REQUIRE(token);
    return *token;
}

void set_amount(chain::token_data_t& token, uint64_t amount) {
    if (auto* f = std::get_if<chain::fungible>(&token.data)) {
        f->amount = chain::amount_t(amount);
        return;
    }
    std::get<chain::both_kinds>(token.data).fungible_part.amount = chain::amount_t(amount);
}

void set_commitment(chain::token_data_t& token, data_chunk commitment) {
    std::get<chain::both_kinds>(token.data).non_fungible_part.commitment = std::move(commitment);
}

void set_capability(chain::token_data_t& token, chain::capability_t capability) {
    std::get<chain::both_kinds>(token.data).non_fungible_part.capability = capability;
}

} // namespace

TEST_CASE("bchn validate tokens esoteric failure modes", "[token_tests][token_esoteric]") {
    SECTION("the valid context passes") {
        CHECK(make_valid_context(true).validate_tokens(descartes) == error::success);
        CHECK(make_valid_context(false).validate_tokens(descartes) == error::success);
    }

    SECTION("an input NFT capability outside none/mutable/minting is rejected") {
        // BCHN: bad-txns-token-bad-bitfield. Knuth ignores the input NFT and
        // rejects the output that relies on it.
        auto tx = make_valid_context(true);
        set_capability(input_token(tx), chain::capability_t(0x0f));
        CHECK(tx.validate_tokens(descartes) != error::success);
    }

    SECTION("negative amounts are rejected") {
        // BCHN: bad-txns-token-amount-negative
        auto tx = make_valid_context(true);
        set_amount(input_token(tx), uint64_t(-1));
        CHECK(tx.validate_tokens(descartes) == error::token_amount_negative);

        tx = make_valid_context(true, first_output([](auto& t) { set_amount(t, uint64_t(-1)); }));
        CHECK(tx.validate_tokens(descartes) == error::token_amount_negative);
    }

    SECTION("fungible-only tokens with amount 0 are rejected") {
        // BCHN: bad-txns-token-non-nft-amount-zero
        auto tx = make_valid_context(false);
        set_amount(input_token(tx), 0);
        CHECK(tx.validate_tokens(descartes) == error::token_fungible_only_amount_zero);

        tx = make_valid_context(false, first_output([](auto& t) { set_amount(t, 0); }));
        CHECK(tx.validate_tokens(descartes) == error::token_fungible_only_amount_zero);
    }

    SECTION("commitments over the consensus limit are rejected") {
        // BCHN: bad-txns-token-commitment-oversized
        for (auto const [flags, limit] : {std::pair{descartes, bchn_commitment_limit_upgrade9},
                                          std::pair{leibniz, bchn_commitment_limit_upgrade12}}) {
            INFO(fmt::format("limit {}", limit));
            auto at_limit = make_valid_context(true,
                first_output([limit](auto& t) { set_commitment(t, data_chunk(limit, 0xcc)); }));
            set_commitment(input_token(at_limit), data_chunk(limit, 0xcc));
            CHECK(at_limit.validate_tokens(flags) == error::success);

            auto tx = make_valid_context(true);
            set_commitment(input_token(tx), data_chunk(limit + 1, 0xcc));
            CHECK(tx.validate_tokens(flags) == error::token_commitment_oversized);

            tx = make_valid_context(true,
                first_output([limit](auto& t) { set_commitment(t, data_chunk(limit + 1, 0xcc)); }));
            CHECK(tx.validate_tokens(flags) == error::token_commitment_oversized);
        }
    }

    SECTION("inputs cannot carry token data before activation") {
        // BCHN: bad-txns-vin-tokenprefix-preactivation
        CHECK(make_valid_context(true).validate_tokens(pre_tokens) == error::token_pre_activation_input);

        // Nor a locking script that starts with PREFIX_BYTE, without token data.
        auto tx = make_valid_context(true, [](size_t, chain::token_data_opt& token) { token.reset(); });
        for (auto const& in : tx.inputs()) {
            auto& cache = in.previous_output().validation.cache;
            cache.set_token_data(chain::token_data_opt{});
            data_chunk locking{chain::encoding::PREFIX_BYTE};
            extend_data(locking, cache.script().bytes());
            cache.set_script(chain::script(locking, false));
        }
        CHECK(tx.validate_tokens(pre_tokens) == error::token_pre_activation_input);
    }
}

// Divergence: BCHN CheckTokenData rejects any token whose bitfield is not
// valid (bad-txns-token-bad-bitfield), also on outputs. validate_tokens does
// not check the NFT capability, so an output with capability 0x0f passes when
// the tx spends a minting NFT of the category. The wire decoder rejects such a
// bitfield, so this needs a token built in memory.
TEST_CASE("bchn validate tokens rejects an output NFT capability outside none/mutable/minting", "[token_tests][token_esoteric][!shouldfail]") {
    auto const tx = make_valid_context(true,
        first_output([](auto& t) { set_capability(t, chain::capability_t(0x0f)); }));
    CHECK(tx.validate_tokens(descartes) != error::success);
}

// token_safeamount_cannot_be_negative / token_safeamount_cannot_serialize_zero
// ---------------------------------------------------------------------------

TEST_CASE("bchn token amount range", "[token_tests][token_amount]") {
    auto const category = make_hash(0x50);
    CHECK_FALSE(chain::is_valid(chain::make_fungible(category, 0)));
    CHECK(chain::is_valid(chain::make_fungible(category, 1)));
    CHECK(chain::is_valid(chain::make_fungible(category, 9223372036854775807ULL)));
    CHECK_FALSE(chain::is_valid(chain::make_fungible(category, 9223372036854775808ULL)));
    // BCHN: SafeAmount::fromIntUnchecked(-1).
    CHECK_FALSE(chain::is_valid(chain::make_fungible(category, uint64_t(-1))));
}

TEST_CASE("bchn token amount cannot be decoded negative or zero", "[token_tests][token_amount]") {
    auto decode = [](std::string_view amount_hex) {
        auto payload = from_hex(fmt::format("ef{}10{}", bb_category, amount_hex));
        return decode_prefix(payload).first;
    };
    // BCHN: CompactSize(uint64_t(-1)) throws AmountOutOfRangeError.
    auto const negative = decode("ffffffffffffffffff");
    REQUIRE_FALSE(negative);
    CHECK(negative.error() == error::token_amount_overflow);
    // BCHN: CompactSize(0) throws AmountMustNotBeZeroError.
    auto const zero = decode("00");
    REQUIRE_FALSE(zero);
    CHECK(zero.error() == error::token_amount_bitfield_mismatch);
}

// Divergence: BCHN refuses to serialize a zero or negative SafeAmount
// (AmountMustNotBeZeroError / AmountOutOfRangeError). Knuth's encoder writes
// whatever amount the token holds.
TEST_CASE("bchn token amount cannot be encoded negative or zero", "[token_tests][token_amount][!shouldfail]") {
    for (uint64_t amount : {uint64_t(0), uint64_t(-1)}) {
        INFO(amount);
        data_chunk buffer(16);
        byte_writer writer(buffer);
        auto const encoded = chain::token::encoding::to_data(writer, chain::fungible{chain::amount_t(amount)});
        CHECK_FALSE(encoded);
    }
}

#endif // KTH_CURRENCY_BCH

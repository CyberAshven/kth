// Copyright (c) 2016-present Knuth Project developers.
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test_helpers.hpp>

#include <cstddef>
#include <cstdint>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <kth/node/mining/work.hpp>
#include <kth/node/sv2/jd_coinbase_tag.hpp>

using namespace kth;
using namespace kth::node::sv2;

namespace {

data_chunk bytes(std::string_view text) {
    return data_chunk(text.begin(), text.end());
}

// The marker line, then `lines`, each after a 0x0F.
data_chunk tag(std::initializer_list<std::string_view> lines) {
    auto out = bytes(share_chain_tag_marker);
    for (auto const line : lines) {
        out.push_back(share_chain_tag_separator);
        out.insert(out.end(), line.begin(), line.end());
    }
    return out;
}

data_chunk push(data_chunk const& data) {
    data_chunk out{static_cast<uint8_t>(data.size())};
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

data_chunk concat(std::initializer_list<data_chunk> parts) {
    data_chunk out;
    for (auto const& part : parts) out.insert(out.end(), part.begin(), part.end());
    return out;
}

struct coinbase_parts {
    data_chunk prefix;
    data_chunk suffix;
};

// A pool job's coinbase split around the extranonce: `before` is the
// scriptSig up to the extranonce, `after` the scriptSig after it.
coinbase_parts coinbase(data_chunk const& before, size_t extranonce, data_chunk const& after) {
    coinbase_parts parts;
    parts.prefix = {2, 0, 0, 0, 1};
    parts.prefix.insert(parts.prefix.end(), 32, uint8_t{0});
    parts.prefix.insert(parts.prefix.end(), 4, uint8_t{0xff});
    parts.prefix.push_back(static_cast<uint8_t>(before.size() + extranonce + after.size()));
    parts.prefix.insert(parts.prefix.end(), before.begin(), before.end());
    parts.suffix = after;
    // Sequence, one output of one satoshi to OP_TRUE, locktime.
    parts.suffix.insert(parts.suffix.end(),
        {0xff, 0xff, 0xff, 0xff, 1, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0x51, 0, 0, 0, 0});
    return parts;
}

// The scriptSig P2Pool builds: the height, the aux flags, the extranonce push,
// the nanosecond time, then `tag_push` (one push holding the tag).
coinbase_parts p2pool(data_chunk const& tag_push, size_t extranonce = 12) {
    data_chunk const before{0x02, 0x10, 0x27, 0x01, 0x00, static_cast<uint8_t>(extranonce)};
    data_chunk const nsecs{0x08, 1, 2, 3, 4, 5, 6, 7, 8};
    return coinbase(before, extranonce, concat({nsecs, tag_push}));
}

std::optional<std::string> chain_of(coinbase_parts const& parts, size_t extranonce = 12) {
    return share_chain_line(parts.prefix, parts.suffix, extranonce);
}

// `text` split at every `separator`.
std::vector<std::string> split(std::string_view text, char separator) {
    std::vector<std::string> parts;
    size_t start = 0;
    for (;;) {
        auto const end = text.find(separator, start);
        parts.emplace_back(text.substr(start, end - start));
        if (end == std::string_view::npos) return parts;
        start = end + 1;
    }
}

// The rows of test/coinbase-tag-examples.tsv, a copy byte for byte of the
// examples of the share-chain tag rules that the pool tests against: one
// example a line, fields split by a tab, "#" a comment line.
std::vector<std::vector<std::string>> tag_examples() {
    std::ifstream file(KTH_NODE_SV2_TAG_EXAMPLES, std::ios::binary);
    REQUIRE(file);
    std::string const text((std::istreambuf_iterator<char>(file)),
        std::istreambuf_iterator<char>());
    std::vector<std::vector<std::string>> rows;
    for (auto line : split(text, '\n')) {
        if (line.ends_with('\r')) line.pop_back();
        if (line.empty() || line.starts_with('#')) continue;
        rows.push_back(split(line, '\t'));
    }
    return rows;
}

uint8_t hex_byte(std::string_view digits) {
    REQUIRE(digits.size() == 2);
    return static_cast<uint8_t>(std::stoi(std::string(digits), nullptr, 16));
}

// A text field of the examples without its escapes: \\ a backslash, \t a
// tab and \xHH any byte.
std::string unescape(std::string_view field) {
    std::string out;
    for (size_t at = 0; at < field.size(); ++at) {
        if (field[at] != '\\') {
            out += field[at];
            continue;
        }
        REQUIRE(at + 1 < field.size());
        auto const kind = field[++at];
        if (kind == '\\') out += '\\';
        else if (kind == 't') out += '\t';
        else {
            REQUIRE(kind == 'x');
            out += static_cast<char>(hex_byte(field.substr(at + 1, 2)));
            at += 2;
        }
    }
    return out;
}

data_chunk from_hex(std::string_view hex) {
    REQUIRE(hex.size() % 2 == 0);
    data_chunk out;
    for (size_t at = 0; at < hex.size(); at += 2) out.push_back(hex_byte(hex.substr(at, 2)));
    return out;
}

} // namespace

TEST_CASE("sv2 JD reads the share chain from the tag of a pool job", "[sv2 jd]") {
    STATIC_REQUIRE(share_chain_line_size == 6);
    auto const pool_tag = tag({"pool", "p2pool 0.1", "q7xnyd"});
    // P2Pool writes its tag after the extranonce, in the suffix.
    REQUIRE(chain_of(p2pool(push(pool_tag))) == "q7xnyd");
    // The extranonce is the channel's whole one: its prefix and what miners roll.
    REQUIRE(chain_of(p2pool(push(pool_tag), 16), 16) == "q7xnyd");
    REQUIRE(chain_of(p2pool(push(tag({"", "", "q7xnyd"})))) == "q7xnyd");
    // Lines after the chain line are allowed.
    REQUIRE(chain_of(p2pool(push(tag({"pool", "node", "q7xnyd", "later", ""})))) == "q7xnyd");
    // A tag before the extranonce is read too.
    auto const in_prefix = coinbase(concat({data_chunk{0x01, 0x0b}, push(pool_tag),
        data_chunk{12}}), 12, {});
    REQUIRE(chain_of(in_prefix) == "q7xnyd");
    // Pushes of every size opcode and operations that push nothing are read
    // past, and a tag in a push of any size opcode is read.
    for (auto const& opcode : {data_chunk{0x4c, 20}, data_chunk{0x4d, 20, 0},
            data_chunk{0x4e, 20, 0, 0, 0}}) {
        CAPTURE(opcode.front());
        REQUIRE(chain_of(p2pool(concat({opcode, data_chunk(20, 'x'), data_chunk{0x00, 0x61},
            push(pool_tag)}))) == "q7xnyd");
        auto sized = opcode;
        sized[1] = static_cast<uint8_t>(pool_tag.size());
        REQUIRE(chain_of(p2pool(concat({sized, pool_tag}))) == "q7xnyd");
    }
    // The first share-chain tag counts; a push that is none is passed over.
    REQUIRE(chain_of(p2pool(concat({push(bytes("/kth/")), push(tag({"a", "b", ""})),
        push(pool_tag), push(tag({"a", "b", "p8xnyd"}))}))) == "q7xnyd");
}

TEST_CASE("sv2 JD names no share chain for a job without a valid tag", "[sv2 jd]") {
    REQUIRE_FALSE(chain_of(p2pool({})));
    REQUIRE_FALSE(chain_of(p2pool(push(bytes("/CyberAshven Knuth/")))));
    REQUIRE_FALSE(chain_of(p2pool(push(bytes(share_chain_tag_marker)))));
    REQUIRE_FALSE(chain_of(p2pool(push(bytes("P2Poolv2 pool node q7xnyd")))));
    REQUIRE_FALSE(chain_of(p2pool(push(concat({bytes("p2poolv2"), {share_chain_tag_separator},
        bytes("a"), {share_chain_tag_separator}, bytes("b"), {share_chain_tag_separator},
        bytes("q7xnyd")})))));
    // Fewer than the operator, node and chain lines.
    REQUIRE_FALSE(chain_of(p2pool(push(tag({"pool", "node"})))));
    REQUIRE_FALSE(chain_of(p2pool(push(tag({"pool", "node", ""})))));
    REQUIRE_FALSE(chain_of(p2pool(push(tag({"pool", "node", "q7x@yd"})))));
    REQUIRE_FALSE(chain_of(p2pool(push(tag({"pool", "node", "q7xnydq"})))));
    // A chain line is six CashAddr characters, in lower case: no other name.
    REQUIRE_FALSE(chain_of(p2pool(push(tag({"pool", "node", "q7xny"})))));
    REQUIRE_FALSE(chain_of(p2pool(push(tag({"pool", "node", "Q7XNYD"})))));
    REQUIRE_FALSE(chain_of(p2pool(push(tag({"pool", "node", "q7xnyb"})))));
    REQUIRE_FALSE(chain_of(p2pool(push(tag({"pool", "node", "q7x-yd"})))));
}

TEST_CASE("sv2 JD reads no share chain from a malformed pool coinbase", "[sv2 jd]") {
    auto const pool_tag = push(tag({"pool", "node", "q7xnyd"}));
    auto const parts = p2pool(pool_tag);
    REQUIRE(chain_of(parts) == "q7xnyd");

    // Shorter than the scriptSig length.
    data_chunk const short_prefix(parts.prefix.begin(), parts.prefix.begin() + 41);
    REQUIRE_FALSE(share_chain_line(short_prefix, parts.suffix, 12));
    REQUIRE_FALSE(share_chain_line({}, parts.suffix, 0));
    // Not one input.
    auto two_inputs = parts;
    two_inputs.prefix[4] = 2;
    REQUIRE_FALSE(chain_of(two_inputs));
    // A scriptSig past the consensus limit.
    auto too_long = parts;
    too_long.prefix[41] = static_cast<uint8_t>(node::mining::coinbase_script_limit + 1);
    REQUIRE_FALSE(chain_of(too_long));
    // An extranonce that does not fit the scriptSig the prefix announces.
    size_t const script_size = parts.prefix[41];
    REQUIRE_FALSE(chain_of(parts, script_size + 1));
    REQUIRE_FALSE(chain_of(parts, script_size - (parts.prefix.size() - 42) + 1));
    // A suffix shorter than the rest of the scriptSig.
    auto cut = parts;
    cut.suffix.resize(9 + pool_tag.size() - 1);
    REQUIRE_FALSE(chain_of(cut));
    // A push that runs past the scriptSig, or a size the scriptSig cuts off.
    for (auto const& last : {data_chunk{0x20, 'P', '2'}, data_chunk{0x4c}, data_chunk{0x4d, 1},
            data_chunk{0x4e, 1, 0, 0}}) {
        CAPTURE(last.front());
        REQUIRE_FALSE(chain_of(p2pool(last)));
    }
    // Nothing after a push that runs past the scriptSig is read.
    REQUIRE_FALSE(chain_of(p2pool(concat({data_chunk{0x4d, 0xff, 0xff}, pool_tag}))));
}

TEST_CASE("sv2 JD share-chain lines follow the pool's name rules", "[sv2 jd]") {
    auto const room = min_share_chain_operator;
    REQUIRE(share_chain_name("", room));
    REQUIRE(share_chain_name("CyberAshven", room));
    REQUIRE(share_chain_name("Cyber Ashven-1.0_x", room));
    REQUIRE(share_chain_name(std::string(24, '-'), room));
    REQUIRE_FALSE(share_chain_name(std::string(25, '-'), room));
    REQUIRE_FALSE(share_chain_name(std::string(24, '-'), max_share_chain_node));
    for (std::string_view const text : {"a@b", "a:b", "a/b", "a,b", "a\tb", "caf\xc3\xa9",
             "a\xc2\xa0" "b"}) {
        CAPTURE(text);
        REQUIRE_FALSE(share_chain_name(text, room));
    }
    REQUIRE_FALSE(share_chain_name(std::string_view("a\x0f" "b"), room));
    // A word of 20 or more base58, hex or CashAddr characters may be an
    // address; one character less, or one character outside them, is a name.
    REQUIRE_FALSE(share_chain_name("1BoatSLRHtKNngkdXEeo", room));
    REQUIRE(share_chain_name("1BoatSLRHtKNngkdXEe", room));
    REQUIRE_FALSE(share_chain_name("pay 1BoatSLRHtKNngkdXEeo", room));
    REQUIRE_FALSE(share_chain_name("DEADBEEF0123456789ab", room));
    REQUIRE_FALSE(share_chain_name("qqs3e0lnydqqs3e0lnyd", room));
    REQUIRE_FALSE(share_chain_name("QQS3E0LNYDQQS3E0LNYD", room));
    REQUIRE(share_chain_name("CyberAshven_Knuth_node", room));
    REQUIRE(share_chain_name("qqs3e0lnydqqs3e0lny", room));
}

TEST_CASE("sv2 JD fits sv2.coinbase_tag to the operator line and never refuses it", "[sv2 jd]") {
    std::string_view const knuth = "Knuth 1.7.0";
    std::string_view const longest_node = "Knuth 0.81.0 node_23chr";
    REQUIRE(longest_node.size() == max_share_chain_node);
    SECTION("the operator line takes what the node line leaves, at least 24 characters") {
        REQUIRE(share_chain_operator_room(knuth) == 36);
        REQUIRE(share_chain_operator_room(unknown_node) == 40);
        REQUIRE(share_chain_operator_room(longest_node) == min_share_chain_operator);
        REQUIRE(share_chain_operator_room("") == 47);
    }
    SECTION("a name that fits is the operator line, without the blanks and slashes at its ends") {
        REQUIRE(share_chain_operator("CyberAshven", knuth) == "CyberAshven");
        REQUIRE(share_chain_operator("  CyberAshven \t\r\n", knuth) == "CyberAshven");
        REQUIRE(share_chain_operator("/CyberAshven Knuth/", knuth) == "CyberAshven Knuth");
        REQUIRE(share_chain_operator(" / Mined by MyPool / ", knuth) == "Mined by MyPool");
        REQUIRE(share_chain_operator(std::string(36, '-'), knuth) == std::string(36, '-'));
    }
    SECTION("a longer name is cut to what the node line leaves, without the blank the cut leaves") {
        REQUIRE(share_chain_operator("The Cyber Ashven Test Pool on Chipnet Number Two", knuth)
            == "The Cyber Ashven Test Pool on Chipne");
        REQUIRE(share_chain_operator(std::string(37, '-'), knuth) == std::string(36, '-'));
        REQUIRE(share_chain_operator("This Pool Name Is Too Long", longest_node)
            == "This Pool Name Is Too Lo");
        REQUIRE(share_chain_operator("Twenty-Three-Characters Pool", longest_node)
            == "Twenty-Three-Characters");
        // A character the rules refuse past the cut goes with the cut.
        REQUIRE(share_chain_operator("Longest-Operator-Name-24 @home", longest_node)
            == "Longest-Operator-Name-24");
    }
    SECTION("an empty name, P2Poolv2, or one the name rules leave out, is the unknown operator") {
        REQUIRE(share_chain_operator("", knuth) == unknown_operator);
        REQUIRE(share_chain_operator("  /  ", knuth) == unknown_operator);
        REQUIRE(share_chain_operator("P2Poolv2", knuth) == unknown_operator);
        REQUIRE(share_chain_operator("/P2Poolv2/", knuth) == unknown_operator);
        REQUIRE(share_chain_operator("MyPool/1.0", knuth) == unknown_operator);
        REQUIRE(share_chain_operator("pool@example.com", knuth) == unknown_operator);
        REQUIRE(share_chain_operator("caf\xc3\xa9", knuth) == unknown_operator);
        // A no-break space is no blank: a character the rules refuse.
        REQUIRE(share_chain_operator("\xc2\xa0MyPool", knuth) == unknown_operator);
        // The cut leaves 24 CashAddr characters: an address pasted without
        // its prefix.
        REQUIRE(share_chain_operator("qpm2qsznhks23z7629mms6s4cwef74vcwvy22gdx6a", longest_node)
            == unknown_operator);
        // A cut inside a two-byte character leaves a byte the rules refuse.
        REQUIRE(share_chain_operator(std::string(23, 'a') + "\xc3\xa9", longest_node)
            == unknown_operator);
    }
    SECTION("the operator line always passes the name rules beside the node line") {
        for (std::string_view const node_line : {knuth, longest_node}) {
            for (std::string_view const text : {"", "CyberAshven", "This Pool Name Is Too Long",
                     "/CyberAshven Knuth/", "pool@example.com",
                     "The Cyber Ashven Test Pool on Chipnet Number Two"}) {
                CAPTURE(node_line, text);
                auto const line = share_chain_operator(text, node_line);
                REQUIRE_FALSE(line.empty());
                REQUIRE(share_chain_name(line, share_chain_operator_room(node_line)));
            }
        }
    }
}

TEST_CASE("sv2 JD fills the node line from the node software and never leaves it empty", "[sv2 jd]") {
    SECTION("the software and its version, as they are when they fit") {
        REQUIRE(share_chain_node("Knuth", "0.81.0") == "Knuth 0.81.0");
        REQUIRE(share_chain_node("Knuth", "0.0.0-dev") == "Knuth 0.0.0-dev");
        REQUIRE(share_chain_node("Knuth", "") == "Knuth");
    }
    SECTION("a longer line keeps the version whole and cuts the name") {
        REQUIRE(share_chain_node("Bitcoin Cash Node", "29.2.1") == "Bitcoin Cash Nod 29.2.1");
    }
    SECTION("a version that leaves the name no room is cut with the line") {
        REQUIRE(share_chain_node("Knuth", "1.7.0-nightly.2026-12-04") == "Knuth 1.7.0-nightly.202");
    }
    SECTION("a line the name rules leave out is the unknown node") {
        REQUIRE(share_chain_node("Knuth", "0.0.0-dev+abc") == unknown_node);
        REQUIRE(share_chain_node("Kn/uth", "1.7.0") == unknown_node);
        REQUIRE(share_chain_node("", "") == unknown_node);
    }
    SECTION("the node line always passes the name rules") {
        using software_version = std::pair<std::string_view, std::string_view>;
        for (auto const& [software, version] : {software_version{"Knuth", "0.81.0"},
                 software_version{"Bitcoin Cash Node", "29.2.1"},
                 software_version{"Knuth", "1.7.0-nightly.2026-12-04"},
                 software_version{"Knuth", "0.0.0-dev+abc"}, software_version{"", ""}}) {
            CAPTURE(software, version);
            auto const line = share_chain_node(software, version);
            REQUIRE_FALSE(line.empty());
            REQUIRE(share_chain_name(line, max_share_chain_node));
        }
    }
}

TEST_CASE("sv2 JD writes the share-chain tag the pool checks", "[sv2 jd]") {
    REQUIRE(share_chain_tag("CyberAshven", "Knuth 0.81.0", "q7xnyd")
        == tag({"CyberAshven", "Knuth 0.81.0", "q7xnyd"}));
    // A line the name rules refuse is written empty, so the pool reads the rest.
    REQUIRE(share_chain_tag("/CyberAshven Knuth/", "Knuth 0.81.0", "q7xnyd")
        == tag({"", "Knuth 0.81.0", "q7xnyd"}));
    REQUIRE(share_chain_tag("CyberAshven", std::string(24, '-'), "q7xnyd")
        == tag({"CyberAshven", "", "q7xnyd"}));
    REQUIRE(share_chain_tag("", "", "q7xnyd") == tag({"", "", "q7xnyd"}));

    // The longest lines fill the pool's 64 bytes, and the tag reads back.
    std::string_view const longest_operator = "Long_Operator_Name_24chr";
    std::string_view const longest_node = "Knuth 0.81.0 node_23chr";
    REQUIRE(longest_operator.size() == min_share_chain_operator);
    REQUIRE(longest_node.size() == max_share_chain_node);
    auto const longest = share_chain_tag(longest_operator, longest_node, "q7xnyd");
    REQUIRE(longest.size() == max_share_chain_tag);
    REQUIRE(longest == tag({longest_operator, longest_node, "q7xnyd"}));
    REQUIRE(chain_of(p2pool(push(longest))) == "q7xnyd");
    REQUIRE(longest.size() <= node::mining::max_coinbase_tag_push_size);

    // A shorter node line leaves the operator line the rest of the 64 bytes;
    // one character more is no operator line beside it.
    std::string const operator_36(36, '-');
    auto const beside_knuth = share_chain_tag(operator_36, "Knuth 1.7.0", "q7xnyd");
    REQUIRE(beside_knuth.size() == max_share_chain_tag);
    REQUIRE(beside_knuth == tag({operator_36, "Knuth 1.7.0", "q7xnyd"}));
    REQUIRE(share_chain_tag(operator_36 + "-", "Knuth 1.7.0", "q7xnyd")
        == tag({"", "Knuth 1.7.0", "q7xnyd"}));
}

TEST_CASE("sv2 JD writes the tag of every shared example", "[sv2 jd]") {
    // tag  case  operator  subversion  node-label  chain-line  tag
    // The node line is the one the example writes: a pool fills it from the
    // subversion of its node and a label, this node from its own build. The
    // operator line beside it, and the tag, are the ones the example gives.
    size_t checked = 0;
    for (auto const& row : tag_examples()) {
        if (row.front() != "tag") continue;
        REQUIRE(row.size() == 7);
        CAPTURE(row[1]);
        auto const expected = unescape(row[6]);
        auto const lines = split(expected, static_cast<char>(share_chain_tag_separator));
        REQUIRE(lines.size() == 4);
        auto const configured = row[2] == "<unset>" ? std::string{} : unescape(row[2]);
        auto const operator_line = share_chain_operator(configured, lines[2]);
        REQUIRE(operator_line == lines[1]);
        REQUIRE(share_chain_tag(operator_line, lines[2], unescape(row[5])) == bytes(expected));
        // This node fills its node line as a pool fills one from the
        // subversion "/Knuth:<version>/".
        std::string_view const subversion = row[3];
        if (row[4] == "<unset>" && subversion.starts_with("/Knuth:") && subversion.ends_with('/')
            && subversion.find('(') == std::string_view::npos) {
            auto const version = subversion.substr(7, subversion.size() - 8);
            REQUIRE(share_chain_node("Knuth", version) == lines[2]);
        }
        ++checked;
    }
    REQUIRE(checked >= 40);
}

TEST_CASE("sv2 JD reads the chain line of every shared job example", "[sv2 jd]") {
    // job  case  prefix-hex  suffix-hex  extranonce-bytes  chain-line
    // The check examples are for a pool that receives declared tags; this
    // node only writes them.
    size_t checked = 0;
    for (auto const& row : tag_examples()) {
        if (row.front() != "job") continue;
        REQUIRE(row.size() == 6);
        CAPTURE(row[1]);
        auto const read = share_chain_line(from_hex(row[2]), from_hex(row[3]),
            std::stoul(row[4]));
        if (row[5] == "<none>") REQUIRE_FALSE(read);
        else REQUIRE(read == row[5]);
        ++checked;
    }
    REQUIRE(checked >= 20);
}

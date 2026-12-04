// Copyright (c) 2016-present Knuth Project developers.
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef KTH_NODE_SV2_JD_COINBASE_TAG_HPP
#define KTH_NODE_SV2_JD_COINBASE_TAG_HPP

#include <kth/node/sv2/feature.hpp>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include <kth/infrastructure/utility/data.hpp>

namespace kth::node::sv2 {

// A pool that runs a share chain (P2Pool v2) names it in the coinbase tag of
// every job it builds: one data push of lines split by 0x0F, as DATUM splits
// its tags,
//
//     P2Poolv2 0x0F <operator> 0x0F <node> 0x0F <chain>
//
// with later lines allowed after the chain line. Explorers attribute a block
// to the share chain by that tag, so a job declared to such a pool carries one
// after the height whose chain line is the pool's; a pool may refuse a
// declared job without it (SetCustomMiningJob, invalid-coinbase-tag). The
// operator and node lines name whoever declares.
inline constexpr std::string_view share_chain_tag_marker = "P2Poolv2";
inline constexpr uint8_t share_chain_tag_separator = 0x0F;

// A pool reads no tag of more than 64 bytes. The chain line of every share
// chain is six CashAddr characters, and the node line is at most 23
// characters. The operator line takes what they leave, so it is the last line
// cut, and never has fewer than 24 characters.
inline constexpr size_t max_share_chain_tag = 64;
inline constexpr size_t share_chain_line_size = 6;
inline constexpr size_t max_share_chain_node = 23;
inline constexpr size_t min_share_chain_operator = max_share_chain_tag
    - share_chain_tag_marker.size() - 3 - max_share_chain_node - share_chain_line_size;
static_assert(min_share_chain_operator == 24);

// Whether `name` may stand on a line of the tag: at most `max_length`
// letters, digits, spaces, '.', '_' or '-', and no word of 20 or more
// characters made only of base58, hex or CashAddr characters, which may be an
// address. The pool applies the same rules, so no address, email or URL goes
// into a block through a tag.
[[nodiscard]] bool share_chain_name(std::string_view name, size_t max_length);

// The operator line when sv2.coinbase_tag gives none a tag line can carry,
// and the node line when the node software gives none.
inline constexpr std::string_view unknown_operator = "Unknown";
inline constexpr std::string_view unknown_node = "Unknown";

// `name` without the blanks (the ASCII space, tab, line feed, vertical tab,
// form feed and carriage return) and slashes at its ends, as the pool drops
// them: "/MyPool/", as pools often write their name in a coinbase, is
// "MyPool".
[[nodiscard]] std::string_view share_chain_trim(std::string_view name);

// The characters the operator line takes beside `node_line`: what the
// marker, the separators, `node_line` and a chain line leave of
// max_share_chain_tag, at least min_share_chain_operator for a node line of
// at most max_share_chain_node.
[[nodiscard]] size_t share_chain_operator_room(std::string_view node_line);

// The operator line of a declared tag beside `node_line`, from
// sv2.coinbase_tag: share_chain_trim, cut to share_chain_operator_room
// characters, and the blanks the cut leaves at its end dropped. A tag that
// then still breaks the name rules is left out. An empty or left-out tag, or
// "P2Poolv2" (the old default of P2Pool), gives unknown_operator, so the line
// always names someone; a tag is never refused.
[[nodiscard]] std::string share_chain_operator(std::string_view coinbase_tag,
    std::string_view node_line);

// The node line of a declared tag: the node software and its version, as
// "Knuth 0.80.0". A line longer than max_share_chain_node keeps the version
// whole and cuts the name, or is cut whole when the version alone leaves the
// name no room. A line that breaks the name rules gives unknown_node, so the
// line is never empty.
[[nodiscard]] std::string share_chain_node(std::string_view software, std::string_view version);

// The chain line of the first share-chain tag in the coinbase scriptSig of a
// pool's job (NewExtendedMiningJob), or nothing when the job carries none.
// The scriptSig is read across both parts of the coinbase: the pool writes its
// tag after the extranonce, in the suffix. `extranonce_size` counts the
// channel's whole extranonce, its prefix and the bytes miners roll.
// A chain line other than share_chain_line_size CashAddr characters is no
// chain line a declared tag could carry.
[[nodiscard]] std::optional<std::string> share_chain_line(data_chunk const& coinbase_tx_prefix,
    data_chunk const& coinbase_tx_suffix, size_t extranonce_size);

// The tag a job declared to a share-chain pool carries: the marker,
// `operator_line`, `node_line` and the pool's `chain_line`, every line
// written, empty or not, so each keeps its position. A node line that breaks
// the name rules, or an operator line that breaks them beside the node line,
// is written empty, so the pool reads the rest of the tag. `chain_line` is
// one share_chain_line returned, so the tag fits max_share_chain_tag.
[[nodiscard]] data_chunk share_chain_tag(std::string_view operator_line,
    std::string_view node_line, std::string_view chain_line);

} // namespace kth::node::sv2

#endif // KTH_NODE_SV2_JD_COINBASE_TAG_HPP

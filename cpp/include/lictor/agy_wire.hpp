// Domain: transcript-observation
#pragma once
// src/agy-wire.ts — minimal protobuf wire reader for agy's SQLite step blobs.
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace lictor {

// bigint (varint) | Uint8Array (length-delimited; bytes copied out)
using AgyWireValue = std::variant<std::uint64_t, std::string>;
using AgyFields = std::map<std::uint32_t, std::vector<AgyWireValue>>;

// Protobuf only defines the wire type for these fields, so callers choose the
// known paths. nullopt for null input, > 2 MiB, or malformed/unsupported wire.
std::optional<AgyFields> read_agy_wire(const std::optional<std::string>& bytes);
// readAgyWire(last bytes value of field)
std::optional<AgyFields> agy_message(const std::optional<AgyFields>& fields, std::uint32_t field);
// Last bytes value of field as strict UTF-8 text that is not blank and has no
// C0 controls other than \t \n \r (and no DEL); else nullopt.
std::optional<std::string> agy_string(const std::optional<AgyFields>& fields, std::uint32_t field);
// Last varint value of field when <= Number.MAX_SAFE_INTEGER.
std::optional<std::int64_t> agy_integer(const std::optional<AgyFields>& fields, std::uint32_t field);

}  // namespace lictor

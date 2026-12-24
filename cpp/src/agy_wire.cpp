// Domain: transcript-observation
// src/agy-wire.ts
#include "lictor/agy_wire.hpp"

#include <stdexcept>

#include "lictor/chat_input.hpp"
#include "lictor/text.hpp"

namespace lictor {

namespace {

constexpr std::size_t kMaxMessageBytes = 2 * 1024 * 1024;
constexpr std::uint64_t kMaxSafeInteger = 9007199254740991ULL;

const AgyWireValue* last_value(const std::optional<AgyFields>& fields, std::uint32_t field) {
    if (!fields) return nullptr;
    const auto it = fields->find(field);
    if (it == fields->end() || it->second.empty()) return nullptr;
    return &it->second.back();
}

const std::string* field_bytes(const std::optional<AgyFields>& fields, std::uint32_t field) {
    const AgyWireValue* v = last_value(fields, field);
    return v ? std::get_if<std::string>(v) : nullptr;
}

}  // namespace

std::optional<AgyFields> read_agy_wire(const std::optional<std::string>& input) {
    if (!input || input->size() > kMaxMessageBytes) return std::nullopt;
    const std::string& bytes = *input;
    AgyFields fields;
    std::size_t offset = 0;
    const auto varint = [&]() -> std::uint64_t {
        std::uint64_t value = 0;
        for (int index = 0; index < 10 && offset < bytes.size(); ++index) {
            const unsigned char byte = static_cast<unsigned char>(bytes[offset++]);
            if (index == 9 && byte > 1) throw std::runtime_error("varint overflow");
            value |= static_cast<std::uint64_t>(byte & 0x7f) << (index * 7);
            if (byte < 0x80) return value;
        }
        throw std::runtime_error("unterminated varint");
    };

    try {
        while (offset < bytes.size()) {
            const std::uint64_t tag = varint();
            const std::uint64_t field = tag >> 3;
            if (field < 1 || field > 0x1fffffff) return std::nullopt;
            const unsigned wire = static_cast<unsigned>(tag & 7);
            if (wire == 1 || wire == 5) {
                offset += wire == 1 ? 8 : 4;
                if (offset > bytes.size()) return std::nullopt;
                continue;
            }
            AgyWireValue value;
            if (wire == 0) value = varint();
            else if (wire == 2) {
                const std::uint64_t length = varint();
                if (length > bytes.size() - offset) return std::nullopt;
                const std::size_t end = offset + static_cast<std::size_t>(length);
                value = bytes.substr(offset, end - offset);
                offset = end;
            } else
                return std::nullopt;
            fields[static_cast<std::uint32_t>(field)].push_back(std::move(value));
        }
        return fields;
    } catch (const std::exception&) {
        // Partial, malformed or unsupported protobuf is ignored, never guessed from strings.
        return std::nullopt;
    }
}

std::optional<AgyFields> agy_message(const std::optional<AgyFields>& fields, std::uint32_t field) {
    const std::string* bytes = field_bytes(fields, field);
    if (!bytes) return std::nullopt;
    return read_agy_wire(*bytes);
}

std::optional<std::string> agy_string(const std::optional<AgyFields>& fields, std::uint32_t field) {
    const std::string* bytes = field_bytes(fields, field);
    if (!bytes) return std::nullopt;
    // TextDecoder("utf-8", { fatal: true, ignoreBOM: true }): reject invalid UTF-8, keep a BOM.
    if (!is_strict_utf8(*bytes)) return std::nullopt;  // bytes at an unknown schema revision
    if (js_trim_utf8(*bytes).empty()) return std::nullopt;
    for (const char c : *bytes) {
        const unsigned char u = static_cast<unsigned char>(c);
        if ((u <= 0x08) || u == 0x0b || u == 0x0c || (u >= 0x0e && u <= 0x1f) || u == 0x7f) return std::nullopt;
    }
    return *bytes;
}

std::optional<std::int64_t> agy_integer(const std::optional<AgyFields>& fields, std::uint32_t field) {
    const AgyWireValue* v = last_value(fields, field);
    if (!v) return std::nullopt;
    const std::uint64_t* n = std::get_if<std::uint64_t>(v);
    if (!n || *n > kMaxSafeInteger) return std::nullopt;
    return static_cast<std::int64_t>(*n);
}

}  // namespace lictor

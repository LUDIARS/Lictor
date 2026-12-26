// Domain: registry-link
#include "lictor/link/settings.hpp"

#include <algorithm>
#include <initializer_list>
#include <optional>
#include <string_view>
#include <utility>

#include "lictor/jsutil.hpp"
#include "lictor/link/os_access.hpp"
#include "lictor/link/pipe.hpp"

namespace lictor::link {

namespace {

constexpr std::size_t kMaxKeys = 2;
constexpr std::size_t kFingerprintChars = 64;

// One JSON object of the settings, whose keys are all known.
class Section {
public:
    Section(const Json& value, std::string name, std::initializer_list<std::string_view> known) : value_(value), name_(std::move(name)) {
        if (!value.is_object()) throw LinkError(name_ + " is not an object");
        for (const auto& [key, unused] : value.members())
            if (std::ranges::find(known, key) == known.end()) throw LinkError(name_ + " has an unknown key");
    }
    std::string text(const char* key) const {
        const auto found = js::str_field(value_, key);
        if (!found || str::trim(*found).empty()) throw LinkError(name_ + "." + key + " is not set");
        return str::trim(*found);
    }
    std::string url(const char* key) const {
        const std::string out = text(key);
        if (!out.starts_with("wss://")) throw LinkError(name_ + "." + key + " is not a wss:// address");
        return out;
    }
    std::vector<std::string> fingerprints(const char* key) const {
        std::vector<std::string> out;
        const Json* list = js::arr_field(value_, key);
        const auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
        if (list)
            for (const auto& item : list->items()) out.push_back(item.is_string() ? item.as_string() : "");
        if (out.empty() || out.size() > kMaxKeys || !std::ranges::all_of(out, [&](const std::string& one) { return one.size() == kFingerprintChars && std::ranges::all_of(one, hex); }))
            throw LinkError(name_ + "." + key + " is not one or two SHA-256 in lowercase hex");
        return out;
    }
    Section section(const char* key, std::initializer_list<std::string_view> known) const {
        const Json* found = js::obj_field(value_, key);
        if (!found) throw LinkError(name_ + "." + key + " is not set");
        return {*found, name_ + "." + key, known};
    }
    bool has(const char* key) const { return value_.find(key) != nullptr; }

private:
    const Json& value_;
    std::string name_;
};

}  // namespace

LinkSettings load_link_settings(const std::string& path) {
    const auto json = js::parse(read_guarded(path, Guard::settings, "the settings file"));
    if (!json) throw LinkError("the settings file is not JSON");
    const Section all(*json, "settings", {"client", "pipe", "registry", "authority", "clientId", "clientSecretFile", "keyFile"});
    LinkSettings out;
    out.pipe = all.has("pipe") ? all.text("pipe") : default_pipe_name();
    const auto client = account_of(all.text("client"));
    if (!client) throw LinkError("settings.client names no account of this PC");
    // Programs of one account can read each other's files: the key would be open to all that Lictor runs.
    if (*client == own_account()) throw LinkError("the link must run as another account than settings.client");
    out.client = *client;

    const Section registry = all.section("registry", {"service", "url"});
    out.registry.service = registry.text("service");
    out.registry.url = registry.url("url");
    const Section authority = all.section("authority", {"service", "url", "keys"});
    out.registry.authority = {.service = authority.has("service") ? authority.text("service") : "cernere", .url = authority.url("url"), .keys = authority.fingerprints("keys")};
    out.registry.client_id = all.text("clientId");
    out.registry.client_secret = str::trim(read_guarded(all.text("clientSecretFile"), Guard::secret, "settings.clientSecretFile"));
    out.registry.private_key_pem = read_guarded(all.text("keyFile"), Guard::secret, "settings.keyFile");
    return out;
}

}  // namespace lictor::link

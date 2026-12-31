// Domain: session-coordination
#include "lictor/delivery_guard.hpp"

#include <filesystem>
#include <memory>
#include <portus/crypto.hpp>
#include <sqlite3.h>

namespace lictor {
namespace {
using Db = std::unique_ptr<sqlite3, decltype(&sqlite3_close)>;
using Statement = std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)>;

Db open_ledger(const std::string &path, int flags) {
    sqlite3 *db = nullptr;
    if (path.find('\0') != std::string::npos || !std::filesystem::path(path).is_absolute())
        return Db(nullptr, sqlite3_close);
    auto rc = sqlite3_open_v2(path.c_str(), &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOFOLLOW | flags, nullptr);
    Db handle(db, sqlite3_close);
    if (rc != SQLITE_OK || sqlite3_exec(db, "PRAGMA trusted_schema=OFF; PRAGMA synchronous=FULL;", nullptr, nullptr, nullptr) != SQLITE_OK)
        return Db(nullptr, sqlite3_close);
    sqlite3_busy_timeout(db, 1000);
    return handle;
}

bool valid(const std::string &value) {
    if (value.empty() || value.size() > 256)
        return false;
    for (const char c : value)
        if (static_cast<unsigned char>(c) <= 32 || c == 127)
            return false;
    return true;
}

// Database constraints serialize contenders across processes. Only digests are stored.
DeliveryDecision claim(sqlite3 *db, const char *insert, const char *select, const std::string &key, const std::string &value) {
    for (auto sql : {insert, select}) {
        sqlite3_stmt *raw = nullptr;
        const int rc = sqlite3_prepare_v2(db, sql, -1, &raw, nullptr);
        Statement stmt(raw, sqlite3_finalize);
        if (rc != SQLITE_OK || sqlite3_bind_blob(raw, 1, key.data(), static_cast<int>(key.size()), SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_bind_blob(raw, 2, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT) != SQLITE_OK)
            return DeliveryDecision::unavailable;
        if (sql == insert) {
            if (sqlite3_step(raw) != SQLITE_DONE)
                return DeliveryDecision::unavailable;
            if (sqlite3_changes(db) == 1)
                return DeliveryDecision::reserved;
        } else if (sqlite3_step(raw) == SQLITE_ROW) {
            return sqlite3_column_int(raw, 0) == 1 ? DeliveryDecision::duplicate : DeliveryDecision::conflict;
        }
    }
    return DeliveryDecision::unavailable;
}
} // namespace

bool initialize_delivery_ledger(const std::string &path) {
    auto db = open_ledger(path, SQLITE_OPEN_CREATE);
    return db && sqlite3_exec(db.get(),
                              "BEGIN IMMEDIATE; CREATE TABLE pins(session BLOB PRIMARY KEY,ident BLOB NOT NULL);"
                              "CREATE TABLE receipts(delivery BLOB PRIMARY KEY,content BLOB NOT NULL); COMMIT;",
                              nullptr, nullptr, nullptr) == SQLITE_OK;
}

DeliveryDecision DeliveryGuard::reserve(const std::string &session, const std::string &provider, const Json &event) const noexcept {
    try {
        if (!event.is_object() || !lookup || !valid(session) || !valid(provider))
            return DeliveryDecision::denied;
        const auto *id = event.find("delivery_id");
        if (!id || !id->is_string() || !valid(id->as_string()))
            return DeliveryDecision::denied;
        const auto permit = lookup(id->as_string());
        if (!permit || !permit->authorized || !permit->direct_unavailable)
            return DeliveryDecision::denied;
        const auto &p = *permit;
        if (p.session != session || p.provider != provider || p.delivery != id->as_string() || !valid(p.owner) || !valid(p.project) ||
            !valid(p.conversation) || p.text.empty() || p.text.find('\0') != std::string::npos)
            return DeliveryDecision::denied;
        const auto matches = [&](const char *key, const std::string &expected) {
            const auto *field = event.find(key);
            return field && field->is_string() && field->as_string() == expected;
        };
        if (!matches("type", "session.inject") || !matches("target_session_id", session) || !matches("owner_id", p.owner) ||
            !matches("provider", provider) || !matches("project_id", p.project) || !matches("conversation_id", p.conversation) ||
            !matches("text", p.text) || (event.find("source") ? !matches("source", p.source) : !p.source.empty()))
            return DeliveryDecision::denied;
        auto db = open_ledger(ledger, 0);
        if (!db || sqlite3_exec(db.get(), "BEGIN IMMEDIATE", nullptr, nullptr, nullptr) != SQLITE_OK)
            return DeliveryDecision::unavailable;
        // Closing a connection with an uncommitted transaction rolls it back.
        const auto identity = js::stringify(Json::array({session, p.owner, provider, p.project, p.conversation}));
        const auto pin = claim(db.get(), "INSERT INTO pins VALUES(?,?) ON CONFLICT(session) DO NOTHING",
                               "SELECT ident=?2 FROM pins WHERE session=?1", portus::sha256(session), portus::sha256(identity));
        if (pin != DeliveryDecision::reserved && pin != DeliveryDecision::duplicate)
            return pin;
        const auto outcome = claim(db.get(), "INSERT INTO receipts VALUES(?,?) ON CONFLICT(delivery) DO NOTHING",
                                   "SELECT content=?2 FROM receipts WHERE delivery=?1", portus::sha256(p.delivery),
                                   portus::sha256(js::stringify(Json::array({identity, p.text, p.source}))));
        if (outcome != DeliveryDecision::reserved)
            return outcome;
        if (sqlite3_exec(db.get(), "COMMIT", nullptr, nullptr, nullptr) != SQLITE_OK)
            return DeliveryDecision::unavailable;
        return DeliveryDecision::reserved;
    } catch (...) {
        return DeliveryDecision::unavailable;
    }
}
} // namespace lictor

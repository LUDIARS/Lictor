// Domain: transcript-observation
// src/agy-database.ts
#include "lictor/agy_database.hpp"

#include <sqlite3.h>

#include <stdexcept>

namespace lictor {

namespace {

std::optional<std::string> column_blob(sqlite3_stmt* stmt, int col) {
    if (sqlite3_column_type(stmt, col) == SQLITE_NULL) return std::nullopt;
    const void* data = sqlite3_column_blob(stmt, col);
    const int size = sqlite3_column_bytes(stmt, col);
    if (!data || size <= 0) return std::string();
    return std::string(static_cast<const char*>(data), static_cast<std::size_t>(size));
}

}  // namespace

std::vector<AgyRow> read_agy_rows(const std::string& path, std::int64_t cursor, std::int64_t limit) {
    sqlite3* database = nullptr;
    const int rc = sqlite3_open_v2(path.c_str(), &database, SQLITE_OPEN_READONLY, nullptr);
    if (rc != SQLITE_OK) {
        const std::string message = database ? sqlite3_errmsg(database) : sqlite3_errstr(rc);
        sqlite3_close_v2(database);
        throw std::runtime_error(message);
    }
    sqlite3_stmt* stmt = nullptr;
    const auto fail = [&]() {
        const std::string message = sqlite3_errmsg(database);
        sqlite3_finalize(stmt);
        sqlite3_close_v2(database);
        throw std::runtime_error(message);
    };
    // Opening the regular path in read-only mode still reads the writer's WAL.
    // The single statement gives a consistent view of mutable statuses and rows.
    static const char* const kSql =
        "SELECT idx, step_type, status, step_format,"
        " CASE WHEN step_type IN (14, 132) AND length(metadata) <= 2097152 THEN metadata END AS metadata,"
        " CASE WHEN step_type IN (14, 15) AND length(step_payload) <= 2097152 THEN step_payload END AS step_payload"
        " FROM steps WHERE idx > ? AND step_type IN (14, 15, 132) ORDER BY idx LIMIT ?";
    if (sqlite3_prepare_v2(database, kSql, -1, &stmt, nullptr) != SQLITE_OK) fail();
    if (sqlite3_bind_int64(stmt, 1, cursor) != SQLITE_OK || sqlite3_bind_int64(stmt, 2, limit) != SQLITE_OK) fail();
    std::vector<AgyRow> rows;
    for (;;) {
        const int step = sqlite3_step(stmt);
        if (step == SQLITE_DONE) break;
        if (step != SQLITE_ROW) fail();
        AgyRow row;
        row.idx = sqlite3_column_int64(stmt, 0);
        row.step_type = static_cast<int>(sqlite3_column_int64(stmt, 1));
        row.status = sqlite3_column_int64(stmt, 2);
        row.step_format = sqlite3_column_int64(stmt, 3);
        row.metadata = column_blob(stmt, 4);
        row.step_payload = column_blob(stmt, 5);
        rows.push_back(std::move(row));
    }
    sqlite3_finalize(stmt);
    sqlite3_close_v2(database);
    return rows;
}

}  // namespace lictor

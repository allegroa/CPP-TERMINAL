#include "storage/sqlite_smoke.hpp"

#include <sqlite3.h>

#include <cctype>
#include <filesystem>

namespace cpp_terminal::storage {

namespace {

std::string to_lower_ascii(std::string value) {
    for (char& ch : value) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return value;
}

}  // namespace

SqliteCheckResult verify_sqlite_wal(const std::filesystem::path& db_path) {
    SqliteCheckResult res;
    res.sqlite_version = sqlite3_libversion();

    if (db_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(db_path.parent_path(), ec);
        if (ec) {
            res.error = "Impossibile creare directory DB: " + ec.message();
            return res;
        }
    }

    sqlite3* raw_db = nullptr;
    const int open_rc = sqlite3_open_v2(
        db_path.string().c_str(),
        &raw_db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        nullptr);

    if (open_rc != SQLITE_OK || raw_db == nullptr) {
        res.error = raw_db != nullptr ? sqlite3_errmsg(raw_db) : "sqlite3_open_v2 fallita";
        if (raw_db != nullptr) {
            sqlite3_close(raw_db);
        }
        return res;
    }

    auto close_db = [&]() { sqlite3_close(raw_db); };

    char* err_msg = nullptr;
    const int pragma_rc = sqlite3_exec(
        raw_db,
        "PRAGMA foreign_keys=ON; PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;",
        nullptr,
        nullptr,
        &err_msg);

    if (pragma_rc != SQLITE_OK) {
        res.error = err_msg != nullptr ? err_msg : "Errore esecuzione PRAGMA WAL";
        sqlite3_free(err_msg);
        close_db();
        return res;
    }

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(raw_db, "PRAGMA journal_mode;", -1, &stmt, nullptr) == SQLITE_OK) {
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const unsigned char* text = sqlite3_column_text(stmt, 0);
            if (text != nullptr) {
                res.journal_mode = to_lower_ascii(reinterpret_cast<const char*>(text));
            }
        }
        sqlite3_finalize(stmt);
    }

    close_db();
    res.ok = (res.journal_mode == "wal");
    if (!res.ok && res.error.empty()) {
        res.error = "Modalita' journal rilevata non WAL: " + res.journal_mode;
    }
    return res;
}

}  // namespace cpp_terminal::storage

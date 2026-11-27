#pragma once

#include <sqlite3.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace cpp_terminal::storage {

// Wrapper RAII non copiabile per statement SQLite3 preparati
class SqliteStmt final {
public:
    SqliteStmt() noexcept = default;
    SqliteStmt(sqlite3* db, sqlite3_stmt* stmt) noexcept : db_(db), stmt_(stmt) {}
    ~SqliteStmt();

    SqliteStmt(const SqliteStmt&) = delete;
    SqliteStmt& operator=(const SqliteStmt&) = delete;

    SqliteStmt(SqliteStmt&& other) noexcept;
    SqliteStmt& operator=(SqliteStmt&& other) noexcept;

    void reset();
    void bind_int(int index, int value);
    void bind_int64(int index, std::int64_t value);
    void bind_double(int index, double value);
    void bind_text(int index, std::string_view value);
    void bind_null(int index);

    // Esegue uno step: true su SQLITE_ROW, false su SQLITE_DONE, lancia eccezione su errore
    [[nodiscard]] bool step_row();

    [[nodiscard]] bool is_null(int col) const noexcept;
    [[nodiscard]] int col_int(int col) const noexcept;
    [[nodiscard]] std::int64_t col_int64(int col) const noexcept;
    [[nodiscard]] double col_double(int col) const noexcept;
    [[nodiscard]] std::string col_text(int col) const;

private:
    void finalize() noexcept;

    sqlite3* db_ = nullptr;
    sqlite3_stmt* stmt_ = nullptr;
};

// Wrapper RAII per connessione SQLite3 configurata in WAL con foreign_keys e backup online
class SqliteDb final {
public:
    SqliteDb() noexcept = default;
    ~SqliteDb();

    SqliteDb(const SqliteDb&) = delete;
    SqliteDb& operator=(const SqliteDb&) = delete;

    SqliteDb(SqliteDb&& other) noexcept;
    SqliteDb& operator=(SqliteDb&& other) noexcept;

    void open(const std::filesystem::path& db_path, bool synchronous_full);
    void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept { return db_ != nullptr; }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

    void exec(const std::string& sql) const;
    [[nodiscard]] SqliteStmt prepare(std::string_view sql) const;

    [[nodiscard]] int user_version() const;
    void set_user_version(int version) const;

    [[nodiscard]] std::string journal_mode() const;
    [[nodiscard]] std::string synchronous_mode() const;
    [[nodiscard]] bool foreign_keys_enabled() const;

    // Backup consistente a caldo tramite SQLite Online Backup API
    void backup_to(const std::filesystem::path& dest_path) const;

private:
    std::string query_single_text_pragma(const char* pragma_sql) const;

    sqlite3* db_ = nullptr;
    std::filesystem::path path_;
};

}  // namespace cpp_terminal::storage

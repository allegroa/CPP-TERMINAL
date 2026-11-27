#pragma once

#include <filesystem>
#include <string>

namespace cpp_terminal::storage {

struct SqliteCheckResult {
    bool ok = false;
    std::string journal_mode;
    std::string sqlite_version;
    std::string error;
};

// Verifica apertura SQLite3 con WAL, foreign_keys e synchronous=FULL
[[nodiscard]] SqliteCheckResult verify_sqlite_wal(const std::filesystem::path& db_path);

}  // namespace cpp_terminal::storage

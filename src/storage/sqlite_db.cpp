#include "storage/sqlite_db.hpp"

#include <cctype>
#include <stdexcept>
#include <utility>

namespace cpp_terminal::storage {

namespace {

std::string to_lower_ascii(std::string value) {
    for (char& ch : value) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return value;
}

std::string format_sqlite_err(sqlite3* db, const char* context) {
    const char* msg = (db != nullptr) ? sqlite3_errmsg(db) : "connessione SQLite nulla";
    return std::string(context) + ": " + (msg != nullptr ? msg : "errore sconosciuto");
}

}  // namespace

SqliteStmt::~SqliteStmt() {
    finalize();
}

SqliteStmt::SqliteStmt(SqliteStmt&& other) noexcept
    : db_(other.db_), stmt_(other.stmt_) {
    other.db_ = nullptr;
    other.stmt_ = nullptr;
}

SqliteStmt& SqliteStmt::operator=(SqliteStmt&& other) noexcept {
    if (this != &other) {
        finalize();
        db_ = other.db_;
        stmt_ = other.stmt_;
        other.db_ = nullptr;
        other.stmt_ = nullptr;
    }
    return *this;
}

void SqliteStmt::finalize() noexcept {
    if (stmt_ != nullptr) {
        sqlite3_finalize(stmt_);
        stmt_ = nullptr;
    }
    db_ = nullptr;
}

void SqliteStmt::reset() {
    if (stmt_ != nullptr) {
        sqlite3_reset(stmt_);
        sqlite3_clear_bindings(stmt_);
    }
}

void SqliteStmt::bind_int(int index, int value) {
    if (sqlite3_bind_int(stmt_, index, value) != SQLITE_OK) {
        throw std::runtime_error(format_sqlite_err(db_, "sqlite3_bind_int fallita"));
    }
}

void SqliteStmt::bind_int64(int index, std::int64_t value) {
    if (sqlite3_bind_int64(stmt_, index, static_cast<sqlite3_int64>(value)) != SQLITE_OK) {
        throw std::runtime_error(format_sqlite_err(db_, "sqlite3_bind_int64 fallita"));
    }
}

void SqliteStmt::bind_double(int index, double value) {
    if (sqlite3_bind_double(stmt_, index, value) != SQLITE_OK) {
        throw std::runtime_error(format_sqlite_err(db_, "sqlite3_bind_double fallita"));
    }
}

void SqliteStmt::bind_text(int index, std::string_view value) {
    const int rc = sqlite3_bind_text(
        stmt_,
        index,
        value.empty() ? "" : value.data(),
        static_cast<int>(value.size()),
        SQLITE_TRANSIENT);
    if (rc != SQLITE_OK) {
        throw std::runtime_error(format_sqlite_err(db_, "sqlite3_bind_text fallita"));
    }
}

void SqliteStmt::bind_null(int index) {
    if (sqlite3_bind_null(stmt_, index) != SQLITE_OK) {
        throw std::runtime_error(format_sqlite_err(db_, "sqlite3_bind_null fallita"));
    }
}

bool SqliteStmt::step_row() {
    const int rc = sqlite3_step(stmt_);
    if (rc == SQLITE_ROW) {
        return true;
    }
    if (rc == SQLITE_DONE) {
        return false;
    }
    throw std::runtime_error(format_sqlite_err(db_, "sqlite3_step fallita"));
}

bool SqliteStmt::is_null(int col) const noexcept {
    return sqlite3_column_type(stmt_, col) == SQLITE_NULL;
}

int SqliteStmt::col_int(int col) const noexcept {
    return sqlite3_column_int(stmt_, col);
}

std::int64_t SqliteStmt::col_int64(int col) const noexcept {
    return static_cast<std::int64_t>(sqlite3_column_int64(stmt_, col));
}

double SqliteStmt::col_double(int col) const noexcept {
    return sqlite3_column_double(stmt_, col);
}

std::string SqliteStmt::col_text(int col) const {
    const unsigned char* txt = sqlite3_column_text(stmt_, col);
    if (txt == nullptr) {
        return {};
    }
    const int bytes = sqlite3_column_bytes(stmt_, col);
    return std::string(reinterpret_cast<const char*>(txt), static_cast<std::size_t>(bytes));
}

SqliteDb::~SqliteDb() {
    close();
}

SqliteDb::SqliteDb(SqliteDb&& other) noexcept
    : db_(other.db_), path_(std::move(other.path_)) {
    other.db_ = nullptr;
}

SqliteDb& SqliteDb::operator=(SqliteDb&& other) noexcept {
    if (this != &other) {
        close();
        db_ = other.db_;
        path_ = std::move(other.path_);
        other.db_ = nullptr;
    }
    return *this;
}

void SqliteDb::open(const std::filesystem::path& db_path, bool synchronous_full) {
    close();

    if (db_path.has_parent_path()) {
        std::filesystem::create_directories(db_path.parent_path());
    }

    sqlite3* raw = nullptr;
    const int rc = sqlite3_open_v2(
        db_path.string().c_str(),
        &raw,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX,
        nullptr);

    if (rc != SQLITE_OK || raw == nullptr) {
        const std::string err = raw != nullptr ? sqlite3_errmsg(raw) : "sqlite3_open_v2 fallita";
        if (raw != nullptr) {
            sqlite3_close(raw);
        }
        throw std::runtime_error("Impossibile aprire DB '" + db_path.string() + "': " + err);
    }

    db_ = raw;
    path_ = db_path;

    try {
        exec(synchronous_full
                 ? "PRAGMA foreign_keys=ON; PRAGMA busy_timeout=5000; PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;"
                 : "PRAGMA foreign_keys=ON; PRAGMA busy_timeout=5000; PRAGMA journal_mode=WAL; PRAGMA synchronous=NORMAL;");
    } catch (...) {
        close();
        throw;
    }
}

void SqliteDb::close() noexcept {
    if (db_ != nullptr) {
        sqlite3_close_v2(db_);
        db_ = nullptr;
    }
    path_.clear();
}

void SqliteDb::exec(const std::string& sql) const {
    if (db_ == nullptr) {
        throw std::runtime_error("SqliteDb non aperto");
    }
    char* err_msg = nullptr;
    const int rc = sqlite3_exec(db_, sql.c_str(), nullptr, nullptr, &err_msg);
    if (rc != SQLITE_OK) {
        std::string msg = err_msg != nullptr ? err_msg : sqlite3_errmsg(db_);
        sqlite3_free(err_msg);
        throw std::runtime_error("Errore SQLite exec: " + msg);
    }
}

SqliteStmt SqliteDb::prepare(std::string_view sql) const {
    if (db_ == nullptr) {
        throw std::runtime_error("SqliteDb non aperto");
    }
    sqlite3_stmt* stmt = nullptr;
    const int rc = sqlite3_prepare_v2(
        db_,
        sql.data(),
        static_cast<int>(sql.size()),
        &stmt,
        nullptr);
    if (rc != SQLITE_OK || stmt == nullptr) {
        throw std::runtime_error(format_sqlite_err(db_, "sqlite3_prepare_v2 fallita"));
    }
    return SqliteStmt(db_, stmt);
}

int SqliteDb::user_version() const {
    auto st = prepare("PRAGMA user_version;");
    if (st.step_row()) {
        return st.col_int(0);
    }
    return 0;
}

void SqliteDb::set_user_version(int version) const {
    exec("PRAGMA user_version=" + std::to_string(version) + ";");
}

std::string SqliteDb::query_single_text_pragma(const char* pragma_sql) const {
    auto st = prepare(pragma_sql);
    if (st.step_row()) {
        return to_lower_ascii(st.col_text(0));
    }
    return {};
}

std::string SqliteDb::journal_mode() const {
    return query_single_text_pragma("PRAGMA journal_mode;");
}

std::string SqliteDb::synchronous_mode() const {
    return query_single_text_pragma("PRAGMA synchronous;");
}

bool SqliteDb::foreign_keys_enabled() const {
    auto st = prepare("PRAGMA foreign_keys;");
    if (st.step_row()) {
        return st.col_int(0) != 0;
    }
    return false;
}

void SqliteDb::backup_to(const std::filesystem::path& dest_path) const {
    if (db_ == nullptr) {
        throw std::runtime_error("SqliteDb non aperto per backup");
    }
    if (dest_path.has_parent_path()) {
        std::filesystem::create_directories(dest_path.parent_path());
    }

    sqlite3* dest_db = nullptr;
    const int rc = sqlite3_open_v2(
        dest_path.string().c_str(),
        &dest_db,
        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE,
        nullptr);
    if (rc != SQLITE_OK || dest_db == nullptr) {
        const std::string err = dest_db != nullptr ? sqlite3_errmsg(dest_db) : "sqlite3_open_v2 dest fallita";
        if (dest_db != nullptr) {
            sqlite3_close(dest_db);
        }
        throw std::runtime_error("Backup SQLite fallito in apertura destinazione: " + err);
    }

    sqlite3_backup* backup = sqlite3_backup_init(dest_db, "main", db_, "main");
    if (backup == nullptr) {
        const std::string err = sqlite3_errmsg(dest_db);
        sqlite3_close(dest_db);
        throw std::runtime_error("sqlite3_backup_init fallita: " + err);
    }

    const int step_rc = sqlite3_backup_step(backup, -1);
    const int finish_rc = sqlite3_backup_finish(backup);
    const std::string err = (step_rc != SQLITE_DONE || finish_rc != SQLITE_OK)
                                ? std::string(sqlite3_errmsg(dest_db))
                                : std::string{};
    sqlite3_close(dest_db);

    if (step_rc != SQLITE_DONE || finish_rc != SQLITE_OK) {
        throw std::runtime_error("Backup SQLite fallito: " + err);
    }
}

}  // namespace cpp_terminal::storage

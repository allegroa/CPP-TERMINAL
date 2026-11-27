#pragma once

#include <filesystem>
#include <string>

namespace cpp_terminal::core {

// Installa il gestore eccezioni non catturate per scrivere minidump (.dmp) su crash nativo
void install_crash_dump_handler(const std::filesystem::path& dump_dir, std::string app_tag);

// Scrive immediatamente un minidump diagnostico sul percorso indicato (utile per diagnostica e test M6)
[[nodiscard]] bool write_minidump_now(const std::filesystem::path& dump_file, std::string& err_out);

}  // namespace cpp_terminal::core

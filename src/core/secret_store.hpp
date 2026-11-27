#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace cpp_terminal::core {

// Gestione cifrata dei segreti locali mediante Windows DPAPI (utente corrente)
class SecretStore {
public:
    // Cifra e salva un segreto su disco tramite DPAPI
    static void save_secret(const std::filesystem::path& file_path, std::string_view plaintext);

    // Legge e decifra un segreto da disco (std::nullopt se il file non esiste)
    [[nodiscard]] static std::optional<std::string> load_secret(const std::filesystem::path& file_path);

    // Carica un segreto esistente oppure ne genera uno nuovo crittograficamente casuale (32 char hex)
    [[nodiscard]] static std::string load_or_create_secret(const std::filesystem::path& file_path);
};

}  // namespace cpp_terminal::core

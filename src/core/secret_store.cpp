#include "core/secret_store.hpp"

#include "protocol/hmac_auth.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincrypt.h>

#include <fstream>
#include <stdexcept>
#include <vector>

namespace cpp_terminal::core {

namespace {

struct LocalMemGuard {
    HLOCAL ptr = nullptr;
    ~LocalMemGuard() {
        if (ptr != nullptr) {
            LocalFree(ptr);
        }
    }
};

}  // namespace

void SecretStore::save_secret(const std::filesystem::path& file_path, std::string_view plaintext) {
    if (plaintext.empty()) {
        throw std::invalid_argument("Impossibile salvare un segreto vuoto in SecretStore");
    }

    if (file_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(file_path.parent_path(), ec);
        if (ec) {
            throw std::runtime_error("Impossibile creare directory segreti: " + ec.message());
        }
    }

    DATA_BLOB input{};
    input.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plaintext.data()));
    input.cbData = static_cast<DWORD>(plaintext.size());

    DATA_BLOB output{};
    if (!CryptProtectData(&input, L"CPP-TERMINAL HMAC", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        throw std::runtime_error("CryptProtectData DPAPI fallita");
    }
    LocalMemGuard guard{output.pbData};

    std::ofstream ofs(file_path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        throw std::runtime_error("Impossibile scrivere file segreto DPAPI: " + file_path.string());
    }
    ofs.write(reinterpret_cast<const char*>(output.pbData), static_cast<std::streamsize>(output.cbData));
    if (!ofs.good()) {
        throw std::runtime_error("Errore scrittura file segreto DPAPI: " + file_path.string());
    }
}

std::optional<std::string> SecretStore::load_secret(const std::filesystem::path& file_path) {
    if (!std::filesystem::exists(file_path)) {
        return std::nullopt;
    }

    std::ifstream ifs(file_path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        throw std::runtime_error("Impossibile leggere file segreto DPAPI: " + file_path.string());
    }
    const auto sz = ifs.tellg();
    if (sz <= 0) {
        throw std::runtime_error("File segreto DPAPI vuoto o corrotto: " + file_path.string());
    }

    std::vector<std::uint8_t> cipher(static_cast<std::size_t>(sz));
    ifs.seekg(0, std::ios::beg);
    ifs.read(reinterpret_cast<char*>(cipher.data()), sz);
    if (!ifs.good()) {
        throw std::runtime_error("Errore lettura byte segreto DPAPI: " + file_path.string());
    }

    DATA_BLOB input{};
    input.pbData = cipher.data();
    input.cbData = static_cast<DWORD>(cipher.size());

    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        throw std::runtime_error("CryptUnprotectData DPAPI fallita (chiave utente non valida?)");
    }
    LocalMemGuard guard{output.pbData};

    std::string plaintext(reinterpret_cast<const char*>(output.pbData), output.cbData);
    return plaintext;
}

std::string SecretStore::load_or_create_secret(const std::filesystem::path& file_path) {
    if (auto existing = load_secret(file_path); existing.has_value()) {
        return *existing;
    }
    auto generated = protocol::generate_nonce_hex(16u);
    save_secret(file_path, generated);
    return generated;
}

}  // namespace cpp_terminal::core

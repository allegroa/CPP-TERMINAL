#pragma once

#include "core/clock.hpp"
#include "core/types.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace cpp_terminal::ops {

// Interfaccia astratta gestione processi per test mockabili e Win32 in produzione
class IProcessRunner {
public:
    virtual ~IProcessRunner() = default;
    [[nodiscard]] virtual bool launch(
        const std::filesystem::path& exe,
        const std::string& args,
        std::uint64_t& pid_out,
        std::string& err_out) = 0;
    [[nodiscard]] virtual bool is_alive(std::uint64_t pid) const = 0;
    virtual void terminate(std::uint64_t pid) = 0;
};

// Runner nativo Windows basato su CreateProcessW / GetExitCodeProcess / TerminateProcess
class Win32ProcessRunner final : public IProcessRunner {
public:
    [[nodiscard]] bool launch(
        const std::filesystem::path& exe,
        const std::string& args,
        std::uint64_t& pid_out,
        std::string& err_out) override;
    [[nodiscard]] bool is_alive(std::uint64_t pid) const override;
    void terminate(std::uint64_t pid) override;
};

struct Mt5InstanceConfig {
    std::string instance_id;
    std::filesystem::path terminal_exe;
    std::filesystem::path portable_dir;
    std::int64_t login = 0;
    std::string server;
    std::filesystem::path password_dpapi_path;
    std::int32_t max_restarts = 5;
    std::int64_t base_backoff_ms = 2000;
};

struct Mt5InstanceState {
    std::string instance_id;
    std::uint64_t pid = 0u;
    bool running = false;
    std::int32_t restart_count = 0;
    core::TimestampMs next_restart_ms = 0;
    std::string last_error;
};

// Supervisore istanze portable terminal64.exe con configurazione INI, DPAPI e watchdog backoff
class Mt5Supervisor final {
public:
    Mt5Supervisor(
        const core::IClock& clock,
        std::shared_ptr<IProcessRunner> runner = nullptr);
    ~Mt5Supervisor();

    Mt5Supervisor(const Mt5Supervisor&) = delete;
    Mt5Supervisor& operator=(const Mt5Supervisor&) = delete;

    bool add_instance(Mt5InstanceConfig cfg);

    [[nodiscard]] std::filesystem::path generate_portable_ini(
        const Mt5InstanceConfig& cfg,
        const std::filesystem::path& output_ini) const;

    bool start_instance(const std::string& instance_id);
    std::size_t poll_watchdog();
    void stop_all();

    [[nodiscard]] std::vector<Mt5InstanceState> states() const;

private:
    struct InstanceSlot {
        Mt5InstanceConfig cfg;
        Mt5InstanceState state;
        std::filesystem::path ini_path;
        bool wanted_running = false;
    };

    bool launch_slot_locked(InstanceSlot& slot);

    const core::IClock& clock_;
    std::shared_ptr<IProcessRunner> runner_;
    mutable std::mutex mutex_;
    std::map<std::string, InstanceSlot> instances_;
};

}  // namespace cpp_terminal::ops

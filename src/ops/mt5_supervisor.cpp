#include "ops/mt5_supervisor.hpp"

#include "core/secret_store.hpp"

#include <algorithm>
#include <fstream>
#include <system_error>
#include <utility>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace cpp_terminal::ops {

namespace {

#ifdef _WIN32
std::wstring utf8_to_wide_sup(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int needed = ::MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    (void)::MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}
#endif

}  // namespace

bool Win32ProcessRunner::launch(
    const std::filesystem::path& exe,
    const std::string& args,
    std::uint64_t& pid_out,
    std::string& err_out) {
#ifndef _WIN32
    (void)exe;
    (void)args;
    (void)pid_out;
    err_out = "Win32ProcessRunner supportato solo su Windows";
    return false;
#else
    std::wstring cmd = L"\"" + exe.wstring() + L"\"";
    if (!args.empty()) {
        cmd += L" ";
        cmd += utf8_to_wide_sup(args);
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const std::wstring wdir = exe.has_parent_path() ? exe.parent_path().wstring() : std::wstring{};

    const BOOL ok = ::CreateProcessW(
        nullptr,
        cmd.data(),
        nullptr,
        nullptr,
        FALSE,
        DETACHED_PROCESS,
        nullptr,
        wdir.empty() ? nullptr : wdir.c_str(),
        &si,
        &pi);
    if (!ok) {
        err_out = "CreateProcessW fallita (err=" + std::to_string(::GetLastError()) + ")";
        return false;
    }

    pid_out = static_cast<std::uint64_t>(pi.dwProcessId);
    ::CloseHandle(pi.hThread);
    ::CloseHandle(pi.hProcess);
    return true;
#endif
}

bool Win32ProcessRunner::is_alive(std::uint64_t pid) const {
#ifndef _WIN32
    (void)pid;
    return false;
#else
    if (pid == 0u) {
        return false;
    }
    HANDLE h = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
    if (h == nullptr) {
        return false;
    }
    DWORD exit_code = 0u;
    const BOOL ok = ::GetExitCodeProcess(h, &exit_code);
    ::CloseHandle(h);
    return (ok != FALSE) && (exit_code == STILL_ACTIVE);
#endif
}

void Win32ProcessRunner::terminate(std::uint64_t pid) {
#ifdef _WIN32
    if (pid == 0u) {
        return;
    }
    HANDLE h = ::OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, static_cast<DWORD>(pid));
    if (h == nullptr) {
        return;
    }
    if (::TerminateProcess(h, 0u)) {
        (void)::WaitForSingleObject(h, 2000u);
    }
    ::CloseHandle(h);
#else
    (void)pid;
#endif
}

Mt5Supervisor::Mt5Supervisor(
    const core::IClock& clock,
    std::shared_ptr<IProcessRunner> runner)
    : clock_(clock),
      runner_(runner ? std::move(runner) : std::make_shared<Win32ProcessRunner>()) {}

Mt5Supervisor::~Mt5Supervisor() {
    stop_all();
}

bool Mt5Supervisor::add_instance(Mt5InstanceConfig cfg) {
    if (cfg.instance_id.empty()) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (instances_.contains(cfg.instance_id)) {
        return false;
    }
    InstanceSlot slot;
    slot.state.instance_id = cfg.instance_id;
    slot.cfg = std::move(cfg);
    instances_.emplace(slot.state.instance_id, std::move(slot));
    return true;
}

std::filesystem::path Mt5Supervisor::generate_portable_ini(
    const Mt5InstanceConfig& cfg,
    const std::filesystem::path& output_ini) const {
    std::error_code ec;
    if (output_ini.has_parent_path()) {
        std::filesystem::create_directories(output_ini.parent_path(), ec);
    }

    std::string decrypted_pwd;
    if (!cfg.password_dpapi_path.empty() && std::filesystem::exists(cfg.password_dpapi_path, ec)) {
        try {
            decrypted_pwd = core::SecretStore::load_secret(cfg.password_dpapi_path).value_or(std::string{});
        } catch (...) {
            decrypted_pwd.clear();
        }
    }

    std::ofstream ofs(output_ini, std::ios::binary | std::ios::trunc);
    ofs << "[Common]\r\n";
    if (cfg.login > 0) {
        ofs << "Login=" << cfg.login << "\r\n";
    }
    if (!cfg.server.empty()) {
        ofs << "Server=" << cfg.server << "\r\n";
    }
    if (!decrypted_pwd.empty()) {
        ofs << "Password=" << decrypted_pwd << "\r\n";
    }
    ofs << "KeepPrivate=1\r\n";
    ofs << "[StartUp]\r\n";
    ofs << "ShutdownTerminal=0\r\n";
    ofs.flush();
    return output_ini;
}

bool Mt5Supervisor::launch_slot_locked(InstanceSlot& slot) {
    const std::filesystem::path base_dir =
        slot.cfg.portable_dir.empty() ? std::filesystem::temp_directory_path() : slot.cfg.portable_dir;
    slot.ini_path = generate_portable_ini(
        slot.cfg, base_dir / ("supervisor_" + slot.cfg.instance_id + ".ini"));

    const std::string args =
        "/portable \"/config:" + slot.ini_path.string() + "\"";
    std::uint64_t new_pid = 0u;
    std::string err;
    if (!runner_->launch(slot.cfg.terminal_exe, args, new_pid, err)) {
        slot.state.running = false;
        slot.state.pid = 0u;
        slot.state.last_error = std::move(err);
        return false;
    }

    slot.state.pid = new_pid;
    slot.state.running = true;
    slot.state.last_error.clear();
    slot.state.next_restart_ms = 0;
    return true;
}

bool Mt5Supervisor::start_instance(const std::string& instance_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = instances_.find(instance_id);
    if (it == instances_.end()) {
        return false;
    }
    it->second.wanted_running = true;
    it->second.state.restart_count = 0;
    it->second.state.next_restart_ms = 0;
    return launch_slot_locked(it->second);
}

std::size_t Mt5Supervisor::poll_watchdog() {
    std::lock_guard<std::mutex> lock(mutex_);
    const core::TimestampMs now_ms = clock_.wall_ms();
    std::size_t restarted = 0u;

    for (auto& [id, slot] : instances_) {
        (void)id;
        if (!slot.wanted_running) {
            continue;
        }
        if (slot.state.running && !runner_->is_alive(slot.state.pid)) {
            slot.state.running = false;
            slot.state.pid = 0u;
            slot.state.last_error = "Terminazione imprevista processo rilevata dal watchdog";
            if (slot.state.restart_count < slot.cfg.max_restarts) {
                const std::int32_t shift = std::clamp<std::int32_t>(slot.state.restart_count, 0, 6);
                const core::TimestampMs backoff =
                    std::max<core::TimestampMs>(100, slot.cfg.base_backoff_ms) * (1LL << shift);
                slot.state.next_restart_ms = now_ms + backoff;
            }
        }

        if (!slot.state.running &&
            slot.state.restart_count < slot.cfg.max_restarts &&
            now_ms >= slot.state.next_restart_ms) {
            ++slot.state.restart_count;
            if (launch_slot_locked(slot)) {
                ++restarted;
            } else {
                const std::int32_t shift = std::clamp<std::int32_t>(slot.state.restart_count, 0, 6);
                const core::TimestampMs backoff =
                    std::max<core::TimestampMs>(100, slot.cfg.base_backoff_ms) * (1LL << shift);
                slot.state.next_restart_ms = now_ms + backoff;
            }
        }
    }
    return restarted;
}

void Mt5Supervisor::stop_all() {
    std::lock_guard<std::mutex> lock(mutex_);
    for (auto& [id, slot] : instances_) {
        (void)id;
        slot.wanted_running = false;
        if (slot.state.running && slot.state.pid != 0u) {
            runner_->terminate(slot.state.pid);
        }
        slot.state.running = false;
        slot.state.pid = 0u;
    }
}

std::vector<Mt5InstanceState> Mt5Supervisor::states() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<Mt5InstanceState> out;
    out.reserve(instances_.size());
    for (const auto& [id, slot] : instances_) {
        (void)id;
        out.push_back(slot.state);
    }
    return out;
}

}  // namespace cpp_terminal::ops

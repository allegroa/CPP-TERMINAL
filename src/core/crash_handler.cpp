#include "core/crash_handler.hpp"

#include <array>
#include <cstdio>
#include <cwchar>
#include <mutex>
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
#include <DbgHelp.h>
#endif

namespace cpp_terminal::core {

namespace {

#ifdef _WIN32
using MiniDumpWriteDumpFn = BOOL(WINAPI*)(
    HANDLE,
    DWORD,
    HANDLE,
    MINIDUMP_TYPE,
    PMINIDUMP_EXCEPTION_INFORMATION,
    PMINIDUMP_USER_STREAM_INFORMATION,
    PMINIDUMP_CALLBACK_INFORMATION);

std::mutex g_dump_cfg_mutex;
std::wstring g_dump_dir_w;
std::wstring g_app_tag_w;

bool write_minidump_internal(
    const std::filesystem::path& dump_file,
    EXCEPTION_POINTERS* exc_ptrs,
    std::string& err_out) {
    std::error_code ec;
    if (dump_file.has_parent_path()) {
        std::filesystem::create_directories(dump_file.parent_path(), ec);
    }

    HMODULE dbghelp = ::LoadLibraryW(L"DbgHelp.dll");
    if (dbghelp == nullptr) {
        err_out = "Impossibile caricare DbgHelp.dll";
        return false;
    }

    const auto proc = ::GetProcAddress(dbghelp, "MiniDumpWriteDump");
    const auto mini_dump_fn = reinterpret_cast<MiniDumpWriteDumpFn>(reinterpret_cast<void*>(proc));
    if (mini_dump_fn == nullptr) {
        ::FreeLibrary(dbghelp);
        err_out = "Funzione MiniDumpWriteDump non trovata in DbgHelp.dll";
        return false;
    }

    const std::wstring wpath = dump_file.wstring();
    HANDLE h_file = ::CreateFileW(
        wpath.c_str(),
        GENERIC_WRITE,
        0,
        nullptr,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (h_file == INVALID_HANDLE_VALUE) {
        ::FreeLibrary(dbghelp);
        err_out = "Impossibile creare file minidump: " + dump_file.string();
        return false;
    }

    MINIDUMP_EXCEPTION_INFORMATION mei{};
    PMINIDUMP_EXCEPTION_INFORMATION mei_ptr = nullptr;
    if (exc_ptrs != nullptr) {
        mei.ThreadId = ::GetCurrentThreadId();
        mei.ExceptionPointers = exc_ptrs;
        mei.ClientPointers = FALSE;
        mei_ptr = &mei;
    }

    const BOOL ok = mini_dump_fn(
        ::GetCurrentProcess(),
        ::GetCurrentProcessId(),
        h_file,
        MiniDumpNormal,
        mei_ptr,
        nullptr,
        nullptr);

    const DWORD last_err = ok ? 0u : ::GetLastError();
    ::CloseHandle(h_file);
    ::FreeLibrary(dbghelp);

    if (!ok) {
        err_out = "MiniDumpWriteDump fallita (codice Win32=" + std::to_string(last_err) + ")";
        return false;
    }
    return true;
}

LONG WINAPI unhandled_exception_filter(EXCEPTION_POINTERS* exc_ptrs) {
    std::wstring dir;
    std::wstring tag;
    {
        std::lock_guard<std::mutex> lock(g_dump_cfg_mutex);
        dir = g_dump_dir_w;
        tag = g_app_tag_w.empty() ? L"app" : g_app_tag_w;
    }
    if (!dir.empty()) {
        SYSTEMTIME st{};
        ::GetLocalTime(&st);
        const DWORD pid = ::GetCurrentProcessId();
        std::array<wchar_t, 128> fname{};
        (void)std::swprintf(
            fname.data(),
            fname.size(),
            L"crash_%ls_%lu_%04u%02u%02u_%02u%02u%02u.dmp",
            tag.c_str(),
            static_cast<unsigned long>(pid),
            static_cast<unsigned>(st.wYear),
            static_cast<unsigned>(st.wMonth),
            static_cast<unsigned>(st.wDay),
            static_cast<unsigned>(st.wHour),
            static_cast<unsigned>(st.wMinute),
            static_cast<unsigned>(st.wSecond));
        std::string ignored;
        (void)write_minidump_internal(std::filesystem::path(dir) / fname.data(), exc_ptrs, ignored);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}
#endif

}  // namespace

void install_crash_dump_handler(const std::filesystem::path& dump_dir, std::string app_tag) {
#ifdef _WIN32
    std::error_code ec;
    if (!dump_dir.empty()) {
        std::filesystem::create_directories(dump_dir, ec);
    }
    {
        std::lock_guard<std::mutex> lock(g_dump_cfg_mutex);
        g_dump_dir_w = dump_dir.wstring();
        g_app_tag_w.assign(app_tag.begin(), app_tag.end());
    }
    ::SetUnhandledExceptionFilter(&unhandled_exception_filter);
#else
    (void)dump_dir;
    (void)app_tag;
#endif
}

bool write_minidump_now(const std::filesystem::path& dump_file, std::string& err_out) {
#ifdef _WIN32
    return write_minidump_internal(dump_file, nullptr, err_out);
#else
    (void)dump_file;
    err_out = "Minidump supportato solo su Windows";
    return false;
#endif
}

}  // namespace cpp_terminal::core

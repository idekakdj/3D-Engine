// crash.cpp — see crash.h. Code that runs after the crash avoids the heap where it can: paths
// and texts are prepared into static buffers beforehand, the log ring is a static array.
#include "aether/core/crash.h"

#include "aether/core/log.h"
#include "aether/core/log_ext.h"
#include "aether/core/paths_ext.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>
#include <fstream>
#include <string>
#include <system_error>

#ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>
#    pragma warning(push)
#    pragma warning(disable : 4091) // dbghelp.h: 'typedef' ignored (SDK header)
#    include <dbghelp.h>
#    pragma warning(pop)
#    include <csignal>
#else
#    include <csignal>
#    include <execinfo.h>
#    include <fcntl.h>
#    include <sys/stat.h>
#    include <unistd.h>
#endif

#ifndef AE_VERSION
#    define AE_VERSION "unknown"
#endif

namespace fs = std::filesystem;

namespace aether::crash {
namespace {

constexpr usize kLines = 200;
constexpr usize kLine  = 400;

struct State {
    char             lines[kLines][kLine]{};
    std::atomic<u64> count{ 0 };
    std::atomic_flag crashed = ATOMIC_FLAG_INIT;
    char             application[128]{};
    char             gpu[256] = "not created yet";
    bool             dialog    = false;
    bool             installed = false;
#ifdef _WIN32
    wchar_t directory[1024]{};
    using WriteDump = BOOL(WINAPI*)(HANDLE, DWORD, HANDLE, MINIDUMP_TYPE, PMINIDUMP_EXCEPTION_INFORMATION,
                                    PMINIDUMP_USER_STREAM_INFORMATION, PMINIDUMP_CALLBACK_INFORMATION);
    WriteDump write_dump = nullptr;
#else
    char directory[1024]{};
#endif
};

State& state() {
    static State s;
    return s;
}

void copy_to(char* out, usize size, std::string_view text) {
    const usize n = std::min(text.size(), size - 1);
    std::memcpy(out, text.data(), n);
    out[n] = '\0';
}

// Called under the log system's lock, so there is one writer at a time.
void keep_line(LogLevel level, std::string_view category, std::string_view message, void*) {
    State&    s = state();
    const u64 i = s.count.load(std::memory_order_relaxed);
    std::snprintf(s.lines[i % kLines], kLine, "[%s] %.*s: %.*s\n", log_level_name(level),
                  static_cast<int>(category.size()), category.data(), static_cast<int>(std::min<usize>(message.size(), kLine)),
                  message.data());
    s.count.store(i + 1, std::memory_order_release);
}

void stamp(char* out, usize size) {
    const std::time_t now = std::time(nullptr);
    std::tm           tm{};
#ifdef _WIN32
    gmtime_s(&tm, &now);
#else
    gmtime_r(&now, &tm);
#endif
    std::strftime(out, size, "%Y%m%d-%H%M%S", &tm);
}

int describe(char* out, usize size, const char* reason) {
    const State& s = state();
    return std::snprintf(out, size,
                         "Aether crash report\nreason: %s\napplication: %s\nversion: %s\nGPU: %s\n\n"
                         "This report stays on this computer; nothing is sent anywhere.\n",
                         reason, s.application, AE_VERSION, s.gpu);
}

#ifdef _WIN32

HANDLE create_file(const wchar_t* folder, const wchar_t* name) {
    wchar_t path[1200];
    swprintf_s(path, L"%s\\%s", folder, name);
    return CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
}

void write_text(HANDLE file, const char* text) {
    DWORD written = 0;
    WriteFile(file, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
}

struct Job {
    const char*         reason;
    EXCEPTION_POINTERS* exception;
    DWORD               thread;
};

// Runs on a fresh thread: the crashed one may have no stack left.
DWORD WINAPI report_thread(void* param) {
    const Job& job = *static_cast<const Job*>(param);
    State&     s   = state();
    char       when[32];
    stamp(when, sizeof(when));
    wchar_t folder[1100];
    swprintf_s(folder, L"%s\\%hs", s.directory, when);
    CreateDirectoryW(s.directory, nullptr);
    CreateDirectoryW(folder, nullptr);

    if (HANDLE f = create_file(folder, L"report.txt"); f != INVALID_HANDLE_VALUE) {
        char text[1024];
        describe(text, sizeof(text), job.reason);
        write_text(f, text);
        CloseHandle(f);
    }
    if (HANDLE f = create_file(folder, L"log.txt"); f != INVALID_HANDLE_VALUE) {
        const u64 n = s.count.load(std::memory_order_acquire);
        for (u64 i = n > kLines ? n - kLines : 0; i < n; ++i) {
            write_text(f, s.lines[i % kLines]);
        }
        CloseHandle(f);
    }
    if (s.write_dump != nullptr) {
        if (HANDLE f = create_file(folder, L"minidump.dmp"); f != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION info{};
            info.ThreadId          = job.thread;
            info.ExceptionPointers = job.exception;
            info.ClientPointers    = FALSE;
            s.write_dump(GetCurrentProcess(), GetCurrentProcessId(), f,
                         static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo),
                         job.exception != nullptr ? &info : nullptr, nullptr, nullptr);
            CloseHandle(f);
        }
    }
    if (s.dialog) {
        wchar_t message[1400];
        swprintf_s(message,
                   L"Sorry, the program crashed.\n\nA crash report was written to:\n%s\n\n"
                   L"It stays on this computer; nothing is sent anywhere.",
                   folder);
        MessageBoxW(nullptr, message, L"Aether", MB_OK | MB_ICONERROR | MB_SYSTEMMODAL);
    }
    return 0;
}

void report(const char* reason, EXCEPTION_POINTERS* exception) {
    if (state().crashed.test_and_set()) {
        return;
    }
    Job job{ reason, exception, GetCurrentThreadId() };
    if (HANDLE thread = CreateThread(nullptr, 0, &report_thread, &job, 0, nullptr); thread != nullptr) {
        WaitForSingleObject(thread, INFINITE);
        CloseHandle(thread);
    }
}

LONG WINAPI exception_filter(EXCEPTION_POINTERS* exception) {
    char reason[96];
    std::snprintf(reason, sizeof(reason), "unhandled exception 0x%08lX at %p",
                  exception->ExceptionRecord->ExceptionCode, exception->ExceptionRecord->ExceptionAddress);
    report(reason, exception);
    return EXCEPTION_EXECUTE_HANDLER;
}

// abort() (assertions) does not reach the exception filter.
void abort_handler(int) { report("abort()", nullptr); }

#else

void write_all(int fd, const char* text, usize size) {
    while (size > 0) {
        const ssize_t n = ::write(fd, text, size);
        if (n <= 0) {
            return;
        }
        text += n;
        size -= static_cast<usize>(n);
    }
}

int create_file(const char* folder, const char* name) {
    char path[1200];
    std::snprintf(path, sizeof(path), "%s/%s", folder, name);
    return ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
}

void report(const char* reason) {
    State& s = state();
    if (s.crashed.test_and_set()) {
        return;
    }
    char when[32];
    stamp(when, sizeof(when));
    char folder[1100];
    std::snprintf(folder, sizeof(folder), "%s/%s", s.directory, when);
    ::mkdir(s.directory, 0755);
    ::mkdir(folder, 0755);

    if (const int fd = create_file(folder, "report.txt"); fd >= 0) {
        char      text[1024];
        const int n = describe(text, sizeof(text), reason);
        write_all(fd, text, std::min(static_cast<usize>(std::max(n, 0)), sizeof(text) - 1));
        ::close(fd);
    }
    if (const int fd = create_file(folder, "log.txt"); fd >= 0) {
        const u64 n = s.count.load(std::memory_order_acquire);
        for (u64 i = n > kLines ? n - kLines : 0; i < n; ++i) {
            write_all(fd, s.lines[i % kLines], std::strlen(s.lines[i % kLines]));
        }
        ::close(fd);
    }
    if (const int fd = create_file(folder, "backtrace.txt"); fd >= 0) {
        void*     frames[64];
        const int count = ::backtrace(frames, 64);
        ::backtrace_symbols_fd(frames, count, fd);
        ::close(fd);
    }
    // No portable message box here: say it on the terminal.
    char      message[1200];
    const int n = std::snprintf(message, sizeof(message), "\nCrashed (%s). A crash report was written to %s\n", reason, folder);
    write_all(2, message, std::min(static_cast<usize>(std::max(n, 0)), sizeof(message) - 1));
}

void signal_handler(int sig) {
    report(sig == SIGSEGV   ? "SIGSEGV (invalid memory access)"
           : sig == SIGABRT ? "SIGABRT (abort)"
           : sig == SIGFPE  ? "SIGFPE (arithmetic error)"
           : sig == SIGILL  ? "SIGILL (illegal instruction)"
                            : "SIGBUS (bus error)");
    ::signal(sig, SIG_DFL); // die the normal way (exit status, core dump)
    ::raise(sig);
}

#endif

[[noreturn]] void terminate_handler() {
    char reason[256] = "std::terminate";
    if (const std::exception_ptr current = std::current_exception()) {
        try {
            std::rethrow_exception(current);
        } catch (const std::exception& e) {
            std::snprintf(reason, sizeof(reason), "std::terminate: unhandled C++ exception: %s", e.what());
        } catch (...) {
            std::snprintf(reason, sizeof(reason), "std::terminate: unhandled C++ exception");
        }
    }
#ifdef _WIN32
    report(reason, nullptr);
#else
    report(reason);
#endif
    std::abort();
}

} // namespace

fs::path default_directory() { return paths::cache_dir() / "crashes"; }

void install(const Options& options) {
    State& s = state();
    if (s.installed) {
        return;
    }
    s.installed = true;
    s.dialog    = options.dialog;
    copy_to(s.application, sizeof(s.application), options.application);
    const fs::path  dir = options.directory.empty() ? default_directory() : options.directory;
    std::error_code ec;
    fs::create_directories(dir, ec);
    add_log_sink(&keep_line, nullptr);
    std::set_terminate(&terminate_handler);
#ifdef _WIN32
    wcsncpy_s(s.directory, dir.c_str(), _TRUNCATE);
    if (HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll"); dbghelp != nullptr) {
        s.write_dump = reinterpret_cast<State::WriteDump>(
            reinterpret_cast<void*>(GetProcAddress(dbghelp, "MiniDumpWriteDump")));
    }
    SetUnhandledExceptionFilter(&exception_filter);
    std::signal(SIGABRT, &abort_handler);
#else
    copy_to(s.directory, sizeof(s.directory), dir.string());
    void* warm_up[1];
    ::backtrace(warm_up, 1); // loads libgcc now, not inside the handler
    static char alternate[1 << 16]; // so a stack overflow on the main thread can be reported
    stack_t     stack{};
    stack.ss_sp   = alternate;
    stack.ss_size = sizeof(alternate);
    ::sigaltstack(&stack, nullptr);
    struct sigaction action {};
    action.sa_handler = &signal_handler;
    action.sa_flags   = SA_ONSTACK;
    for (const int sig : { SIGSEGV, SIGABRT, SIGFPE, SIGILL, SIGBUS }) {
        ::sigaction(sig, &action, nullptr);
    }
#endif
}

void set_gpu(std::string_view description) { copy_to(state().gpu, sizeof(state().gpu), description); }

bool is_automated(int argc, const char* const* argv) {
    for (int i = 1; i < argc; ++i) {
        for (const char* flag : { "--check", "--frames", "--self-test", "--export", "--package" }) {
            if (std::strcmp(argv[i], flag) == 0) {
                return true;
            }
        }
    }
    return std::getenv("AETHER_NO_CRASH_DIALOG") != nullptr;
}

std::optional<fs::path> unseen_report(const fs::path& directory) {
    std::optional<fs::path> newest;
    std::error_code         ec;
    for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code probe;
        if (!fs::is_regular_file(it->path() / "report.txt", probe) || fs::exists(it->path() / "seen", probe)) {
            continue;
        }
        if (!newest || it->path().filename() > newest->filename()) {
            newest = it->path(); // folder names are UTC time stamps
        }
    }
    return newest;
}

void mark_seen(const fs::path& directory) {
    std::error_code ec;
    for (fs::directory_iterator it(directory, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code probe;
        if (fs::is_directory(it->path(), probe)) {
            // A stream takes the path itself: fopen would mangle non-ASCII folders on Windows.
            std::ofstream(it->path() / "seen").put('\n');
        }
    }
}

void test_hook() {
    static const char* kind  = std::getenv("AETHER_CRASH_TEST");
    static int         calls = 0;
    if (kind == nullptr || ++calls != 5) {
        return;
    }
    AE_LOG_WARN("Crash", "AETHER_CRASH_TEST={}: crashing on purpose", kind);
    if (std::strcmp(kind, "abort") == 0) {
        std::abort();
    }
    if (std::strcmp(kind, "terminate") == 0) {
        std::terminate();
    }
    if (std::strcmp(kind, "segv") == 0) {
        volatile int* nothing = nullptr;
        *nothing              = 1;
    }
}

} // namespace aether::crash

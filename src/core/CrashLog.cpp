#include "core/CrashLog.hpp"

#include "core/Log.hpp"
#include "core/PathText.hpp"

#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <windows.h>
// dbghelp.h needs windows.h first.
#include <dbghelp.h>
#else
#include <execinfo.h>
#include <fcntl.h>
#include <sys/file.h>
#include <signal.h>
#include <unistd.h>
#endif

namespace tbr {

namespace fs = std::filesystem;

namespace {

#ifndef _WIN32
/// Whether a process with this id is running now. Only asked where the file
/// system cannot say whether a mark is held.
bool processRuns(long pid) { return pid > 0 && kill(static_cast<pid_t>(pid), 0) == 0; }
#endif

long ownProcess() {
#ifdef _WIN32
    return static_cast<long>(GetCurrentProcessId());
#else
    return static_cast<long>(getpid());
#endif
}

RunMark g_mark;  // this run's own

void onTerminate() {
    // An exception nobody caught: say which, then let abort() record the stack.
    std::string what = "no exception";
    if (const std::exception_ptr current = std::current_exception()) {
        try {
            std::rethrow_exception(current);
        } catch (const std::exception& e) {
            what = e.what();
        } catch (...) {
            what = "an exception of unknown type";
        }
    }
    log::error("CRASH: uncaught exception: {}", what);
    std::abort();
}

#ifdef _WIN32

std::wstring g_logFile;
std::wstring g_dumpFolder;

/// Appends text to the log file without the program's own (possibly broken) machinery.
void appendRaw(const char* text) {
    const HANDLE file = CreateFileW(g_logFile.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, text, static_cast<DWORD>(std::strlen(text)), &written, nullptr);
    CloseHandle(file);
}

/// "tbr_studio.exe+0x1234" for an address, so it can be looked up afterward.
void describeAddress(void* address, char* out, std::size_t size) {
    HMODULE module = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(address), &module) &&
        module) {
        GetModuleFileNameA(module, name, MAX_PATH);
        const char* base = std::strrchr(name, '\\');
        std::snprintf(out, size, "%s+0x%llx", base ? base + 1 : name,
                      static_cast<unsigned long long>(static_cast<char*>(address) - reinterpret_cast<char*>(module)));
    } else {
        std::snprintf(out, size, "%p", address);
    }
}

LONG WINAPI onCrash(EXCEPTION_POINTERS* info) {
    char line[512];
    char where[300];
    describeAddress(info->ExceptionRecord->ExceptionAddress, where, sizeof where);
    std::snprintf(line, sizeof line, "\nCRASH: exception 0x%08lx at %s\n", static_cast<unsigned long>(info->ExceptionRecord->ExceptionCode), where);
    appendRaw(line);
    void* frames[48];
    const USHORT count = CaptureStackBackTrace(0, 48, frames, nullptr);
    for (USHORT i = 0; i < count; ++i) {
        describeAddress(frames[i], where, sizeof where);
        std::snprintf(line, sizeof line, "  #%u %s\n", static_cast<unsigned>(i), where);
        appendRaw(line);
    }
    // A small dump: the stacks and the faulting thread's context, enough to find the line.
    SYSTEMTIME now;
    GetLocalTime(&now);
    wchar_t dumpName[64];
    swprintf(dumpName, 64, L"\\crash-%04u%02u%02u-%02u%02u%02u.dmp", now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);
    const std::wstring dumpPath = g_dumpFolder + dumpName;
    const HANDLE dump = CreateFileW(dumpPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (dump != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION exception{GetCurrentThreadId(), info, FALSE};
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), dump, MiniDumpNormal, &exception, nullptr, nullptr);
        CloseHandle(dump);
        appendRaw("  crash dump written beside this log\n");
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

#else

int g_logFd = -1;

void onSignal(int signal) {
    if (g_logFd >= 0) {
        char line[96];
        const int length = std::snprintf(line, sizeof line, "\nCRASH: signal %d (%s)\n", signal, strsignal(signal));
        if (length > 0) (void)!write(g_logFd, line, static_cast<std::size_t>(length));
        void* frames[64];
        const int count = backtrace(frames, 64);
        backtrace_symbols_fd(frames, count, g_logFd);
    }
    // Then crash as the system would have, so it is still reported as a crash.
    ::signal(signal, SIG_DFL);
    raise(signal);
}

#endif

}  // namespace

void installCrashLog(const fs::path& logFile) {
    std::set_terminate(onTerminate);
    if (logFile.empty()) return;
#ifdef _WIN32
    g_logFile = logFile.wstring();
    g_dumpFolder = logFile.parent_path().wstring();
    SetUnhandledExceptionFilter(onCrash);
#else
    g_logFd = open(logFile.c_str(), O_WRONLY | O_APPEND | O_CLOEXEC);
    // Its own stack, so a crash from running out of stack can still be written.
    static char altStack[64 * 1024];
    stack_t stack{};
    stack.ss_sp = altStack;
    stack.ss_size = sizeof altStack;
    sigaltstack(&stack, nullptr);
    void* warmUp[1];
    backtrace(warmUp, 1);  // loads what backtrace() needs now, not inside the handler
    struct sigaction action {};
    action.sa_handler = onSignal;
    action.sa_flags = SA_ONSTACK | SA_RESETHAND;
    sigemptyset(&action.sa_mask);
    for (const int signal : {SIGSEGV, SIGBUS, SIGFPE, SIGILL, SIGABRT}) sigaction(signal, &action, nullptr);
#endif
}

RunMark::~RunMark() { abandon(); }

bool RunMark::hold(const fs::path& file, const std::string& text) {
    abandon();
#ifdef _WIN32
    // Others may read it, but opening it for writing fails for as long as this handle is open.
    const HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    FlushFileBuffers(handle);
    held_ = reinterpret_cast<std::intptr_t>(handle);
#else
    // Made under another name, held, and only then given its own: a window
    // starting at the same instant never sees a mark that is not yet held
    // (it would take it for a crash and remove it).
    // Not passed on to the programs this one starts (an export): they would keep the mark held after a crash.
    fs::path making = file;
    making += ".new";
    const int fd = ::open(making.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) return false;
    (void)::flock(fd, LOCK_EX);  // nobody else holds a file this new for longer than an instant
    if (::write(fd, text.data(), text.size()) < 0) {
        // The mark is there and held all the same; only the pointer to the log is missing.
    }
    if (::rename(making.c_str(), file.c_str()) != 0) {
        ::close(fd);
        std::error_code ec;
        fs::remove(making, ec);
        return false;
    }
    held_ = fd;
#endif
    file_ = file;
    return true;
}

void RunMark::abandon() {
    if (held_ != -1) {
#ifdef _WIN32
        CloseHandle(reinterpret_cast<HANDLE>(held_));
#else
        ::close(static_cast<int>(held_));
#endif
    }
    held_ = -1;
    file_.clear();
}

void RunMark::end() {
    if (file_.empty()) return;
    // Removed while still held, so that no other start sees it let go of and takes it for a crash.
    std::error_code ec;
    fs::remove(file_, ec);
    abandon();
}

bool RunMark::heldByARun(const fs::path& file) {
#ifdef _WIN32
    const HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_SHARING_VIOLATION;
    CloseHandle(handle);
    return false;
#else
    const int fd = ::open(file.c_str(), O_RDWR | O_CLOEXEC);
    if (fd < 0) return false;
    bool held = false;
    if (::flock(fd, LOCK_EX | LOCK_NB) == 0) {
        (void)::flock(fd, LOCK_UN);
    } else if (errno == EWOULDBLOCK) {
        held = true;
    } else {
        // A file system without locks: the process id written in the mark has to do.
        std::ifstream in(file, std::ios::binary);
        std::string logText, pidText;
        std::getline(in, logText);
        std::getline(in, pidText);
        try {
            held = !pidText.empty() && std::stol(pidText) != ownProcess() && processRuns(std::stol(pidText));
        } catch (...) {
            held = false;
        }
    }
    ::close(fd);
    return held;
#endif
}

std::optional<fs::path> markRunStarted(const fs::path& folder, const fs::path& logFile) {
    if (folder.empty()) return std::nullopt;
    // A start after a start, in one process, means the earlier run never ended.
    g_mark.abandon();
    // Every window has a mark of its own, held for as long as it lives. A mark
    // nobody holds is of a run that did not end cleanly, whichever window it
    // was and whatever the others did since.
    std::error_code ec;
    std::vector<fs::path> left;
    if (fs::exists(folder / "running.txt", ec)) left.push_back(folder / "running.txt");  // 0.8.0 and before: one mark for all
    std::vector<fs::path> unfinished;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = pathToUtf8(it->path().filename());
        if (name.rfind("running-", 0) != 0) continue;
        std::error_code local;
        if (!fs::is_regular_file(it->path(), local)) continue;
        if (it->path().extension() == ".txt") {
            if (!RunMark::heldByARun(it->path())) left.push_back(it->path());
        } else if (it->path().extension() == ".new") {
            // A mark that was being made when its run died, long ago: nothing to report, only to tidy.
            const fs::file_time_type written = fs::last_write_time(it->path(), local);
            if (!local && fs::file_time_type::clock::now() - written > std::chrono::minutes(10)) unfinished.push_back(it->path());
        }
    }
    for (const fs::path& mark : unfinished) fs::remove(mark, ec);
    std::optional<fs::path> previous;
    fs::file_time_type newest{};
    for (const fs::path& mark : left) {
        std::string logText;
        {
            std::ifstream in(mark, std::ios::binary);
            std::getline(in, logText);
        }
        const fs::file_time_type time = fs::last_write_time(mark, ec);
        if (!previous || (!ec && time >= newest)) {
            previous = logText.empty() ? folder : pathFromUtf8(logText);
            newest = ec ? fs::file_time_type{} : time;
        }
        fs::remove(mark, ec);
    }
    static int starts = 0;
    const std::string name = "running-" + std::to_string(ownProcess()) + "-" + std::to_string(++starts) + ".txt";
    (void)g_mark.hold(folder / pathFromUtf8(name), pathToUtf8(logFile) + "\n" + std::to_string(ownProcess()) + "\n");
    return previous;
}

void markRunEnded() { g_mark.end(); }

}  // namespace tbr

#pragma once
// Small bounded breadcrumb log. No signal handlers, JNI calls, or stack unwinding on faults.
// A completed write survives a process exit (not guaranteed to survive device power loss).
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <fcntl.h>
#include <unistd.h>
#include <sys/syscall.h>

namespace tacz::android::diagnostics {
inline std::mutex mutex;
inline int fd = -1;
inline size_t written = 0;
inline std::filesystem::path currentPath;
inline void init(const std::filesystem::path& root) {
    if (root.empty()) return;
    std::lock_guard lock(mutex);
    if (fd >= 0) return;
    std::error_code ec;
    std::filesystem::create_directories(root, ec);
    const auto current = root / "tacz_diagnostics.log";
    if (std::filesystem::exists(current, ec)) {
        std::filesystem::rename(current, root / "tacz_diagnostics.previous.log", ec);
    }
    currentPath=current;
    fd = ::open(current.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    written = 0;
}
inline void event(const char* format, ...) {
    std::lock_guard lock(mutex);
    if (fd < 0) return;
    if (written >= 1024u * 1024u) {
        ::close(fd); fd=-1;
        std::error_code ec;
        std::filesystem::rename(currentPath,currentPath.parent_path()/"tacz_diagnostics.rolling.log",ec);
        fd=::open(currentPath.c_str(),O_WRONLY|O_CREAT|O_TRUNC|O_CLOEXEC,0600);
        written=0; if(fd<0) return;
    }
    char line[768];
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    int prefix = std::snprintf(line, sizeof(line), "%lld pid=%d tid=%ld ", (long long)ms, int(getpid()), long(::syscall(SYS_gettid)));
    if (prefix < 0 || size_t(prefix) >= sizeof(line)-2) return;
    va_list args; va_start(args, format);
    std::vsnprintf(line + prefix, sizeof(line) - size_t(prefix) - 1, format, args);
    va_end(args);
    size_t len = std::strlen(line); line[len++] = '\n';
    const auto n = ::write(fd, line, len);
    if (n > 0) written += size_t(n);
}
inline void memory(const char* stage) {
    long total=0, resident=0;
    if (FILE* f = std::fopen("/proc/self/statm", "r")) {
        (void)std::fscanf(f, "%ld %ld", &total, &resident); std::fclose(f);
    }
    long peak=0,anon=0,swap=0;
    if(FILE* f=std::fopen("/proc/self/status","r")) {
        char line[256];
        while(std::fgets(line,sizeof(line),f)) {
            long value=0;
            if(std::sscanf(line,"VmHWM: %ld",&value)==1) peak=value;
            if(std::sscanf(line,"RssAnon: %ld",&value)==1) anon=value;
            if(std::sscanf(line,"VmSwap: %ld",&value)==1) swap=value;
        }
        std::fclose(f);
    }
    event("%s peakKiB=%ld anonKiB=%ld swapKiB=%ld rssKiB=%ld virtualKiB=%ld", stage, peak,anon,swap,
          resident * (::sysconf(_SC_PAGESIZE)/1024), total * (::sysconf(_SC_PAGESIZE)/1024));
}
inline void close() {
    std::lock_guard lock(mutex);
    if (fd >= 0) ::close(fd);
    fd = -1;
}
}

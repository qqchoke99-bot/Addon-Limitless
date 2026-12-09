#include "client/render/TrailBreadcrumb.h"

#include <chrono>
#include <mutex>
#include <optional>
#include <string>
#include <Windows.h>

namespace tacz::client::trailbreadcrumb {
namespace {
std::mutex mutex;
model::trailbreadcrumb::Window window;
struct File {
    HANDLE handle=INVALID_HANDLE_VALUE;
    ~File() { if (handle!=INVALID_HANDLE_VALUE) CloseHandle(handle); }
} file;
uint64_t sequence=0,run=0;
std::optional<uint64_t> preparedEpoch;
std::optional<uint64_t> failedEpoch;
bool attempted=false,healthy=false;
bool experimentArmed=false;
unsigned experimentLines=0;
bool append(unsigned sample,char const* stage,uint32_t token,std::string_view detail) {
    if (file.handle==INVALID_HANDLE_VALUE || !healthy) return false;
    auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    auto line="[trail-breadcrumb] run="+std::to_string(run)+" pid="+std::to_string(GetCurrentProcessId())+
        " seq="+std::to_string(++sequence)+" utcMs="+std::to_string(ms)+" tid="+std::to_string(GetCurrentThreadId())+
        " sample="+std::to_string(sample)+" token="+std::to_string(token)+" stage="+stage;
    if (!detail.empty()) {
        line+=' ';
        for (auto ch:detail.substr(0,512)) line+=ch=='\r' || ch=='\n' ? ' ' : ch;
    }
    line+="\r\n";
    DWORD written=0;
    healthy=WriteFile(file.handle,line.data(),DWORD(line.size()),&written,nullptr) && written==line.size() && FlushFileBuffers(file.handle);
    return healthy;
}
} // namespace
bool initialize(std::filesystem::path const& dataDir) noexcept {
    try {
        std::lock_guard lock(mutex);
        if (attempted) return healthy;
        attempted=true;
        std::filesystem::create_directories(dataDir);
        auto path=dataDir/"campfire-trail-breadcrumb.log";
        file.handle=CreateFileW(path.c_str(),GENERIC_WRITE,FILE_SHARE_READ,nullptr,OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL|FILE_FLAG_WRITE_THROUGH,nullptr);
        LARGE_INTEGER end{};
        healthy=file.handle!=INVALID_HANDLE_VALUE && SetFilePointerEx(file.handle,end,nullptr,FILE_END);
        run=uint64_t(std::chrono::system_clock::now().time_since_epoch().count());
        return append(0,"session.begin",0,model::trailbreadcrumb::Detailed ?
            "build=0.4.23 detailedBreadcrumbs=true collision=off firstSegment=next-tick" :
            "build=0.4.23 detailedBreadcrumbs=false collision=off firstSegment=next-tick");
    } catch (...) { return false; }
}
unsigned enabled::route() noexcept { try { std::lock_guard lock(mutex); return window.route(); } catch (...) { return 0; } }
unsigned enabled::submit() noexcept { try { std::lock_guard lock(mutex); return window.submit(); } catch (...) { return 0; } }
unsigned enabled::captureAttempt() noexcept { try { std::lock_guard lock(mutex); return window.captureAttempt(); } catch (...) { return 0; } }
void enabled::bind(unsigned sample,uint32_t token) noexcept { try { std::lock_guard lock(mutex); window.bind(sample,token); } catch (...) {} }
void enabled::effectName(std::string_view name) noexcept {
    try {
        std::lock_guard lock(mutex);
        auto sample=window.effectName(name);
        if (sample) append(sample,"initializer.effectName",0,"effect="+std::string(name));
    } catch (...) {}
}
bool armExperiment() noexcept {
    try {
        std::lock_guard lock(mutex);
        if (!healthy || experimentArmed) return false;
        experimentArmed=true;
        return append(0,"experiment.begin",0,"requests=8 oneRunPerProcess=true nativeRegistry=unverified MolangCompile=unverified");
    } catch (...) { return false; }
}
void experiment(uint32_t token,char const* phase,std::string_view effect,bool captured,bool appended) noexcept {
    try {
        std::lock_guard lock(mutex);
        if (!experimentArmed || experimentLines>=48) return;
        ++experimentLines;
        append(0,"experiment",token,"phase="+std::string(phase)+" effect="+std::string(effect)+
            " captured="+std::to_string(captured)+" appended="+std::to_string(appended));
    } catch (...) {}
}
unsigned enabled::claim(uint32_t token,model::trailbreadcrumb::Phase phase) noexcept {
    try { std::lock_guard lock(mutex); return window.claim(token,phase); } catch (...) { return 0; }
}
void enabled::write(unsigned sample,char const* stage,uint32_t token,std::string_view detail) noexcept {
    if (!sample) return;
    try { std::lock_guard lock(mutex); append(sample,stage,token,detail); } catch (...) {}
}
void failure(uint64_t epoch,std::string_view reason) noexcept {
    try {
        std::lock_guard lock(mutex);
        if (failedEpoch && epoch<=*failedEpoch) return;
        failedEpoch=epoch;
        append(0,"scope.failure",0,"epoch="+std::to_string(epoch)+" reason="+std::string(reason));
    } catch (...) {}
}
void prepared(uint64_t epoch,int64_t resourcesMs,int64_t mapMs,int64_t totalMs) noexcept {
    try {
        std::lock_guard lock(mutex);
        if (preparedEpoch && epoch<=*preparedEpoch) return;
        preparedEpoch=epoch;
        append(0,"warmup.complete",0,"epoch="+std::to_string(epoch)+" resourcesMs="+std::to_string(resourcesMs)+
            " mapMs="+std::to_string(mapMs)+" totalMs="+std::to_string(totalMs)+" particleAPICalls=0");
    } catch (...) {}
}
} // namespace tacz::client::trailbreadcrumb

#pragma once

// Host stand-in for pl/Logger.hpp.
//
// The real header is fmt-based and header-only, which the host build could use; what it
// cannot use is `__android_log_print`. Keeping the interface identical means the Android
// sources compile unchanged on the host.

#include <string>
#include <string_view>

namespace pl::log {

class Logger {
public:
    explicit Logger(std::string name) : name_(std::move(name)) {}

    static Logger& getOrCreate(std::string name) {
        static Logger logger(std::move(name));
        return logger;
    }

    template <typename... Args>
    void info(std::string_view, Args&&...) const {}
    template <typename... Args>
    void debug(std::string_view, Args&&...) const {}
    template <typename... Args>
    void warn(std::string_view, Args&&...) const {}
    template <typename... Args>
    void error(std::string_view, Args&&...) const {}

    [[nodiscard]] std::string const& name() const { return name_; }

private:
    std::string name_;
};

} // namespace pl::log

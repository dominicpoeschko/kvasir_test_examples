#pragma once
// uc_log for the host tests of common/: every line is kept as the text a printer would show, with its level in front
// ("W wifi: ..."), so a test can say what the log says and what it does not. std::format checks the line at compile
// time, as uc_log does on the target.
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace UcLogShim {
inline std::vector<std::string> lines{};

template<typename... Args>
void log(char                        level,
         std::format_string<Args...> format,
         Args&&... args) {
    lines.push_back(std::format("{} {}", level, std::format(format, std::forward<Args>(args)...)));
}
}   // namespace UcLogShim

#define UC_LOG_D(...) ::UcLogShim::log('D', __VA_ARGS__)
#define UC_LOG_I(...) ::UcLogShim::log('I', __VA_ARGS__)
#define UC_LOG_W(...) ::UcLogShim::log('W', __VA_ARGS__)
#define UC_LOG_E(...) ::UcLogShim::log('E', __VA_ARGS__)
#define UC_LOG_C(...) ::UcLogShim::log('C', __VA_ARGS__)

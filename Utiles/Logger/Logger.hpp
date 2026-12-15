#pragma once

#include <spdlog/spdlog.h>
#include <spdlog/sinks/stdout_color_sinks.h>
#include <memory>
#include <string>

struct pl_log_t;

namespace heisenberg {

// 通用日志入口：包含应用模块日志（spdlog、LOG_* 宏）和 libplacebo 日志适配。
// 两类日志统一输出到控制台及按模块目录保存的滚动日志文件。
class Logger {
public:
    Logger() = delete;

    // 初始化日志环境
    static void Init(const std::string& pattern = kDefaultPattern);

    // 设置应用日志的输出级别，也会过滤转接进来的 libplacebo 日志
    static void SetLevel(spdlog::level::level_enum level);

    // 关闭 spdlog 日志系统
    static void Shutdown();

    // 按源文件所属目录获取或创建模块日志器，供 LOG_* 宏使用
    static spdlog::logger* ModuleLogger(const char* file);

    // 按名称查询 spdlog 注册的日志器，未注册时返回空指针
    static std::shared_ptr<spdlog::logger> GetLogger(const std::string& name);

    // 创建 libplacebo 日志句柄，将其消息按级别转接到应用日志
    // 采集级别及开关在 Logger.cpp 中配置；使用方须在相关对象销毁后释放句柄
    static const pl_log_t* CreateLibplaceboLog();

    // 默认格式：时间、级别、线程、源文件及行号、消息
    static constexpr const char* kDefaultPattern =
        "[%Y-%m-%d %H:%M:%S.%e] [%^%8l%$] [%t] [%s:%#] %v";
};

} // namespace heisenberg

#define LOG_TRACE(...) \
    SPDLOG_LOGGER_CALL(::heisenberg::Logger::ModuleLogger(__FILE__), spdlog::level::trace, __VA_ARGS__)

#define LOG_DEBUG(...) \
    SPDLOG_LOGGER_CALL(::heisenberg::Logger::ModuleLogger(__FILE__), spdlog::level::debug, __VA_ARGS__)

#define LOG_INFO(...) \
    SPDLOG_LOGGER_CALL(::heisenberg::Logger::ModuleLogger(__FILE__), spdlog::level::info, __VA_ARGS__)

#define LOG_WARN(...) \
    SPDLOG_LOGGER_CALL(::heisenberg::Logger::ModuleLogger(__FILE__), spdlog::level::warn, __VA_ARGS__)

#define LOG_ERROR(...) \
    SPDLOG_LOGGER_CALL(::heisenberg::Logger::ModuleLogger(__FILE__), spdlog::level::err, __VA_ARGS__)

#define LOG_CRITICAL(...) \
    SPDLOG_LOGGER_CALL(::heisenberg::Logger::ModuleLogger(__FILE__), spdlog::level::critical, __VA_ARGS__)

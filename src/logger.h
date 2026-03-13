#pragma once
#include <winsock2.h>
#include <windows.h>
#include <string>
#include <sstream>
#include <fstream>
#include <iostream>
#include <mutex>

enum class LogLevel : int {
    Emergency = 0,
    Alert     = 1,
    Critical  = 2,
    Error     = 3,
    Warning   = 4,
    Notice    = 5,
    Info      = 6,
    Debug     = 7
};

class Logger {
public:
    static Logger& Instance() {
        static Logger inst;
        return inst;
    }

    void SetLevel(LogLevel level) {
        m_level = level;
    }

    void SetLogFile(const std::string& path) {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_file.is_open()) {
            m_file.close();
        }
        if (!path.empty() && path != "stderr") {
            m_file.open(path, std::ios::app);
        }
    }

    void Log(LogLevel level, const std::string& msg) {
        if (static_cast<int>(level) > static_cast<int>(m_level)) {
            return;
        }
        std::string line = Format(level, msg);
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_file.is_open()) {
            m_file << line << '\n';
            m_file.flush();
        } else {
            std::cerr << line << '\n';
        }
    }

    template<typename... Args>
    void Emergency(Args&&... args) {
        Log(LogLevel::Emergency, Concat(std::forward<Args>(args)...));
    }

    template<typename... Args>
    void Alert(Args&&... args) {
        Log(LogLevel::Alert, Concat(std::forward<Args>(args)...));
    }

    template<typename... Args>
    void Critical(Args&&... args) {
        Log(LogLevel::Critical, Concat(std::forward<Args>(args)...));
    }

    template<typename... Args>
    void Error(Args&&... args) {
        Log(LogLevel::Error, Concat(std::forward<Args>(args)...));
    }

    template<typename... Args>
    void Warning(Args&&... args) {
        Log(LogLevel::Warning, Concat(std::forward<Args>(args)...));
    }

    template<typename... Args>
    void Notice(Args&&... args) {
        Log(LogLevel::Notice, Concat(std::forward<Args>(args)...));
    }

    template<typename... Args>
    void Info(Args&&... args) {
        Log(LogLevel::Info, Concat(std::forward<Args>(args)...));
    }

    template<typename... Args>
    void Debug(Args&&... args) {
        Log(LogLevel::Debug, Concat(std::forward<Args>(args)...));
    }

private:
    Logger() : m_level(LogLevel::Notice) {}

    static std::string LevelStr(LogLevel l) {
        switch (l) {
        case LogLevel::Emergency: return "EMERG";
        case LogLevel::Alert:     return "ALERT";
        case LogLevel::Critical:  return "CRIT";
        case LogLevel::Error:     return "ERROR";
        case LogLevel::Warning:   return "WARNING";
        case LogLevel::Notice:    return "NOTICE";
        case LogLevel::Info:      return "INFO";
        case LogLevel::Debug:     return "DEBUG";
        default:                  return "UNKNOWN";
        }
    }

    static std::string Timestamp() {
        SYSTEMTIME st;
        GetLocalTime(&st);
        char buf[32];
        snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
                 st.wYear, st.wMonth, st.wDay,
                 st.wHour, st.wMinute, st.wSecond);
        return buf;
    }

    std::string Format(LogLevel level, const std::string& msg) {
        return "[" + Timestamp() + "] " + LevelStr(level) + ": " + msg;
    }

    template<typename T>
    static std::string Concat(T&& t) {
        std::ostringstream oss;
        oss << std::forward<T>(t);
        return oss.str();
    }

    template<typename T, typename... Rest>
    static std::string Concat(T&& t, Rest&&... rest) {
        std::ostringstream oss;
        oss << std::forward<T>(t) << Concat(std::forward<Rest>(rest)...);
        return oss.str();
    }

    LogLevel      m_level;
    std::mutex    m_mutex;
    std::ofstream m_file;
};

#define LOG_EMERG(...)  Logger::Instance().Emergency(__VA_ARGS__)
#define LOG_ALERT(...)  Logger::Instance().Alert(__VA_ARGS__)
#define LOG_CRIT(...)   Logger::Instance().Critical(__VA_ARGS__)
#define LOG_ERROR(...)  Logger::Instance().Error(__VA_ARGS__)
#define LOG_WARN(...)   Logger::Instance().Warning(__VA_ARGS__)
#define LOG_NOTICE(...) Logger::Instance().Notice(__VA_ARGS__)
#define LOG_INFO(...)   Logger::Instance().Info(__VA_ARGS__)
#define LOG_DEBUG(...)  Logger::Instance().Debug(__VA_ARGS__)

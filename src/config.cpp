#include "config.h"
#include <fstream>
#include <algorithm>
#include <cctype>

std::string Config::Trim(const std::string& s) {
    size_t start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) {
        return "";
    }
    size_t end = s.find_last_not_of(" \t\r\n");
    std::string r = s.substr(start, end - start + 1);
    if (r.size() >= 2 &&
        ((r.front() == '"'  && r.back() == '"') ||
         (r.front() == '\'' && r.back() == '\''))) {
        r = r.substr(1, r.size() - 2);
    }
    return r;
}

std::string Config::StripComment(const std::string& s) {
    size_t pos = s.find(';');
    if (pos == std::string::npos) {
        pos = s.find('#');
    }
    if (pos == std::string::npos) {
        return s;
    }
    return s.substr(0, pos);
}

static int ToInt(const std::string& s, int def = 0) {
    try {
        return std::stoi(s);
    } catch (...) {
        return def;
    }
}

static PmStrategy ToPm(const std::string& s) {
    if (s == "static") {
        return PmStrategy::Static;
    }
    if (s == "ondemand") {
        return PmStrategy::OnDemand;
    }
    return PmStrategy::Dynamic;
}

static std::string ToLower(const std::string& s) {
    std::string r = s;
    std::transform(r.begin(), r.end(), r.begin(),
                   [](unsigned char c){ return (char)std::tolower(c); });
    return r;
}

void Config::ApplyGlobal(const std::string& key, const std::string& val) {
    std::string k = ToLower(key);
    if (k == "pid") {
        m_global.m_pid_file = val;
    } else if (k == "error_log") {
        m_global.m_error_log = val;
    } else if (k == "log_level") {
        m_global.m_log_level = val;
    } else if (k == "daemonize") {
        m_global.m_daemonize = (ToLower(val) == "yes");
    } else if (k == "emergency_restart_threshold") {
        m_global.m_emergency_restart_threshold = ToInt(val);
    } else if (k == "emergency_restart_interval") {
        m_global.m_emergency_restart_interval = ToInt(val);
    } else if (k == "process_control_timeout") {
        m_global.m_process_control_timeout = ToInt(val);
    } else if (k == "process.max") {
        m_global.m_process_max_children = ToInt(val);
    }
}

void Config::ApplyPool(PoolConfig& p, const std::string& key, const std::string& val) {
    std::string k = ToLower(key);

    if (k.rfind("php_value[", 0) == 0 && k.back() == ']') {
        p.m_php_values[key.substr(10, key.size() - 11)] = val;
        return;
    }
    if (k.rfind("php_admin_value[", 0) == 0 && k.back() == ']') {
        p.m_php_admin_values[key.substr(16, key.size() - 17)] = val;
        return;
    }
    if (k.rfind("env[", 0) == 0 && k.back() == ']') {
        p.m_env_vars[key.substr(4, key.size() - 5)] = val;
        return;
    }

    if (k == "listen") {
        size_t colon = val.rfind(':');
        if (colon != std::string::npos) {
            p.m_listen_address = val.substr(0, colon);
            p.m_listen_port    = ToInt(val.substr(colon + 1), 9000);
        } else {
            int port = ToInt(val, 0);
            if (port > 0) {
                p.m_listen_address = "127.0.0.1";
                p.m_listen_port    = port;
            }
        }
    } else if (k == "listen.backlog") {
        p.m_listen_backlog = ToInt(val);
    } else if (k == "listen.allowed_clients") {
        p.m_allowed_clients = val;
    } else if (k == "pm") {
        p.m_pm = ToPm(val);
    } else if (k == "pm.max_children") {
        p.m_pm_max_children = ToInt(val, 5);
    } else if (k == "pm.start_servers") {
        p.m_pm_start_servers = ToInt(val, 2);
    } else if (k == "pm.min_spare_servers") {
        p.m_pm_min_spare_servers = ToInt(val, 1);
    } else if (k == "pm.max_spare_servers") {
        p.m_pm_max_spare_servers = ToInt(val, 3);
    } else if (k == "pm.max_requests") {
        p.m_pm_max_requests = ToInt(val, 0);
    } else if (k == "pm.process_idle_timeout") {
        p.m_pm_process_idle_timeout = ToInt(val, 10);
    } else if (k == "php_cgi_path" || k == "php-cgi") {
        p.m_php_cgi_path = val;
    } else if (k == "chdir") {
        p.m_chdir = val;
    } else if (k == "slowlog") {
        p.m_slowlog_path = val;
    } else if (k == "request_slowlog_timeout") {
        p.m_request_slowlog_timeout = ToInt(val);
    } else if (k == "request_terminate_timeout") {
        p.m_request_terminate_timeout = ToInt(val);
    } else if (k == "connect_timeout") {
        p.m_connect_timeout = ToInt(val);
    }
}

bool Config::Load(const std::string& path) {
    std::ifstream f(path);
    if (!f.is_open()) {
        m_last_error = "Cannot open config file: " + path;
        return false;
    }

    m_global.m_pools.clear();
    PoolConfig* current_pool = nullptr;
    bool in_global = true;

    std::string line;
    while (std::getline(f, line)) {
        line = Trim(StripComment(line));
        if (line.empty()) {
            continue;
        }

        if (line.front() == '[' && line.back() == ']') {
            std::string section = Trim(line.substr(1, line.size() - 2));
            if (ToLower(section) == "global") {
                in_global    = true;
                current_pool = nullptr;
            } else {
                in_global = false;
                m_global.m_pools.emplace_back();
                m_global.m_pools.back().m_name = section;
                current_pool = &m_global.m_pools.back();
            }
            continue;
        }

        size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        std::string key = Trim(line.substr(0, eq));
        std::string val = Trim(line.substr(eq + 1));

        if (in_global) {
            ApplyGlobal(key, val);
        } else if (current_pool) {
            ApplyPool(*current_pool, key, val);
        }
    }

    if (m_global.m_pools.empty()) {
        m_global.m_pools.emplace_back();
    }
    return true;
}

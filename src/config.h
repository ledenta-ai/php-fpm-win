#pragma once
#include <winsock2.h>
#include <windows.h>
#include <string>
#include <vector>
#include <map>

enum class PmStrategy { Static, Dynamic, OnDemand };

struct PoolConfig {
    std::string m_name             = "www";
    std::string m_listen_address   = "127.0.0.1";
    int         m_listen_port      = 9000;
    int         m_listen_backlog   = SOMAXCONN;
    std::string m_allowed_clients;
    PmStrategy  m_pm               = PmStrategy::Dynamic;
    int         m_pm_max_children  = 5;
    int         m_pm_start_servers = 2;
    int         m_pm_min_spare_servers = 1;
    int         m_pm_max_spare_servers = 3;
    int         m_pm_max_requests  = 0;
    int         m_pm_process_idle_timeout = 10;
    std::string m_php_cgi_path     = "php-cgi.exe";
    std::string m_chdir;
    std::string m_slowlog_path;
    int         m_request_slowlog_timeout   = 0;
    int         m_request_terminate_timeout = 0;
    int         m_connect_timeout           = 0;
    std::map<std::string, std::string> m_php_values;
    std::map<std::string, std::string> m_php_admin_values;
    std::map<std::string, std::string> m_env_vars;
};

struct GlobalConfig {
    std::string m_pid_file   = "php-fpm.pid";
    std::string m_error_log  = "stderr";
    std::string m_log_level  = "notice";
    bool        m_daemonize  = false;
    int         m_emergency_restart_threshold = 0;
    int         m_emergency_restart_interval  = 0;
    int         m_process_control_timeout     = 0;
    int         m_process_max_children        = 0;
    std::vector<PoolConfig> m_pools;
};

class Config {
public:
    static Config& Instance() { static Config inst; return inst; }

    bool Load(const std::string& path);

    const GlobalConfig& Global()    const { return m_global; }
    const std::string&  LastError() const { return m_last_error; }
    const PoolConfig&   FirstPool() const { return m_global.m_pools[0]; }

private:
    Config() = default;

    static std::string Trim(const std::string& s);
    static std::string StripComment(const std::string& s);
    void ApplyGlobal(const std::string& key, const std::string& val);
    void ApplyPool(PoolConfig& pool, const std::string& key, const std::string& val);

    GlobalConfig m_global;
    std::string  m_last_error;
};

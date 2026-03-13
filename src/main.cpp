// php-fpm-win  - FastCGI Process Manager for Windows
// Runs as a normal console application or as a registered Windows Service.

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iostream>
#include <string>
#include <memory>
#include <filesystem>
#include <atomic>

#include "config.h"
#include "logger.h"
#include "server.h"
#include "status-server.h"
#include "service.h"

#pragma comment(lib, "Ws2_32.lib")

static const char* k_version = "1.0.0";
static const char* k_banner  =
    "php-fpm-win 1.0.0 (FastCGI Process Manager for Windows)\n"
    "Compatible with php-fpm 8.x API\n";

static std::atomic<bool> g_shutdown{ false };
static Server*            g_server  = nullptr;

static void DoStop() {
    g_shutdown.store(true);
    if (g_server) {
        g_server->Stop();
    }
}

static BOOL WINAPI ConsoleHandler(DWORD signal) {
    if (signal == CTRL_C_EVENT    ||
        signal == CTRL_BREAK_EVENT ||
        signal == CTRL_CLOSE_EVENT) {
        LOG_NOTICE("Caught shutdown signal - stopping server...");
        DoStop();
        return TRUE;
    }
    return FALSE;
}

struct Options {
    std::string m_config_path;
    std::string m_override_listen;
    std::string m_override_php_cgi;
    std::string m_service_name = WindowsService::kDefaultName;
    bool        m_test_only    = false;
    bool        m_no_status    = false;
    bool        m_auto_start   = false;
    int         m_admin_port   = -1;
    bool        m_do_install   = false;
    bool        m_do_uninstall = false;
    bool        m_do_start     = false;
    bool        m_do_stop      = false;
};

static void PrintHelp(const char* exe) {
    std::cout <<
        "Usage: " << exe << " [options]\n\n"
        "Server options:\n"
        "  -c <path>              Path to php-fpm.conf\n"
        "  -p <addr:port>         Override listen address:port\n"
        "  --php-cgi <path>       Path to php-cgi.exe\n"
        "  -t                     Test configuration and exit\n"
        "  -v, --version          Print version and exit\n"
        "  -h, --help             Print this help and exit\n"
        "  --no-status            Disable the status/admin server\n"
        "  --admin-port <N>       Admin port (default: listen_port + 1000)\n"
        "\n"
        "Windows Service management (requires Administrator):\n"
        "  --install              Install as a Windows Service\n"
        "  --uninstall            Remove the Windows Service\n"
        "  --start                Start the installed service\n"
        "  --stop                 Stop the running service\n"
        "  --service-name <n>     Service name (default: php-fpm-win)\n"
        "  --auto-start           Set start type to Automatic (with --install)\n"
        "\n"
        "Examples:\n"
        "  php-fpm-win.exe\n"
        "  php-fpm-win.exe -c C:\\php\\php-fpm.conf\n"
        "  php-fpm-win.exe --install -c C:\\php\\php-fpm.conf --auto-start\n"
        "  php-fpm-win.exe --uninstall\n";
}

static std::string ExeDirectory() {
    char buf[MAX_PATH];
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    return std::filesystem::path(buf).parent_path().string();
}

static std::string ExeFullPath() {
    char buf[MAX_PATH];
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    return buf;
}

static bool InitWinsock() {
    WSADATA wsa{};
    int rc = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (rc != 0) {
        std::cerr << "WSAStartup failed: " << rc << "\n";
        return false;
    }
    return true;
}

static void ConfigureLogger(const GlobalConfig& g) {
    Logger::Instance().SetLogFile(g.m_error_log);
    const auto& lvl = g.m_log_level;
    if (lvl == "debug") {
        Logger::Instance().SetLevel(LogLevel::Debug);
    } else if (lvl == "info") {
        Logger::Instance().SetLevel(LogLevel::Info);
    } else if (lvl == "notice") {
        Logger::Instance().SetLevel(LogLevel::Notice);
    } else if (lvl == "warning") {
        Logger::Instance().SetLevel(LogLevel::Warning);
    } else if (lvl == "error") {
        Logger::Instance().SetLevel(LogLevel::Error);
    } else if (lvl == "critical") {
        Logger::Instance().SetLevel(LogLevel::Critical);
    } else if (lvl == "alert") {
        Logger::Instance().SetLevel(LogLevel::Alert);
    } else if (lvl == "emergency") {
        Logger::Instance().SetLevel(LogLevel::Emergency);
    }
}

static bool ParseArgs(int argc, char* argv[], Options& o) {
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];

        auto next = [&](const char* name) -> std::string {
            if (i + 1 >= argc) {
                std::cerr << name << " requires an argument\n";
                return {};
            }
            return argv[++i];
        };

        if (arg == "-v" || arg == "--version") {
            std::cout << k_banner;
            exit(0);
        } else if (arg == "-h" || arg == "--help") {
            PrintHelp(argv[0]);
            exit(0);
        } else if (arg == "-t") {
            o.m_test_only = true;
        } else if (arg == "--no-status") {
            o.m_no_status = true;
        } else if (arg == "--auto-start") {
            o.m_auto_start = true;
        } else if (arg == "--install") {
            o.m_do_install = true;
        } else if (arg == "--uninstall") {
            o.m_do_uninstall = true;
        } else if (arg == "--start") {
            o.m_do_start = true;
        } else if (arg == "--stop") {
            o.m_do_stop = true;
        } else if (arg == "-c") {
            o.m_config_path = next("-c");
            if (o.m_config_path.empty()) {
                return false;
            }
        } else if (arg == "-p") {
            o.m_override_listen = next("-p");
            if (o.m_override_listen.empty()) {
                return false;
            }
        } else if (arg == "--php-cgi") {
            o.m_override_php_cgi = next("--php-cgi");
            if (o.m_override_php_cgi.empty()) {
                return false;
            }
        } else if (arg == "--admin-port") {
            std::string v = next("--admin-port");
            if (v.empty()) {
                return false;
            }
            try {
                o.m_admin_port = std::stoi(v);
            } catch (...) {
                std::cerr << "Invalid admin port\n";
                return false;
            }
        } else if (arg == "--service-name") {
            o.m_service_name = next("--service-name");
            if (o.m_service_name.empty()) {
                return false;
            }
        } else {
            std::cerr << "Unknown option: " << arg << "\n";
            return false;
        }
    }
    return true;
}

static void ApplyConfigOverrides(const Options& o) {
    auto& global = const_cast<GlobalConfig&>(Config::Instance().Global());
    if (global.m_pools.empty()) {
        return;
    }
    PoolConfig& pool = global.m_pools[0];
    if (!o.m_override_listen.empty()) {
        size_t colon = o.m_override_listen.rfind(':');
        if (colon != std::string::npos) {
            pool.m_listen_address = o.m_override_listen.substr(0, colon);
            pool.m_listen_port    = std::stoi(o.m_override_listen.substr(colon + 1));
        }
    }
    if (!o.m_override_php_cgi.empty()) {
        pool.m_php_cgi_path = o.m_override_php_cgi;
    }
}

static void RunServer(const Options& o) {
    if (!InitWinsock()) {
        return;
    }

    auto& cfg = Config::Instance();
    ConfigureLogger(cfg.Global());

    if (cfg.Global().m_pools.empty()) {
        LOG_ERROR("No pools defined in configuration.");
        WSACleanup();
        return;
    }

    const PoolConfig& pool_cfg = cfg.Global().m_pools[0];

    LOG_NOTICE("Starting pool [", pool_cfg.m_name, "]  ",
               pool_cfg.m_listen_address, ":", pool_cfg.m_listen_port);
    LOG_INFO("  php-cgi:      ", pool_cfg.m_php_cgi_path);
    LOG_INFO("  pm:           ",
             pool_cfg.m_pm == PmStrategy::Static  ? "static"  :
             pool_cfg.m_pm == PmStrategy::Dynamic ? "dynamic" : "ondemand");
    LOG_INFO("  max_children: ", pool_cfg.m_pm_max_children);

    if (GetFileAttributesA(pool_cfg.m_php_cgi_path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        LOG_WARN("php-cgi.exe not found at '", pool_cfg.m_php_cgi_path,
                 "' - requests will fail until it exists");
    }

    Server server(pool_cfg);
    g_server = &server;

    if (!server.Start()) {
        LOG_ERROR("Failed to start server.");
        WSACleanup();
        g_server = nullptr;
        return;
    }

    std::unique_ptr<StatusServer> status_srv;
    if (!o.m_no_status) {
        int admin_port = (o.m_admin_port > 0) ? o.m_admin_port : (pool_cfg.m_listen_port + 1000);
        static ProcessPool status_pool(pool_cfg);
        status_srv = std::make_unique<StatusServer>(pool_cfg, status_pool, admin_port);
        if (status_srv->Start()) {
            status_srv->RunAsync();
            LOG_INFO("Status: http://127.0.0.1:", admin_port, "/status");
            LOG_INFO("Ping:   http://127.0.0.1:", admin_port, "/ping");
        } else {
            LOG_WARN("Failed to start status server on port ", admin_port);
            status_srv.reset();
        }
    }

    LOG_NOTICE("php-fpm-win ready.");
    server.Run();

    LOG_NOTICE("Shutting down...");
    if (status_srv) {
        status_srv->Stop();
    }
    WSACleanup();
    g_server = nullptr;
    LOG_NOTICE("php-fpm-win stopped.");
}

int main(int argc, char* argv[]) {
    Options o;
    if (!ParseArgs(argc, argv, o)) {
        PrintHelp(argv[0]);
        return 1;
    }

    if (o.m_config_path.empty()) {
        o.m_config_path = ExeDirectory() + "\\php-fpm.conf";
    }

    if (o.m_do_install) {
        std::string args = "-c \"" + o.m_config_path + "\"";
        if (!o.m_override_listen.empty()) {
            args += " -p " + o.m_override_listen;
        }
        if (!o.m_override_php_cgi.empty()) {
            args += " --php-cgi \"" + o.m_override_php_cgi + "\"";
        }
        if (o.m_no_status) {
            args += " --no-status";
        }
        if (o.m_admin_port > 0) {
            args += " --admin-port " + std::to_string(o.m_admin_port);
        }

        WindowsService::InstallOptions io;
        io.m_service_name = o.m_service_name;
        io.m_display_name = "PHP FastCGI Process Manager (" + o.m_service_name + ")";
        io.m_exe_args     = args;
        io.m_auto_start   = o.m_auto_start;

        std::string err;
        if (WindowsService::Install(io, err)) {
            std::cout << "[OK] Service '" << o.m_service_name << "' installed.\n"
                      << "     ImagePath: \"" << ExeFullPath() << "\" " << args << "\n"
                      << "     Start type: " << (o.m_auto_start ? "Automatic" : "Manual") << "\n";
            return 0;
        }
        std::cerr << "[ERROR] " << err << "\n";
        return 1;
    }

    if (o.m_do_uninstall) {
        std::string err;
        if (WindowsService::Uninstall(o.m_service_name, err)) {
            std::cout << "[OK] Service '" << o.m_service_name << "' removed.\n";
            return 0;
        }
        std::cerr << "[ERROR] " << err << "\n";
        return 1;
    }

    if (o.m_do_start) {
        std::string err;
        if (WindowsService::Start(o.m_service_name, err)) {
            std::cout << "[OK] Service '" << o.m_service_name << "' started.\n";
            return 0;
        }
        std::cerr << "[ERROR] " << err << "\n";
        return 1;
    }

    if (o.m_do_stop) {
        std::string err;
        if (WindowsService::Stop(o.m_service_name, err)) {
            std::cout << "[OK] Service '" << o.m_service_name << "' stopped.\n";
            return 0;
        }
        std::cerr << "[ERROR] " << err << "\n";
        return 1;
    }

    auto& cfg = Config::Instance();
    if (o.m_test_only) {
        if (!cfg.Load(o.m_config_path)) {
            std::cerr << "[ERROR] " << cfg.LastError() << "\n";
            return 1;
        }
        std::cout << "[OK] Configuration file " << o.m_config_path << " is valid\n"
                  << "     Pools: " << cfg.Global().m_pools.size() << "\n";
        for (const auto& p : cfg.Global().m_pools) {
            std::cout << "     [" << p.m_name << "] listen="
                      << p.m_listen_address << ":" << p.m_listen_port
                      << " php-cgi=" << p.m_php_cgi_path << "\n";
        }
        return 0;
    }

    cfg.Load(o.m_config_path);
    ApplyConfigOverrides(o);

    if (WindowsService::IsRunningAsService()) {
        bool ok = WindowsService::DispatchService(
            o.m_service_name,
            [&o]() { RunServer(o); },
            []()   { DoStop();     }
        );
        return ok ? 0 : 1;
    }

    std::cout << k_banner << "\n";
    SetConsoleCtrlHandler(ConsoleHandler, TRUE);
    RunServer(o);
    return 0;
}

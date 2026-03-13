#pragma once
#include <winsock2.h>
#include <windows.h>
#include <string>
#include <functional>

using RunCallback  = std::function<void()>;
using StopCallback = std::function<void()>;

class WindowsService {
public:
    static constexpr const char* kDefaultName        = "php-fpm-win";
    static constexpr const char* kDefaultDisplayName = "PHP FastCGI Process Manager";
    static constexpr const char* kDefaultDescription =
        "Provides PHP execution via FastCGI (php-cgi.exe). "
        "Compatible with nginx, Apache, and IIS.";

    static bool IsRunningAsService();

    static bool DispatchService(const std::string& service_name,
                                RunCallback on_run, StopCallback on_stop);

    struct InstallOptions {
        std::string m_service_name = kDefaultName;
        std::string m_display_name = kDefaultDisplayName;
        std::string m_description  = kDefaultDescription;
        std::string m_exe_path;
        std::string m_exe_args;
        bool        m_auto_start   = true;
    };

    static bool Install(const InstallOptions& opts, std::string& error);
    static bool Uninstall(const std::string& service_name, std::string& error);
    static bool Start(const std::string& service_name, std::string& error);
    static bool Stop(const std::string& service_name, std::string& error);

private:
    static void  WINAPI ServiceMain(DWORD argc, LPSTR* argv);
    static DWORD WINAPI ServiceCtrlHandler(DWORD control, DWORD event_type,
                                            LPVOID event_data, LPVOID context);
    static void ReportStatus(DWORD state, DWORD wait_hint = 0);

    static SERVICE_STATUS_HANDLE m_status_handle;
    static SERVICE_STATUS        m_status;
    static RunCallback           m_on_run;
    static StopCallback          m_on_stop;
    static std::string           m_service_name;
};

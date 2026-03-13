#include "service.h"
#include "logger.h"

#pragma comment(lib, "advapi32.lib")

SERVICE_STATUS_HANDLE WindowsService::m_status_handle = nullptr;
SERVICE_STATUS        WindowsService::m_status        = {};
RunCallback           WindowsService::m_on_run;
StopCallback          WindowsService::m_on_stop;
std::string           WindowsService::m_service_name;

bool WindowsService::IsRunningAsService() {
    return (GetConsoleWindow() == nullptr);
}

bool WindowsService::DispatchService(const std::string& service_name,
                                     RunCallback on_run, StopCallback on_stop) {
    m_service_name = service_name;
    m_on_run       = std::move(on_run);
    m_on_stop      = std::move(on_stop);

    SERVICE_TABLE_ENTRYA table[] = {
        { const_cast<char*>(m_service_name.c_str()), ServiceMain },
        { nullptr, nullptr }
    };

    if (!StartServiceCtrlDispatcherA(table)) {
        DWORD err = GetLastError();
        if (err == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT) {
            return false;
        }
        LOG_ERROR("StartServiceCtrlDispatcher failed: ", err);
        return false;
    }
    return true;
}

void WINAPI WindowsService::ServiceMain(DWORD /*argc*/, LPSTR* /*argv*/) {
    m_status_handle = RegisterServiceCtrlHandlerExA(
        m_service_name.c_str(), ServiceCtrlHandler, nullptr);
    if (!m_status_handle) {
        LOG_ERROR("RegisterServiceCtrlHandlerEx failed: ", GetLastError());
        return;
    }

    m_status.dwServiceType      = SERVICE_WIN32_OWN_PROCESS;
    m_status.dwCurrentState     = SERVICE_START_PENDING;
    m_status.dwControlsAccepted = 0;
    m_status.dwWin32ExitCode    = NO_ERROR;
    m_status.dwCheckPoint       = 0;
    m_status.dwWaitHint         = 3000;
    ReportStatus(SERVICE_START_PENDING, 3000);

    m_status.dwControlsAccepted = SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN;
    ReportStatus(SERVICE_RUNNING);
    LOG_NOTICE("Service started.");

    if (m_on_run) {
        m_on_run();
    }

    ReportStatus(SERVICE_STOP_PENDING, 5000);
    LOG_NOTICE("Service stopped.");
    ReportStatus(SERVICE_STOPPED);
}

DWORD WINAPI WindowsService::ServiceCtrlHandler(DWORD control, DWORD, LPVOID, LPVOID) {
    switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN: {
        LOG_NOTICE("Service stop requested by SCM.");
        ReportStatus(SERVICE_STOP_PENDING, 5000);
        if (m_on_stop) {
            m_on_stop();
        }
        return NO_ERROR;
    }
    case SERVICE_CONTROL_INTERROGATE: {
        SetServiceStatus(m_status_handle, &m_status);
        return NO_ERROR;
    }
    default: {
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
    }
}

void WindowsService::ReportStatus(DWORD state, DWORD wait_hint) {
    static DWORD check_point = 1;
    m_status.dwCurrentState = state;
    m_status.dwWaitHint     = wait_hint;
    m_status.dwCheckPoint   = (state == SERVICE_RUNNING || state == SERVICE_STOPPED)
                               ? 0 : check_point++;
    SetServiceStatus(m_status_handle, &m_status);
}

bool WindowsService::Install(const InstallOptions& opts, std::string& error) {
    std::string exe_path = opts.m_exe_path;
    if (exe_path.empty()) {
        char buf[MAX_PATH];
        GetModuleFileNameA(nullptr, buf, MAX_PATH);
        exe_path = buf;
    }

    std::string image_path = "\"" + exe_path + "\"";
    if (!opts.m_exe_args.empty()) {
        image_path += " " + opts.m_exe_args;
    }

    SC_HANDLE scm = OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CREATE_SERVICE);
    if (!scm) {
        error = "OpenSCManager failed: " + std::to_string(GetLastError()) +
                " (run as Administrator)";
        return false;
    }

    SC_HANDLE svc = CreateServiceA(
        scm, opts.m_service_name.c_str(), opts.m_display_name.c_str(),
        SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
        opts.m_auto_start ? SERVICE_AUTO_START : SERVICE_DEMAND_START,
        SERVICE_ERROR_NORMAL, image_path.c_str(),
        nullptr, nullptr, nullptr, nullptr, nullptr);

    if (!svc) {
        DWORD err = GetLastError();
        CloseServiceHandle(scm);
        if (err == ERROR_SERVICE_EXISTS) {
            error = "Service '" + opts.m_service_name + "' already exists.";
        } else {
            error = "CreateService failed: " + std::to_string(err);
        }
        return false;
    }

    SERVICE_DESCRIPTIONA desc{};
    desc.lpDescription = const_cast<char*>(opts.m_description.c_str());
    ChangeServiceConfig2A(svc, SERVICE_CONFIG_DESCRIPTION, &desc);

    SC_ACTION actions[3] = {
        { SC_ACTION_RESTART, 5000 },
        { SC_ACTION_RESTART, 5000 },
        { SC_ACTION_RESTART, 5000 }
    };
    SERVICE_FAILURE_ACTIONSA fa{};
    fa.dwResetPeriod = 86400;
    fa.cActions      = 3;
    fa.lpsaActions   = actions;
    ChangeServiceConfig2A(svc, SERVICE_CONFIG_FAILURE_ACTIONS, &fa);

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return true;
}

bool WindowsService::Uninstall(const std::string& service_name, std::string& error) {
    SC_HANDLE scm = OpenSCManagerA(nullptr, nullptr, SC_MANAGER_ALL_ACCESS);
    if (!scm) {
        error = "OpenSCManager failed: " + std::to_string(GetLastError()) +
                " (run as Administrator)";
        return false;
    }

    SC_HANDLE svc = OpenServiceA(scm, service_name.c_str(), DELETE | SERVICE_STOP);
    if (!svc) {
        CloseServiceHandle(scm);
        error = "Service '" + service_name + "' not found: " +
                std::to_string(GetLastError());
        return false;
    }

    SERVICE_STATUS ss{};
    ControlService(svc, SERVICE_CONTROL_STOP, &ss);
    Sleep(500);

    BOOL ok = DeleteService(svc);
    if (!ok) {
        error = "DeleteService failed: " + std::to_string(GetLastError());
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok != FALSE;
}

bool WindowsService::Start(const std::string& service_name, std::string& error) {
    SC_HANDLE scm = OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        error = "OpenSCManager failed: " + std::to_string(GetLastError());
        return false;
    }

    SC_HANDLE svc = OpenServiceA(scm, service_name.c_str(),
                                  SERVICE_START | SERVICE_QUERY_STATUS);
    if (!svc) {
        CloseServiceHandle(scm);
        error = "Cannot open service '" + service_name + "': " +
                std::to_string(GetLastError());
        return false;
    }

    bool ok = StartServiceA(svc, 0, nullptr) != FALSE;
    if (!ok) {
        DWORD err = GetLastError();
        if (err == ERROR_SERVICE_ALREADY_RUNNING) {
            error = "Service is already running.";
        } else {
            error = "StartService failed: " + std::to_string(err);
        }
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok;
}

bool WindowsService::Stop(const std::string& service_name, std::string& error) {
    SC_HANDLE scm = OpenSCManagerA(nullptr, nullptr, SC_MANAGER_CONNECT);
    if (!scm) {
        error = "OpenSCManager failed: " + std::to_string(GetLastError());
        return false;
    }

    SC_HANDLE svc = OpenServiceA(scm, service_name.c_str(),
                                  SERVICE_STOP | SERVICE_QUERY_STATUS);
    if (!svc) {
        CloseServiceHandle(scm);
        error = "Cannot open service '" + service_name + "': " +
                std::to_string(GetLastError());
        return false;
    }

    SERVICE_STATUS ss{};
    bool ok = ControlService(svc, SERVICE_CONTROL_STOP, &ss) != FALSE;
    if (!ok) {
        error = "ControlService(STOP) failed: " + std::to_string(GetLastError());
    }

    CloseServiceHandle(svc);
    CloseServiceHandle(scm);
    return ok;
}

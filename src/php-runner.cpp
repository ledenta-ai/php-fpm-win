#include "php-runner.h"
#include "logger.h"
#include <thread>

PhpRunner::PhpRunner(const PoolConfig& cfg) : m_cfg(cfg) {}
PhpRunner::~PhpRunner() {}

std::vector<char> PhpRunner::BuildEnvBlock(const FcgiRequest& req) const {
    std::vector<std::string> pairs;

    for (const auto& [k, v] : req.m_params) {
        pairs.push_back(k + "=" + v);
    }

    if (!m_cfg.m_php_values.empty()) {
        std::string pv;
        for (const auto& [k, v] : m_cfg.m_php_values) {
            pv += k + "=" + v + "\n";
        }
        pairs.push_back("PHP_VALUE=" + pv);
    }

    if (!m_cfg.m_php_admin_values.empty()) {
        std::string pav;
        for (const auto& [k, v] : m_cfg.m_php_admin_values) {
            pav += k + "=" + v + "\n";
        }
        pairs.push_back("PHP_ADMIN_VALUE=" + pav);
    }

    for (const auto& [k, v] : m_cfg.m_env_vars) {
        pairs.push_back(k + "=" + v);
    }

    if (req.m_params.find("GATEWAY_INTERFACE") == req.m_params.end()) {
        pairs.push_back("GATEWAY_INTERFACE=CGI/1.1");
    }
    if (req.m_params.find("REDIRECT_STATUS") == req.m_params.end()) {
        pairs.push_back("REDIRECT_STATUS=200");
    }

    std::vector<char> block;
    for (const auto& pair : pairs) {
        block.insert(block.end(), pair.begin(), pair.end());
        block.push_back('\0');
    }
    block.push_back('\0');
    return block;
}

std::string PhpRunner::BuildCommandLine() const {
    return "\"" + m_cfg.m_php_cgi_path + "\"";
}

bool PhpRunner::WritePipe(HANDLE pipe, const void* data, DWORD len) {
    const char* p = static_cast<const char*>(data);
    DWORD remaining = len;
    while (remaining > 0) {
        DWORD written = 0;
        if (!WriteFile(pipe, p, remaining, &written, nullptr)) {
            return false;
        }
        p         += written;
        remaining -= written;
    }
    return true;
}

std::vector<uint8_t> PhpRunner::DrainPipe(HANDLE pipe) {
    std::vector<uint8_t> result;
    char  buf[4096];
    DWORD read = 0;
    while (ReadFile(pipe, buf, sizeof(buf), &read, nullptr) && read > 0) {
        result.insert(result.end(), buf, buf + read);
    }
    return result;
}

PhpRunResult PhpRunner::Run(SOCKET client_socket, const FcgiRequest& req) {
    PhpRunResult result;

    SECURITY_ATTRIBUTES sa{ sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE };
    HANDLE stdin_read   = INVALID_HANDLE_VALUE;
    HANDLE stdin_write  = INVALID_HANDLE_VALUE;
    HANDLE stdout_read  = INVALID_HANDLE_VALUE;
    HANDLE stdout_write = INVALID_HANDLE_VALUE;
    HANDLE stderr_read  = INVALID_HANDLE_VALUE;
    HANDLE stderr_write = INVALID_HANDLE_VALUE;

    auto cleanup = [&]() {
        auto close_h = [](HANDLE& h) {
            if (h != INVALID_HANDLE_VALUE) {
                CloseHandle(h);
                h = INVALID_HANDLE_VALUE;
            }
        };
        close_h(stdin_read);
        close_h(stdin_write);
        close_h(stdout_read);
        close_h(stdout_write);
        close_h(stderr_read);
        close_h(stderr_write);
    };

    if (!CreatePipe(&stdin_read,  &stdin_write,  &sa, 0)     ||
        !CreatePipe(&stdout_read, &stdout_write, &sa, 65536) ||
        !CreatePipe(&stderr_read, &stderr_write, &sa, 4096)) {
        result.m_error_message = "CreatePipe failed: " + std::to_string(GetLastError());
        cleanup();
        return result;
    }

    auto no_inherit = [](HANDLE h) {
        SetHandleInformation(h, HANDLE_FLAG_INHERIT, 0);
    };
    no_inherit(stdin_write);
    no_inherit(stdout_read);
    no_inherit(stderr_read);

    STARTUPINFOA si{};
    si.cb          = sizeof(si);
    si.dwFlags     = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput   = stdin_read;
    si.hStdOutput  = stdout_write;
    si.hStdError   = stderr_write;

    auto        env_block = BuildEnvBlock(req);
    std::string cmd       = BuildCommandLine();
    const char* work_dir  = m_cfg.m_chdir.empty() ? nullptr : m_cfg.m_chdir.c_str();

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessA(nullptr, const_cast<char*>(cmd.c_str()),
                              nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                              env_block.data(), work_dir, &si, &pi);

    CloseHandle(stdin_read);
    stdin_read = INVALID_HANDLE_VALUE;
    CloseHandle(stdout_write);
    stdout_write = INVALID_HANDLE_VALUE;
    CloseHandle(stderr_write);
    stderr_write = INVALID_HANDLE_VALUE;

    if (!ok) {
        result.m_error_message = "CreateProcess failed for '" + cmd + "': " +
                                  std::to_string(GetLastError());
        cleanup();
        return result;
    }

    LOG_DEBUG("php-cgi.exe spawned, PID=", pi.dwProcessId, ", req_id=", req.m_request_id);

    if (!req.m_stdin_data.empty()) {
        if (!WritePipe(stdin_write, req.m_stdin_data.data(),
                       static_cast<DWORD>(req.m_stdin_data.size()))) {
            LOG_WARN("Failed to write stdin to php-cgi (req_id=", req.m_request_id, ")");
        }
    }
    CloseHandle(stdin_write);
    stdin_write = INVALID_HANDLE_VALUE;

    std::vector<uint8_t> stderr_buf;
    bool stdout_ok = true;

    std::thread stderr_thread([&]() {
        stderr_buf = DrainPipe(stderr_read);
    });

    {
        char  buf[8192];
        DWORD bytes_read = 0;
        while (ReadFile(stdout_read, buf, sizeof(buf), &bytes_read, nullptr) && bytes_read > 0) {
            if (!SendStdout(client_socket, req.m_request_id,
                            reinterpret_cast<const uint8_t*>(buf), bytes_read)) {
                stdout_ok = false;
                break;
            }
        }
    }

    stderr_thread.join();

    if (!stderr_buf.empty()) {
        LOG_DEBUG("php-cgi stderr (", stderr_buf.size(), " bytes), req_id=", req.m_request_id);
        SendStderr(client_socket, req.m_request_id, stderr_buf.data(), stderr_buf.size());
        auto empty_stderr = BuildEmptyRecord(FcgiType::Stderr, req.m_request_id);
        SendAll(client_socket, empty_stderr.data(), static_cast<int>(empty_stderr.size()));
    }

    DWORD wait_ms = m_cfg.m_request_terminate_timeout > 0
                    ? static_cast<DWORD>(m_cfg.m_request_terminate_timeout * 1000)
                    : INFINITE;

    if (WaitForSingleObject(pi.hProcess, wait_ms) == WAIT_TIMEOUT) {
        LOG_WARN("php-cgi timeout (req_id=", req.m_request_id,
                 "), terminating PID=", pi.dwProcessId);
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
    }

    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    result.m_exit_code = exit_code;
    result.m_success   = stdout_ok;

    LOG_DEBUG("php-cgi exited: PID=", pi.dwProcessId,
              ", exit=", exit_code, ", req_id=", req.m_request_id);

    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    cleanup();
    return result;
}

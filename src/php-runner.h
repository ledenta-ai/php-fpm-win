#pragma once
#include <winsock2.h>
#include <windows.h>
#include <string>
#include <vector>
#include "fastcgi.h"
#include "config.h"

struct PhpRunResult {
    bool        m_success       = false;
    uint32_t    m_exit_code     = 0;
    std::string m_error_message;
};

class PhpRunner {
public:
    explicit PhpRunner(const PoolConfig& cfg);
    ~PhpRunner();

    PhpRunResult Run(SOCKET client_socket, const FcgiRequest& req);

private:
    std::vector<char>    BuildEnvBlock(const FcgiRequest& req) const;
    std::string          BuildCommandLine() const;
    static bool          WritePipe(HANDLE pipe, const void* data, DWORD len);
    static std::vector<uint8_t> DrainPipe(HANDLE pipe);

    const PoolConfig& m_cfg;
};

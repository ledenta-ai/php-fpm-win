#pragma once
#include <winsock2.h>
#include <windows.h>
#include <string>
#include <atomic>
#include "process-pool.h"
#include "config.h"

class StatusServer {
public:
    StatusServer(const PoolConfig& cfg, const ProcessPool& pool, int admin_port);
    ~StatusServer();

    bool Start();
    void RunAsync();
    void Stop();

private:
    static DWORD WINAPI ThreadFunc(LPVOID param);
    void        Run();
    void        HandleClient(SOCKET client);
    std::string BuildStatusPage(bool json) const;

    const PoolConfig&  m_cfg;
    const ProcessPool& m_pool;
    int                m_admin_port;
    SOCKET             m_listen_socket = INVALID_SOCKET;
    std::atomic<bool>  m_running{ false };
    HANDLE             m_thread = nullptr;
    LARGE_INTEGER      m_start_time;
    LARGE_INTEGER      m_freq;
};

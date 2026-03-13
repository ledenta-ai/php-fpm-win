#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <string>
#include <vector>
#include <atomic>
#include <mutex>
#include <memory>
#include "config.h"
#include "process-pool.h"

class Server {
public:
    explicit Server(const PoolConfig& cfg);
    ~Server();

    bool Start();
    void Run();
    void Stop();

    bool IsRunning() const { return m_running.load(); }

private:
    void SpawnHandler(SOCKET client, const std::string& peer_addr);
    void ReapThreads();

    SOCKET                        m_listen_socket = INVALID_SOCKET;
    const PoolConfig&             m_cfg;
    std::unique_ptr<ProcessPool>  m_pool;
    std::atomic<bool>             m_running{ false };
    std::mutex                    m_threads_mutex;
    std::vector<HANDLE>           m_threads;
    int                           m_conn_count = 0;

    static const int kReapInterval = 64;
};

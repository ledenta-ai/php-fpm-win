#pragma once
#include <winsock2.h>
#include <windows.h>
#include <string>
#include "fastcgi.h"
#include "config.h"
#include "process-pool.h"

class ConnectionHandler {
public:
    ConnectionHandler(SOCKET socket, const std::string& peer_addr,
                      const PoolConfig& pool_cfg, ProcessPool& pool);
    ~ConnectionHandler();
    void Handle();

private:
    bool HandleRequest();
    bool HandleGetValues(const std::vector<uint8_t>& body);
    void SendErrorResponse(uint16_t request_id, int http_status,
                           const std::string& reason);

    SOCKET            m_socket;
    std::string       m_peer_addr;
    const PoolConfig& m_cfg;
    ProcessPool&      m_pool;
};

struct ConnThreadParam {
    SOCKET            m_socket;
    std::string       m_peer_addr;
    const PoolConfig* m_cfg;
    ProcessPool*      m_pool;
};

DWORD WINAPI ConnectionThread(LPVOID param);

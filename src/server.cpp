#include "server.h"
#include "connection-handler.h"
#include "logger.h"
#include <ws2tcpip.h>
#include <algorithm>

#pragma comment(lib, "Ws2_32.lib")

Server::Server(const PoolConfig& cfg) : m_cfg(cfg) {}

Server::~Server() {
    Stop();
    std::lock_guard<std::mutex> lk(m_threads_mutex);
    if (!m_threads.empty()) {
        WaitForMultipleObjects(static_cast<DWORD>(m_threads.size()),
                               m_threads.data(), TRUE, 10000);
        for (HANDLE h : m_threads) {
            CloseHandle(h);
        }
        m_threads.clear();
    }
}

bool Server::Start() {
    m_pool = std::make_unique<ProcessPool>(m_cfg);

    struct addrinfo hints{};
    hints.ai_family   = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags    = AI_PASSIVE;

    std::string port_str = std::to_string(m_cfg.m_listen_port);
    const char* addr     = (m_cfg.m_listen_address.empty() ||
                             m_cfg.m_listen_address == "0.0.0.0")
                            ? nullptr : m_cfg.m_listen_address.c_str();

    struct addrinfo* res = nullptr;
    int rc = getaddrinfo(addr, port_str.c_str(), &hints, &res);
    if (rc != 0) {
        LOG_ERROR("getaddrinfo failed: ", gai_strerrorA(rc));
        return false;
    }

    m_listen_socket = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (m_listen_socket == INVALID_SOCKET) {
        LOG_ERROR("socket() failed: ", WSAGetLastError());
        freeaddrinfo(res);
        return false;
    }

    int yes = 1;
    setsockopt(m_listen_socket, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&yes), sizeof(yes));

    if (bind(m_listen_socket, res->ai_addr, static_cast<int>(res->ai_addrlen)) == SOCKET_ERROR) {
        LOG_ERROR("bind() failed: ", WSAGetLastError(),
                  " on ", m_cfg.m_listen_address, ":", m_cfg.m_listen_port);
        freeaddrinfo(res);
        closesocket(m_listen_socket);
        m_listen_socket = INVALID_SOCKET;
        return false;
    }
    freeaddrinfo(res);

    if (listen(m_listen_socket, m_cfg.m_listen_backlog) == SOCKET_ERROR) {
        LOG_ERROR("listen() failed: ", WSAGetLastError());
        closesocket(m_listen_socket);
        m_listen_socket = INVALID_SOCKET;
        return false;
    }

    m_running.store(true);
    LOG_NOTICE("php-fpm-win listening on ",
               m_cfg.m_listen_address, ":", m_cfg.m_listen_port, "  pool=", m_cfg.m_name);
    return true;
}

void Server::Run() {
    if (!m_running) {
        return;
    }

    while (m_running) {
        sockaddr_storage peer_sa{};
        int peer_len = sizeof(peer_sa);
        SOCKET client = accept(m_listen_socket,
                               reinterpret_cast<sockaddr*>(&peer_sa), &peer_len);
        if (client == INVALID_SOCKET) {
            if (!m_running) {
                break;
            }
            LOG_WARN("accept() error: ", WSAGetLastError());
            Sleep(100);
            continue;
        }

        char ip_buf[INET6_ADDRSTRLEN] = {};
        if (peer_sa.ss_family == AF_INET) {
            inet_ntop(AF_INET,
                      &reinterpret_cast<sockaddr_in*>(&peer_sa)->sin_addr,
                      ip_buf, sizeof(ip_buf));
        } else {
            inet_ntop(AF_INET6,
                      &reinterpret_cast<sockaddr_in6*>(&peer_sa)->sin6_addr,
                      ip_buf, sizeof(ip_buf));
        }
        std::string peer_addr = ip_buf;

        if (!m_cfg.m_allowed_clients.empty()) {
            bool allowed = false;
            std::string list = m_cfg.m_allowed_clients + ",";
            size_t pos = 0;
            while ((pos = list.find(',')) != std::string::npos) {
                std::string ip = list.substr(0, pos);
                while (!ip.empty() && ip.front() == ' ') {
                    ip.erase(0, 1);
                }
                while (!ip.empty() && ip.back() == ' ') {
                    ip.pop_back();
                }
                if (ip == peer_addr || ip == "any") {
                    allowed = true;
                    break;
                }
                list = list.substr(pos + 1);
            }
            if (!allowed) {
                LOG_WARN("Connection from ", peer_addr, " denied by allowed_clients");
                closesocket(client);
                continue;
            }
        }

        SpawnHandler(client, peer_addr);
        if (++m_conn_count % kReapInterval == 0) {
            ReapThreads();
        }
    }
}

void Server::Stop() {
    m_running.store(false);
    if (m_listen_socket != INVALID_SOCKET) {
        closesocket(m_listen_socket);
        m_listen_socket = INVALID_SOCKET;
    }
    if (m_pool) {
        m_pool->Stop();
    }
}

void Server::SpawnHandler(SOCKET client, const std::string& peer_addr) {
    auto* param = new ConnThreadParam{ client, peer_addr, &m_cfg, m_pool.get() };
    HANDLE h_thread = CreateThread(nullptr, 0, ConnectionThread, param, 0, nullptr);
    if (h_thread == nullptr) {
        LOG_ERROR("CreateThread failed: ", GetLastError());
        closesocket(client);
        delete param;
        return;
    }
    std::lock_guard<std::mutex> lk(m_threads_mutex);
    m_threads.push_back(h_thread);
}

void Server::ReapThreads() {
    std::lock_guard<std::mutex> lk(m_threads_mutex);
    std::vector<HANDLE> live;
    for (HANDLE h : m_threads) {
        DWORD exit_code = STILL_ACTIVE;
        GetExitCodeThread(h, &exit_code);
        if (exit_code != STILL_ACTIVE) {
            CloseHandle(h);
        } else {
            live.push_back(h);
        }
    }
    m_threads = std::move(live);
}

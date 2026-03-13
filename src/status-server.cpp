#include "status-server.h"
#include "logger.h"
#include <ws2tcpip.h>
#include <sstream>

StatusServer::StatusServer(const PoolConfig& cfg, const ProcessPool& pool, int admin_port)
    : m_cfg(cfg)
    , m_pool(pool)
    , m_admin_port(admin_port)
{
    QueryPerformanceFrequency(&m_freq);
    QueryPerformanceCounter(&m_start_time);
}

StatusServer::~StatusServer() {
    Stop();
}

bool StatusServer::Start() {
    m_listen_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (m_listen_socket == INVALID_SOCKET) {
        return false;
    }

    int yes = 1;
    setsockopt(m_listen_socket, SOL_SOCKET, SO_REUSEADDR,
               reinterpret_cast<const char*>(&yes), sizeof(yes));

    sockaddr_in sa{};
    sa.sin_family      = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    sa.sin_port        = htons(static_cast<u_short>(m_admin_port));

    if (bind(m_listen_socket, reinterpret_cast<sockaddr*>(&sa), sizeof(sa)) == SOCKET_ERROR ||
        listen(m_listen_socket, 16) == SOCKET_ERROR) {
        closesocket(m_listen_socket);
        m_listen_socket = INVALID_SOCKET;
        return false;
    }

    DWORD timeout = 500;
    setsockopt(m_listen_socket, SOL_SOCKET, SO_RCVTIMEO,
               reinterpret_cast<const char*>(&timeout), sizeof(timeout));

    m_running.store(true);
    LOG_NOTICE("Status/admin server listening on 127.0.0.1:", m_admin_port);
    return true;
}

void StatusServer::RunAsync() {
    m_thread = CreateThread(nullptr, 0, ThreadFunc, this, 0, nullptr);
}

DWORD WINAPI StatusServer::ThreadFunc(LPVOID param) {
    reinterpret_cast<StatusServer*>(param)->Run();
    return 0;
}

void StatusServer::Run() {
    while (m_running) {
        sockaddr_in peer{};
        int peer_len = sizeof(peer);
        SOCKET client = accept(m_listen_socket,
                               reinterpret_cast<sockaddr*>(&peer), &peer_len);
        if (client == INVALID_SOCKET) {
            if (!m_running) {
                break;
            }
            continue;
        }
        HandleClient(client);
        closesocket(client);
    }
}

void StatusServer::Stop() {
    m_running.store(false);
    if (m_listen_socket != INVALID_SOCKET) {
        closesocket(m_listen_socket);
        m_listen_socket = INVALID_SOCKET;
    }
    if (m_thread) {
        WaitForSingleObject(m_thread, 3000);
        CloseHandle(m_thread);
        m_thread = nullptr;
    }
}

std::string StatusServer::BuildStatusPage(bool json) const {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double uptime = static_cast<double>(now.QuadPart - m_start_time.QuadPart)
                  / static_cast<double>(m_freq.QuadPart);

    const auto& s   = m_pool.Stats();
    uint64_t total   = s.m_total_requests.load();
    uint64_t active  = s.m_active_requests.load();
    uint64_t idle    = s.m_idle_slots.load();
    uint64_t max_ev  = s.m_max_active_ever.load();
    const char* pm   = m_cfg.m_pm == PmStrategy::Static  ? "static"  :
                       m_cfg.m_pm == PmStrategy::Dynamic ? "dynamic" : "ondemand";

    if (json) {
        std::ostringstream o;
        o << "{\n"
          << "  \"pool\": \""              << m_cfg.m_name          << "\",\n"
          << "  \"process manager\": \""   << pm                    << "\",\n"
          << "  \"start since\": "         << (long long)uptime     << ",\n"
          << "  \"accepted conn\": "       << total                 << ",\n"
          << "  \"listen queue\": 0,\n"
          << "  \"listen queue len\": "    << m_cfg.m_listen_backlog << ",\n"
          << "  \"idle processes\": "      << idle                  << ",\n"
          << "  \"active processes\": "    << active                << ",\n"
          << "  \"total processes\": "     << (idle + active)       << ",\n"
          << "  \"max active processes\": " << max_ev               << ",\n"
          << "  \"max children reached\": 0,\n"
          << "  \"slow requests\": 0\n"
          << "}\n";
        return o.str();
    }

    std::ostringstream o;
    o << "pool:                 " << m_cfg.m_name           << "\n"
      << "process manager:      " << pm                      << "\n"
      << "start since:          " << (long long)uptime      << "s\n"
      << "accepted conn:        " << total                   << "\n"
      << "listen queue:         0\n"
      << "listen queue len:     " << m_cfg.m_listen_backlog  << "\n"
      << "idle processes:       " << idle                    << "\n"
      << "active processes:     " << active                  << "\n"
      << "total processes:      " << (idle + active)         << "\n"
      << "max active processes: " << max_ev                  << "\n"
      << "max children reached: 0\n"
      << "slow requests:        0\n";
    return o.str();
}

void StatusServer::HandleClient(SOCKET client) {
    char buf[2048] = {};
    int  n = recv(client, buf, sizeof(buf) - 1, 0);
    if (n <= 0) {
        return;
    }

    std::string request(buf, n);
    std::string method;
    std::string path;
    {
        std::istringstream ss(request);
        ss >> method >> path;
    }

    std::string path_only = path;
    bool        json_fmt  = false;
    size_t      qpos      = path.find('?');
    if (qpos != std::string::npos) {
        path_only = path.substr(0, qpos);
        json_fmt  = path.find("json") != std::string::npos;
    }

    std::string body;
    std::string content_type;
    int         status_code = 200;

    if (path_only == "/ping") {
        body         = "pong\n";
        content_type = "text/plain";
    } else if (path_only == "/status") {
        body         = BuildStatusPage(json_fmt);
        content_type = json_fmt ? "application/json" : "text/plain";
    } else {
        body         = "404 Not Found\n";
        content_type = "text/plain";
        status_code  = 404;
    }

    std::ostringstream resp;
    resp << "HTTP/1.1 " << status_code << " "
         << (status_code == 200 ? "OK" : "Not Found") << "\r\n"
         << "Content-Type: "   << content_type << "\r\n"
         << "Content-Length: " << body.size()  << "\r\n"
         << "Connection: close\r\n\r\n"
         << body;
    std::string r = resp.str();
    send(client, r.c_str(), static_cast<int>(r.size()), 0);
}

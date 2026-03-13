#include "connection-handler.h"
#include "php-runner.h"
#include "logger.h"
#include <sstream>

DWORD WINAPI ConnectionThread(LPVOID param) {
    auto* p = reinterpret_cast<ConnThreadParam*>(param);
    ConnectionHandler h(p->m_socket, p->m_peer_addr, *p->m_cfg, *p->m_pool);
    delete p;
    h.Handle();
    return 0;
}

ConnectionHandler::ConnectionHandler(SOCKET socket, const std::string& peer_addr,
                                     const PoolConfig& cfg, ProcessPool& pool)
    : m_socket(socket)
    , m_peer_addr(peer_addr)
    , m_cfg(cfg)
    , m_pool(pool)
{}

ConnectionHandler::~ConnectionHandler() {
    closesocket(m_socket);
    LOG_DEBUG("Connection closed: peer=", m_peer_addr);
}

void ConnectionHandler::Handle() {
    LOG_DEBUG("Connection accepted: peer=", m_peer_addr);
    DWORD timeout = 30000;
    setsockopt(m_socket, SOL_SOCKET, SO_RCVTIMEO,
               reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    setsockopt(m_socket, SOL_SOCKET, SO_SNDTIMEO,
               reinterpret_cast<const char*>(&timeout), sizeof(timeout));
    bool keep_alive = true;
    while (keep_alive) {
        keep_alive = HandleRequest();
    }
}

bool ConnectionHandler::HandleRequest() {
    FcgiRequest req;
    bool        begin_seen = false;
    bool        keep_conn  = false;

    while (true) {
        FcgiHeader           hdr;
        std::vector<uint8_t> body;
        if (!ReadRecord(m_socket, hdr, body)) {
            return false;
        }

        auto     type   = static_cast<FcgiType>(hdr.m_type);
        uint16_t req_id = hdr.RequestId();

        if (req_id == 0) {
            if (type == FcgiType::GetValues) {
                return HandleGetValues(body);
            }
            auto unk = BuildUnknownType(0, hdr.m_type);
            SendAll(m_socket, unk.data(), static_cast<int>(unk.size()));
            continue;
        }

        switch (type) {
        case FcgiType::BeginRequest: {
            if (body.size() < sizeof(FcgiBeginRequestBody)) {
                return false;
            }
            auto* brb = reinterpret_cast<const FcgiBeginRequestBody*>(body.data());
            if (brb->Role() != FcgiRole::Responder) {
                auto end_rec = BuildEndRequest(req_id, 0, FcgiProtocolStatus::UnknownRole);
                SendAll(m_socket, end_rec.data(), static_cast<int>(end_rec.size()));
                return false;
            }
            if (begin_seen) {
                auto end_rec = BuildEndRequest(req_id, 0, FcgiProtocolStatus::CantMpxConn);
                SendAll(m_socket, end_rec.data(), static_cast<int>(end_rec.size()));
                continue;
            }
            req.m_request_id = req_id;
            req.m_role       = brb->Role();
            req.m_keep_conn  = brb->KeepConn();
            keep_conn        = req.m_keep_conn;
            begin_seen       = true;
            break;
        }
        case FcgiType::Params: {
            if (!begin_seen || req.m_params_complete) {
                return false;
            }
            if (body.empty()) {
                req.m_params_complete = true;
            } else {
                auto p = ParseParams(body.data(), body.size());
                req.m_params.insert(p.begin(), p.end());
            }
            break;
        }
        case FcgiType::Stdin: {
            if (!begin_seen) {
                return false;
            }
            if (body.empty()) {
                req.m_stdin_complete = true;
            } else {
                req.m_stdin_data.insert(req.m_stdin_data.end(), body.begin(), body.end());
            }
            break;
        }
        case FcgiType::AbortRequest: {
            req.m_aborted = true;
            auto end_rec = BuildEndRequest(req_id, 0, FcgiProtocolStatus::RequestComplete);
            SendAll(m_socket, end_rec.data(), static_cast<int>(end_rec.size()));
            return false;
        }
        default: {
            LOG_DEBUG("Unexpected record type=", (int)hdr.m_type, " req_id=", req_id);
            break;
        }
        }

        if (req.m_params_complete && req.m_stdin_complete) {
            break;
        }
    }

    if (!begin_seen) {
        return false;
    }

    {
        WorkerSlotGuard guard(m_pool);
        if (!guard.Acquire()) {
            SendErrorResponse(req.m_request_id, 503, "Service Unavailable");
            auto end_rec = BuildEndRequest(req.m_request_id, 1, FcgiProtocolStatus::Overloaded);
            SendAll(m_socket, end_rec.data(), static_cast<int>(end_rec.size()));
            return false;
        }

        PhpRunner runner(m_cfg);
        auto run_result = runner.Run(m_socket, req);

        if (!run_result.m_success) {
            LOG_ERROR("PhpRunner error: ", run_result.m_error_message,
                      " req_id=", req.m_request_id);
        }

        auto empty_out = BuildEmptyRecord(FcgiType::Stdout, req.m_request_id);
        SendAll(m_socket, empty_out.data(), static_cast<int>(empty_out.size()));

        auto end_rec = BuildEndRequest(req.m_request_id, run_result.m_exit_code,
                                        FcgiProtocolStatus::RequestComplete);
        SendAll(m_socket, end_rec.data(), static_cast<int>(end_rec.size()));

        LOG_INFO(m_peer_addr, " - \"",
                 req.m_params.count("REQUEST_METHOD") ? req.m_params.at("REQUEST_METHOD") : "-",
                 " ",
                 req.m_params.count("REQUEST_URI") ? req.m_params.at("REQUEST_URI") : "-",
                 "\" exit=", run_result.m_exit_code,
                 " bytes_in=", req.m_stdin_data.size());
    }

    return keep_conn;
}

bool ConnectionHandler::HandleGetValues(const std::vector<uint8_t>& body) {
    ParseParams(body.data(), body.size());
    auto resp = BuildGetValuesResult(0, m_pool.MaxChildren(), m_pool.MaxChildren());
    return SendAll(m_socket, resp.data(), static_cast<int>(resp.size()));
}

void ConnectionHandler::SendErrorResponse(uint16_t request_id, int http_status,
                                           const std::string& reason) {
    std::ostringstream body;
    body << "Status: " << http_status << " " << reason << "\r\n"
         << "Content-Type: text/plain\r\n\r\n"
         << http_status << " " << reason << "\n";
    std::string s = body.str();
    SendStdout(m_socket, request_id, reinterpret_cast<const uint8_t*>(s.data()), s.size());
    auto empty = BuildEmptyRecord(FcgiType::Stdout, request_id);
    SendAll(m_socket, empty.data(), static_cast<int>(empty.size()));
}

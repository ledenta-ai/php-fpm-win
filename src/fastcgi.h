#pragma once
#include <winsock2.h>
#include <windows.h>
#include <cstdint>
#include <string>
#include <map>
#include <vector>

//----------------------------------------------------------------------------
// FastCGI Protocol – Version 1
//----------------------------------------------------------------------------

#define FCGI_VERSION_1  1
#define FCGI_HEADER_LEN 8
#define FCGI_MAX_LENGTH 0xffff

enum class FcgiType : uint8_t {
    BeginRequest    = 1,
    AbortRequest    = 2,
    EndRequest      = 3,
    Params          = 4,
    Stdin           = 5,
    Stdout          = 6,
    Stderr          = 7,
    Data            = 8,
    GetValues       = 9,
    GetValuesResult = 10,
    UnknownType     = 11
};

enum class FcgiRole : uint16_t {
    Responder  = 1,
    Authorizer = 2,
    Filter     = 3
};

enum class FcgiProtocolStatus : uint8_t {
    RequestComplete = 0,
    CantMpxConn    = 1,
    Overloaded      = 2,
    UnknownRole     = 3
};

#define FCGI_KEEP_CONN 1

static const char* FCGI_MAX_CONNS  = "FCGI_MAX_CONNS";
static const char* FCGI_MAX_REQS   = "FCGI_MAX_REQS";
static const char* FCGI_MPXS_CONNS = "FCGI_MPXS_CONNS";

//----------------------------------------------------------------------------
// Wire structures (packed, network byte order)
//----------------------------------------------------------------------------
#pragma pack(push, 1)

struct FcgiHeader {
    uint8_t m_version        = FCGI_VERSION_1;
    uint8_t m_type           = 0;
    uint8_t m_request_id_b1  = 0;
    uint8_t m_request_id_b0  = 0;
    uint8_t m_content_len_b1 = 0;
    uint8_t m_content_len_b0 = 0;
    uint8_t m_padding_length = 0;
    uint8_t m_reserved       = 0;

    uint16_t RequestId()     const { return (uint16_t)((m_request_id_b1 << 8) | m_request_id_b0); }
    uint16_t ContentLength() const { return (uint16_t)((m_content_len_b1 << 8) | m_content_len_b0); }

    void SetRequestId(uint16_t id) {
        m_request_id_b1 = static_cast<uint8_t>(id >> 8);
        m_request_id_b0 = static_cast<uint8_t>(id & 0xFF);
    }
    void SetContentLength(uint16_t len) {
        m_content_len_b1 = static_cast<uint8_t>(len >> 8);
        m_content_len_b0 = static_cast<uint8_t>(len & 0xFF);
    }
    void SetType(FcgiType t) { m_type = static_cast<uint8_t>(t); }
};
static_assert(sizeof(FcgiHeader) == 8, "FcgiHeader must be 8 bytes");

struct FcgiBeginRequestBody {
    uint8_t m_role_b1   = 0;
    uint8_t m_role_b0   = 1;
    uint8_t m_flags     = 0;
    uint8_t m_reserved[5] = {};

    FcgiRole Role()     const { return static_cast<FcgiRole>((m_role_b1 << 8) | m_role_b0); }
    bool     KeepConn() const { return (m_flags & FCGI_KEEP_CONN) != 0; }
};
static_assert(sizeof(FcgiBeginRequestBody) == 8, "FcgiBeginRequestBody must be 8 bytes");

struct FcgiEndRequestBody {
    uint8_t m_app_status_b3  = 0;
    uint8_t m_app_status_b2  = 0;
    uint8_t m_app_status_b1  = 0;
    uint8_t m_app_status_b0  = 0;
    uint8_t m_protocol_status = 0;
    uint8_t m_reserved[3]    = {};

    void SetAppStatus(uint32_t s) {
        m_app_status_b3 = static_cast<uint8_t>(s >> 24);
        m_app_status_b2 = static_cast<uint8_t>(s >> 16);
        m_app_status_b1 = static_cast<uint8_t>(s >>  8);
        m_app_status_b0 = static_cast<uint8_t>(s & 0xFF);
    }
    void SetProtocolStatus(FcgiProtocolStatus ps) {
        m_protocol_status = static_cast<uint8_t>(ps);
    }
};
static_assert(sizeof(FcgiEndRequestBody) == 8, "FcgiEndRequestBody must be 8 bytes");

struct FcgiUnknownTypeBody {
    uint8_t m_type        = 0;
    uint8_t m_reserved[7] = {};
};

#pragma pack(pop)

//----------------------------------------------------------------------------
// Parsed request state
//----------------------------------------------------------------------------
struct FcgiRequest {
    uint16_t                           m_request_id      = 0;
    FcgiRole                           m_role            = FcgiRole::Responder;
    bool                               m_keep_conn       = false;
    std::map<std::string, std::string> m_params;
    std::vector<uint8_t>               m_stdin_data;
    bool                               m_params_complete = false;
    bool                               m_stdin_complete  = false;
    bool                               m_aborted         = false;
};

//----------------------------------------------------------------------------
// Protocol helpers
//----------------------------------------------------------------------------
bool RecvAll(SOCKET s, void* buf, int len);
bool SendAll(SOCKET s, const void* buf, int len);
bool ReadRecord(SOCKET s, FcgiHeader& hdr, std::vector<uint8_t>& body);

std::map<std::string, std::string> ParseParams(const uint8_t* data, size_t len);

std::vector<uint8_t> BuildRecord(FcgiType type, uint16_t request_id,
                                  const uint8_t* data, size_t data_len);

inline std::vector<uint8_t> BuildRecord(FcgiType type, uint16_t request_id,
                                         const std::vector<uint8_t>& data) {
    return BuildRecord(type, request_id,
                       data.empty() ? nullptr : data.data(), data.size());
}

inline std::vector<uint8_t> BuildEmptyRecord(FcgiType type, uint16_t request_id) {
    return BuildRecord(type, request_id, nullptr, 0);
}

std::vector<uint8_t> BuildEndRequest(uint16_t request_id, uint32_t app_status,
                                      FcgiProtocolStatus ps);
std::vector<uint8_t> BuildUnknownType(uint16_t request_id, uint8_t unknown_type);
std::vector<uint8_t> BuildGetValuesResult(uint16_t request_id, int max_conns, int max_reqs);

bool SendStdout(SOCKET s, uint16_t request_id, const uint8_t* data, size_t len);
bool SendStderr(SOCKET s, uint16_t request_id, const uint8_t* data, size_t len);

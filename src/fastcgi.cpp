#include "fastcgi.h"
#include <algorithm>
#include <cstring>

bool RecvAll(SOCKET s, void* buf, int len) {
    char* p = static_cast<char*>(buf);
    int remaining = len;
    while (remaining > 0) {
        int r = recv(s, p, remaining, 0);
        if (r <= 0) {
            return false;
        }
        p += r;
        remaining -= r;
    }
    return true;
}

bool SendAll(SOCKET s, const void* buf, int len) {
    const char* p = static_cast<const char*>(buf);
    int remaining = len;
    while (remaining > 0) {
        int r = send(s, p, remaining, 0);
        if (r == SOCKET_ERROR) {
            return false;
        }
        p += r;
        remaining -= r;
    }
    return true;
}

bool ReadRecord(SOCKET s, FcgiHeader& hdr, std::vector<uint8_t>& body) {
    if (!RecvAll(s, &hdr, sizeof(FcgiHeader))) {
        return false;
    }
    uint16_t content_len = hdr.ContentLength();
    uint8_t  padding_len = hdr.m_padding_length;
    body.resize(content_len);
    if (content_len > 0 && !RecvAll(s, body.data(), content_len)) {
        return false;
    }
    if (padding_len > 0) {
        uint8_t pad[255];
        if (!RecvAll(s, pad, padding_len)) {
            return false;
        }
    }
    return true;
}

static uint32_t ReadLength(const uint8_t*& p, const uint8_t* end) {
    if (p >= end) {
        return 0;
    }
    if ((*p & 0x80) == 0) {
        return *p++;
    }
    if (p + 4 > end) {
        p = end;
        return 0;
    }
    uint32_t len = ((*p & 0x7f) << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
    p += 4;
    return len;
}

std::map<std::string, std::string> ParseParams(const uint8_t* data, size_t len) {
    std::map<std::string, std::string> result;
    const uint8_t* p   = data;
    const uint8_t* end = data + len;
    while (p < end) {
        uint32_t name_len  = ReadLength(p, end);
        uint32_t value_len = ReadLength(p, end);
        if (p + name_len + value_len > end) {
            break;
        }
        std::string name(reinterpret_cast<const char*>(p), name_len);
        p += name_len;
        std::string value(reinterpret_cast<const char*>(p), value_len);
        p += value_len;
        result[name] = value;
    }
    return result;
}

std::vector<uint8_t> BuildRecord(FcgiType type, uint16_t request_id,
                                  const uint8_t* data, size_t data_len) {
    uint8_t padding = (data_len % 8 != 0) ? static_cast<uint8_t>(8 - (data_len % 8)) : 0;
    std::vector<uint8_t> rec(FCGI_HEADER_LEN + data_len + padding);
    FcgiHeader* hdr = reinterpret_cast<FcgiHeader*>(rec.data());
    hdr->m_version = FCGI_VERSION_1;
    hdr->SetType(type);
    hdr->SetRequestId(request_id);
    hdr->SetContentLength(static_cast<uint16_t>(data_len));
    hdr->m_padding_length = padding;
    hdr->m_reserved       = 0;
    if (data && data_len > 0) {
        std::memcpy(rec.data() + FCGI_HEADER_LEN, data, data_len);
    }
    return rec;
}

std::vector<uint8_t> BuildEndRequest(uint16_t request_id, uint32_t app_status,
                                      FcgiProtocolStatus ps) {
    FcgiEndRequestBody body{};
    body.SetAppStatus(app_status);
    body.SetProtocolStatus(ps);
    return BuildRecord(FcgiType::EndRequest, request_id,
                       reinterpret_cast<const uint8_t*>(&body), sizeof(body));
}

std::vector<uint8_t> BuildUnknownType(uint16_t request_id, uint8_t unknown_type) {
    FcgiUnknownTypeBody body{};
    body.m_type = unknown_type;
    return BuildRecord(FcgiType::UnknownType, request_id,
                       reinterpret_cast<const uint8_t*>(&body), sizeof(body));
}

static void EncodeNV(std::vector<uint8_t>& out,
                     const std::string& name, const std::string& value) {
    auto enc_len = [&](size_t len) {
        if (len < 128) {
            out.push_back(static_cast<uint8_t>(len));
        } else {
            out.push_back(static_cast<uint8_t>((len >> 24) | 0x80));
            out.push_back(static_cast<uint8_t>(len >> 16));
            out.push_back(static_cast<uint8_t>(len >>  8));
            out.push_back(static_cast<uint8_t>(len & 0xFF));
        }
    };
    enc_len(name.size());
    enc_len(value.size());
    out.insert(out.end(), name.begin(),  name.end());
    out.insert(out.end(), value.begin(), value.end());
}

std::vector<uint8_t> BuildGetValuesResult(uint16_t request_id, int max_conns, int max_reqs) {
    std::vector<uint8_t> body;
    EncodeNV(body, FCGI_MAX_CONNS,  std::to_string(max_conns));
    EncodeNV(body, FCGI_MAX_REQS,   std::to_string(max_reqs));
    EncodeNV(body, FCGI_MPXS_CONNS, "0");
    return BuildRecord(FcgiType::GetValuesResult, request_id, body.data(), body.size());
}

static bool SendChunked(SOCKET s, FcgiType type, uint16_t request_id,
                         const uint8_t* data, size_t len) {
    size_t offset = 0;
    do {
        size_t chunk = std::min<size_t>(FCGI_MAX_LENGTH, len - offset);
        auto rec = BuildRecord(type, request_id, data + offset, chunk);
        if (!SendAll(s, rec.data(), static_cast<int>(rec.size()))) {
            return false;
        }
        offset += chunk;
    } while (offset < len);
    return true;
}

bool SendStdout(SOCKET s, uint16_t request_id, const uint8_t* data, size_t len) {
    if (len == 0) {
        return true;
    }
    return SendChunked(s, FcgiType::Stdout, request_id, data, len);
}

bool SendStderr(SOCKET s, uint16_t request_id, const uint8_t* data, size_t len) {
    if (len == 0) {
        return true;
    }
    return SendChunked(s, FcgiType::Stderr, request_id, data, len);
}

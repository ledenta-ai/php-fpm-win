#pragma once
#include <winsock2.h>
#include <windows.h>
#include <string>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include "config.h"

struct WorkerStats {
    std::atomic<uint64_t> m_total_requests  { 0 };
    std::atomic<uint64_t> m_active_requests { 0 };
    std::atomic<uint64_t> m_idle_slots      { 0 };
    std::atomic<uint64_t> m_max_active_ever { 0 };
};

class ProcessPool {
public:
    explicit ProcessPool(const PoolConfig& cfg);
    ~ProcessPool();

    ProcessPool(const ProcessPool&)            = delete;
    ProcessPool& operator=(const ProcessPool&) = delete;

    bool Acquire();
    void Release();
    void Stop();

    const WorkerStats& Stats()       const { return m_stats; }
    int                MaxChildren() const { return m_max_children; }
    const std::string& PhpCgiPath()  const { return m_php_cgi_path; }

private:
    int                     m_max_children;
    int                     m_available;
    std::string             m_php_cgi_path;
    std::mutex              m_mutex;
    std::condition_variable m_cv;
    bool                    m_stopped = false;
    WorkerStats             m_stats;
};

class WorkerSlotGuard {
public:
    explicit WorkerSlotGuard(ProcessPool& pool) : m_pool(pool), m_held(false) {}
    ~WorkerSlotGuard() { if (m_held) m_pool.Release(); }
    bool Acquire() { m_held = m_pool.Acquire(); return m_held; }
private:
    ProcessPool& m_pool;
    bool         m_held;
};

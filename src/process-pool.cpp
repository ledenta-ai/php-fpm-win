#include "process-pool.h"
#include "logger.h"

ProcessPool::ProcessPool(const PoolConfig& cfg)
    : m_max_children(cfg.m_pm_max_children)
    , m_available(cfg.m_pm_max_children)
    , m_php_cgi_path(cfg.m_php_cgi_path)
{
    m_stats.m_idle_slots.store(cfg.m_pm_max_children);
    LOG_NOTICE("ProcessPool[", cfg.m_name, "] created: pm=",
               cfg.m_pm == PmStrategy::Static   ? "static"  :
               cfg.m_pm == PmStrategy::Dynamic  ? "dynamic" : "ondemand",
               ", max_children=", cfg.m_pm_max_children);
}

ProcessPool::~ProcessPool() {
    Stop();
}

bool ProcessPool::Acquire() {
    std::unique_lock<std::mutex> lk(m_mutex);
    m_cv.wait(lk, [this]{ return m_stopped || m_available > 0; });
    if (m_stopped) {
        return false;
    }
    --m_available;
    uint64_t active = ++m_stats.m_active_requests;
    --m_stats.m_idle_slots;
    ++m_stats.m_total_requests;
    uint64_t prev = m_stats.m_max_active_ever.load();
    while (active > prev && !m_stats.m_max_active_ever.compare_exchange_weak(prev, active)) {}
    LOG_DEBUG("Worker slot acquired: active=", active, ", idle=", m_available);
    return true;
}

void ProcessPool::Release() {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        ++m_available;
        --m_stats.m_active_requests;
        ++m_stats.m_idle_slots;
    }
    m_cv.notify_one();
    LOG_DEBUG("Worker slot released: idle=", m_available);
}

void ProcessPool::Stop() {
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_stopped = true;
    }
    m_cv.notify_all();
}

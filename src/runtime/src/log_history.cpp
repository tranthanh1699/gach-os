/**
 * @file    log_history.cpp
 * @brief   Ring buffer lịch sử log.
 */
#include "log_history.hpp"

#include <cstring>

#include "osal/osal.hpp"

namespace runtime {
namespace log_history {

namespace {
char s_ring[CAPACITY];
uint32_t s_total = 0U;

constexpr uint32_t PERSIST_MAGIC = 0x474C4F47U; /**< "GLOG" */
constexpr uint32_t PERSIST_CHECK_SALT = 0xA5A5A5A5U;

/** @brief Đầu vùng noinit: nhận biết dữ liệu còn hợp lệ sau reset (rác lúc cấp nguồn -> không khớp). */
struct PersistHeader {
    uint32_t magic;
    uint32_t total;
    uint32_t check; /**< magic ^ total ^ salt */
};

PersistHeader* s_p_persist_header = nullptr;
char* s_p_persist_ring = nullptr;
size_t s_persist_capacity = 0U;
char s_previous[CAPACITY];
size_t s_previous_len = 0U;

void persist_append_locked(const char* p_text, size_t len)
{
    if (s_p_persist_header == nullptr) {
        return;
    }
    if (len > s_persist_capacity) {
        p_text += len - s_persist_capacity;
        len = s_persist_capacity;
    }
    PersistHeader& header = *s_p_persist_header;
    const size_t start = header.total % s_persist_capacity;
    const size_t first = ((s_persist_capacity - start) < len) ? (s_persist_capacity - start) : len;
    std::memcpy(&s_p_persist_ring[start], p_text, first);
    std::memcpy(&s_p_persist_ring[0], &p_text[first], len - first);
    header.total += static_cast<uint32_t>(len);
    header.check = header.magic ^ header.total ^ PERSIST_CHECK_SALT;
}

osal::Mutex& lock()
{
    static osal::Mutex s_mutex; // Tạo khi log lần đầu (sau khi RTOS chạy), không phụ thuộc thứ tự khởi tạo tĩnh.
    return s_mutex;
}

uint32_t oldest_locked()
{
    return (s_total > CAPACITY) ? (s_total - static_cast<uint32_t>(CAPACITY)) : 0U;
}
} // namespace

void append(const char* p_text, size_t len)
{
    if ((p_text == nullptr) || (len == 0U)) {
        return;
    }
    if (len > CAPACITY) {
        p_text += len - CAPACITY; // Chỉ phần cuối vừa bộ đệm.
        len = CAPACITY;
    }
    osal::LockGuard guard(lock());
    const size_t start = s_total % CAPACITY;
    const size_t first = ((CAPACITY - start) < len) ? (CAPACITY - start) : len;
    std::memcpy(&s_ring[start], p_text, first);
    std::memcpy(&s_ring[0], &p_text[first], len - first);
    s_total += static_cast<uint32_t>(len);
    persist_append_locked(p_text, len);
}

void set_persist(char* p_buf, size_t capacity)
{
    if ((p_buf == nullptr) || (capacity <= sizeof(PersistHeader)) ||
        ((reinterpret_cast<uintptr_t>(p_buf) % alignof(PersistHeader)) != 0U)) {
        return;
    }
    osal::LockGuard guard(lock());
    auto* const p_header = reinterpret_cast<PersistHeader*>(p_buf);
    char* const p_ring = &p_buf[sizeof(PersistHeader)];
    const size_t ring_capacity = capacity - sizeof(PersistHeader);
    const bool is_valid = (p_header->magic == PERSIST_MAGIC) &&
                          (p_header->check == (p_header->magic ^ p_header->total ^ PERSIST_CHECK_SALT));
    s_previous_len = 0U;
    if (is_valid && (p_header->total > 0U)) {
        size_t count = (p_header->total < ring_capacity) ? p_header->total : ring_capacity;
        count = (count < CAPACITY) ? count : CAPACITY;
        const uint32_t oldest = p_header->total - static_cast<uint32_t>(count);
        const size_t start = oldest % ring_capacity;
        const size_t first = ((ring_capacity - start) < count) ? (ring_capacity - start) : count;
        std::memcpy(&s_previous[0], &p_ring[start], first);
        std::memcpy(&s_previous[first], &p_ring[0], count - first);
        s_previous_len = count;
    }
    p_header->magic = PERSIST_MAGIC;
    p_header->total = 0U;
    p_header->check = PERSIST_MAGIC ^ PERSIST_CHECK_SALT;
    s_p_persist_ring = p_ring;
    s_persist_capacity = ring_capacity;
    s_p_persist_header = p_header;
    persist_append_locked(s_ring, (s_total < CAPACITY) ? s_total : 0U); // Log đã có trước khi gắn (nếu chưa quay vòng).
}

const char* previous(size_t& len)
{
    len = s_previous_len;
    return (s_previous_len > 0U) ? s_previous : nullptr;
}

uint32_t total()
{
    osal::LockGuard guard(lock());
    return s_total;
}

size_t read(uint32_t& pos, char* p_out, size_t max_len)
{
    osal::LockGuard guard(lock());
    if (pos < oldest_locked()) {
        pos = oldest_locked();
    }
    const size_t available = s_total - pos;
    const size_t count = (available < max_len) ? available : max_len;
    const size_t start = pos % CAPACITY;
    const size_t first = ((CAPACITY - start) < count) ? (CAPACITY - start) : count;
    std::memcpy(p_out, &s_ring[start], first);
    std::memcpy(&p_out[first], &s_ring[0], count - first);
    pos += static_cast<uint32_t>(count);
    return count;
}

} // namespace log_history
} // namespace runtime

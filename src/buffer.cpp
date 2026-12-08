#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>

#include "async_logger/message.hpp"
#include "async_logger/buffer.hpp"

namespace async_logger {

Buffer::Buffer(std::size_t min_capacity)
    : slots_(rounded_capacity(min_capacity)), mask_(slots_.size() - 1) {}

void Buffer::put(Message&& msg) noexcept {
    assert(msg.queue_number - next_ < slots_.size() &&
           "Buffer::put: message queue_number is outside the active window [next_, next_ + capacity)");
    std::optional<Message>& slot = slots_[index_of(msg.queue_number)];
    assert(!slot.has_value() &&
           "Buffer::put: target slot is already occupied (duplicate queue_number or capacity invariant violated)");
    slot.emplace(std::move(msg));
    ++pending_;
}

std::optional<Message> Buffer::take_next() noexcept {
    std::optional<Message>& slot = slots_[index_of(next_)];
    if (!slot.has_value()) {
        return std::nullopt;
    }
    // Внутри окна слот однозначно соответствует next_
    assert(slot->queue_number == next_ &&
           "Buffer::take_next: slot holds a message with unexpected queue_number");
    std::optional<Message> result = std::move(slot);
    // Перемещённый optional остаётся "занятым" (с пустым значением)
    slot.reset();
    ++next_;
    --pending_;
    return result;
}

std::size_t Buffer::rounded_capacity(std::size_t min_capacity) {
    if (min_capacity == 0) {
        throw std::invalid_argument("Buffer: capacity must be greater than zero");
    }
    if (min_capacity > kMaxCapacity) {
        throw std::invalid_argument("Buffer: capacity is too large");
    }
    return std::bit_ceil(min_capacity);
}

std::size_t Buffer::index_of(std::uint64_t seq) const noexcept {
    return static_cast<std::size_t>(seq & mask_);
}

}  // namespace async_logger
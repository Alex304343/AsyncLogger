#include <string>
#include <utility>
#include <cstdint>

#include "async_logger/queue.hpp"
#include "async_logger/message.hpp"
#include "async_logger/log.hpp"

namespace async_logger {

template <typename T>
bool Queue<T>::push(T&& value) {
    {
        std::lock_guard lock(mutex_);
        if (stopped_) {
            return false;
        }
        q_.push_back(std::move(value));
    }

    cv_.notify_one();
    return true;
}

template <typename T>
bool Queue<T>::pop(T& out) noexcept {
    std::unique_lock lock(mutex_);
    cv_.wait(lock, [this] { return stopped_ || !q_.empty(); });
    if (q_.empty()) {
        return false;  // сюда попадаем только при stopped_
    }
    out = std::move(q_.front());
    q_.pop_front();
    return true;
}

template <typename T>
void Queue<T>::stop() noexcept {
    {
        std::lock_guard lock(mutex_);
        stopped_ = true;
    }
    cv_.notify_all();
}

template <typename T>
bool Queue<T>::empty() const noexcept {
    std::lock_guard lock(mutex_);
    return q_.empty();
}

template <typename T>
std::size_t Queue<T>::size() const noexcept {
    std::lock_guard lock(mutex_);
    return q_.size();
}

// Явное инстанцирование шаблона для всех типов, с которыми используется очередь.
template class Queue<Log>;
template class Queue<Message>;
// Для тестов
template class Queue<int>;
template class Queue<std::string>;
template class Queue<std::uint32_t>;
}  // namespace async_logger
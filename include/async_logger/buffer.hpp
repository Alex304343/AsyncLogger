#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include "async_logger/message.hpp"

namespace async_logger {

// Восстанавливает порядок вывода: принимает Message в любом порядке, выдаёт строго
// по возрастанию queue_number без пропусков. Принадлежит одному потоку (писателю),
// синхронизации внутри нет.
//
// Предусловие put: queue_number - next_ < capacity() и слот свободен. Его гарантирует
// инвариант AsyncLogger: число записей в полёте (size_) не превышает capacity_ <= capacity(),
// а size_ уменьшается только после вывода. Нарушение это ошибка логики, проверяется assert.
class Buffer {
public:
    // Максимальная ёмкость: наибольшая степень двойки, которую вмещает size_t.
    static constexpr std::size_t kMaxCapacity =
        std::size_t{1} << (std::numeric_limits<std::size_t>::digits - 1);

    // Ёмкость округляется вверх до степени двойки.
    // Бросает std::invalid_argument при min_capacity == 0 или > kMaxCapacity.
    explicit Buffer(std::size_t min_capacity);

    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;

    // Кладёт сообщение в слот своего номера,
    // перемещение Message noexcept.
    void put(Message&& msg) noexcept;

    // Выдаёт сообщение с номером next_, если оно уже лежит в буфере, иначе nullopt.
    // Вызывается в цикле до nullopt: так выбирается весь непрерывный префикс.
    [[nodiscard]] std::optional<Message> take_next() noexcept;

    // Число сообщений, лежащих в буфере (включая ждущие дыру). После остановки
    // писатель добавляет это значение в lost_logs_.
    [[nodiscard]] std::size_t pending() const noexcept { return pending_; }

    [[nodiscard]] std::size_t capacity() const noexcept { return slots_.size(); }

private:
    static std::size_t rounded_capacity(std::size_t min_capacity);

    [[nodiscard]] std::size_t index_of(std::uint64_t seq) const noexcept;

    std::vector<std::optional<Message>> slots_;  // nullopt означает "слот свободен"
    std::uint64_t mask_;                         // capacity() - 1
    std::uint64_t next_ = 0;                     // номер, который писатель ждёт следующим
    std::size_t pending_ = 0;                    // число занятых слотов
};

}  // namespace async_logger
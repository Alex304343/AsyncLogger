#pragma once

#include <atomic>
#include <cstdint>

#include "async_logger/message.hpp"

namespace async_logger {

// Базовый класс приёмника записей (консоль, файл и т.д.)
//
// Контракт:
//  - write() и flush() вызывает ТОЛЬКО поток-писатель AsyncLogger, поэтому реализации
//    не нуждаются во внутренней синхронизации. Исключение: write_errors() можно читать
//    из любого потока.
//  - write() получает готовую строку: Message::body 
//  - Методы не бросают исключений. Результат: true при успехе, false при ошибке.
//  - Реализация сама вызывает record_error() при неудаче: одна неудачная write() даёт
//    ровно одну ошибку, даже если внутри упало несколько системных вызовов.
//    Неудачный flush() считается отдельной ошибкой.
//  - Деструктор не обязан делать flush: финальный сброс выполняет AsyncLogger::Close().
//
// Счётчик ошибок является метрикой состояния логгера, а не гарантией доставки.
class SinkBase {
public:
    virtual ~SinkBase();

    SinkBase(const SinkBase&) = delete;
    SinkBase& operator=(const SinkBase&) = delete;

    // Записывает сообщение. Возвращает false при ошибке записи.
    // Возвращаемое значение писатель не использует (резерв size_ освобождается в любом случае)
    virtual bool write(const Message& message) noexcept = 0;

    // Сбрасывает накопленные данные в приёмник. Возвращает false при ошибке.
    virtual bool flush() noexcept = 0;

    // Число ошибок write() и flush() с момента создания. Потокобезопасно.
    [[nodiscard]] std::uint64_t write_errors() const noexcept {
        return write_errors_.load(std::memory_order_relaxed);
    }

protected:
    SinkBase() = default;

    // Учитывает одну ошибку. Вызывается из write() и flush() наследника.
    void record_error() noexcept { write_errors_.fetch_add(1, std::memory_order_relaxed); }

private:
    std::atomic<std::uint64_t> write_errors_{0};
};

}  // namespace async_logger
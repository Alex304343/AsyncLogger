#pragma once

#include <cstddef>
#include <cstdio>

#include "async_logger/sink.hpp"

namespace async_logger {

// Sink для консоли: пишет готовую строку (цвет и '\n' уже добавлены Formatter-ом)
//
// Политика сброса: fflush после записи уровня kError и выше, а также когда с
// последнего сброса записано не меньше flush_threshold байт. Порог 0 означает
// "сбрасывать после каждой записи". Режим буферизации потока (setvbuf) не меняется.
//
// Цвет sink не определяет и не добавляет: включать ли его в Formatter, решает
// пользователь. Для не-терминала (файл, пайп) color у Formatter должен быть false.
//
// Поток не принадлежит sink-у: он не закрывается в деструкторе, и деструктор не делает
// flush (финальный сброс выполняет AsyncLogger::Close()). Поток должен пережить sink.
class ConsoleSink final : public SinkBase {
public:
    // Бросает std::invalid_argument, если stream == nullptr.
    // Параметр stream позволяет подставить tmpfile() или другой поток в тестах.
    explicit ConsoleSink(std::size_t flush_threshold, std::FILE* stream = stdout);

    bool write(const Message& message) noexcept override;
    bool flush() noexcept override;

private:
    // fflush с обнулением счётчика. Счётчик обнуляется и при неудаче: иначе после
    // сбоя каждая следующая запись снова пыталась бы сбросить буфер.
    bool flush_stream() noexcept;

    std::FILE* stream_;
    std::size_t flush_threshold_;
    std::size_t bytes_since_flush_ = 0;  // байт записано с последнего fflush
};

}  // namespace async_logger
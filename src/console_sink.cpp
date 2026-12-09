#include "async_logger/console_sink.hpp"

#include <cassert>
#include <stdexcept>

namespace async_logger {

ConsoleSink::ConsoleSink(std::size_t flush_threshold, std::FILE* stream)
    : stream_(stream), flush_threshold_(flush_threshold) {
    if (stream_ == nullptr) {
        throw std::invalid_argument("ConsoleSink: stream must not be null");
    }
}

bool ConsoleSink::write(const Message& message) noexcept {
    // Контракт SinkBase: пустое тело в sink не передаётся.
    assert(!message.body.empty());

    const std::size_t written = std::fwrite(message.body.data(), 1, message.body.size(), stream_);
    bool ok = written == message.body.size();
    bytes_since_flush_ += written;

    if (message.level >= LogLevel::kError || bytes_since_flush_ >= flush_threshold_) {
        // flush_stream() стоит слева от &&, чтобы выполниться и при неудачной записи.
        ok = flush_stream() && ok;
    }

    if (!ok) {
        record_error();  // одна неудачная write() это одна ошибка, сколько бы вызовов ни упало
    }
    return ok;
}

bool ConsoleSink::flush() noexcept {
    const bool ok = flush_stream();
    if (!ok) {
        record_error();  // неудачный flush() считается отдельной ошибкой
    }
    return ok;
}

bool ConsoleSink::flush_stream() noexcept {
    bytes_since_flush_ = 0;
    return std::fflush(stream_) == 0;
}

}  // namespace async_logger
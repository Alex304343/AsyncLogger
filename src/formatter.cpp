#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <string_view>

#include "async_logger/formatter.hpp"

namespace async_logger {
namespace {

// Длина "YYYY-MM-DD HH:MM:SS".
constexpr std::size_t kTimeTextSize = 19;

// Оценка длины служебной части строки (без пути и сообщения), только для reserve.
constexpr std::size_t kPrefixReserve = 80;

// Кэш текста времени для текущего потока: localtime_r и разбор даты выполняются
// только при смене секунды. Тип тривиальный и инициализируется константно, поэтому
// нет защиты инициализации и деструктора: логировать можно и из деструкторов
// других thread_local-объектов.
struct TimeCache {
    bool valid = false;
    std::time_t second = 0;
    std::array<char, kTimeTextSize> text{};
};

constinit thread_local TimeCache t_time_cache;

// Пишет value ровно в width десятичных цифр с ведущими нулями. Требует value < 10^width.
void WriteDigits(char* dst, int value, int width) noexcept {
    for (int i = width - 1; i >= 0; --i) {
        dst[i] = static_cast<char>('0' + value % 10);
        value /= 10;
    }
}

// Заполняет text строкой "YYYY-MM-DD HH:MM:SS" для локального времени.
// Если время не удалось перевести в календарное (или год не влезает в 4 цифры),
// пишет нули: потеря точной даты лучше, чем потеря самой записи.
void FillTimeText(std::time_t second, std::array<char, kTimeTextSize>& text) noexcept {
    std::tm tm{};
    if (::localtime_r(&second, &tm) == nullptr || tm.tm_year + 1900 < 0 ||
        tm.tm_year + 1900 > 9999) {
        constexpr std::string_view kFallback = "0000-00-00 00:00:00";
        kFallback.copy(text.data(), text.size());
        return;
    }
    char* p = text.data();
    WriteDigits(p, tm.tm_year + 1900, 4);
    p[4] = '-';
    WriteDigits(p + 5, tm.tm_mon + 1, 2);
    p[7] = '-';
    WriteDigits(p + 8, tm.tm_mday, 2);
    p[10] = ' ';
    WriteDigits(p + 11, tm.tm_hour, 2);
    p[13] = ':';
    WriteDigits(p + 14, tm.tm_min, 2);
    p[16] = ':';
    WriteDigits(p + 17, tm.tm_sec, 2);  // 60 допустима (високосная секунда)
}

void AppendTimestamp(std::string& out, std::chrono::system_clock::time_point time,
                     bool show_millis) {
    // floor, а не приведение: для времени до 1970 года остаток должен быть неотрицательным.
    const auto whole_second = std::chrono::floor<std::chrono::seconds>(time);
    const std::time_t second = std::chrono::system_clock::to_time_t(whole_second);

    TimeCache& cache = t_time_cache;
    if (!cache.valid || cache.second != second) {
        FillTimeText(second, cache.text);
        cache.second = second;
        cache.valid = true;
    }
    out.append(cache.text.data(), cache.text.size());

    if (show_millis) {
        const auto millis =
            std::chrono::duration_cast<std::chrono::milliseconds>(time - whole_second).count();
        std::array<char, 4> text{'.'};
        WriteDigits(text.data() + 1, static_cast<int>(millis), 3);  // 0..999
        out.append(text.data(), text.size());
    }
}

// Дописывает беззнаковое число без аллокаций.
void AppendUnsigned(std::string& out, std::uint64_t value) {
    std::array<char, 20> buf;  // максимум uint64_t: 20 цифр, ошибка to_chars невозможна
    const auto result = std::to_chars(buf.data(), buf.data() + buf.size(), value);
    out.append(buf.data(), static_cast<std::size_t>(result.ptr - buf.data()));
}

}  // namespace

void Formatter::format(const Log& log, std::string& out) const {
    const std::size_t start_size = out.size();
    try {
        // file_name() указывает на статическую строку компилятора, копировать не нужно.
        const std::string_view file = log.location.file_name();

        // Один reserve вместо серии реаллокаций на append-ах.
        out.reserve(start_size + kPrefixReserve + (show_location_ ? file.size() : 0) +
                    log.message.size());

        out += '[';
        AppendTimestamp(out, log.time, show_millis_);
        out += "] [";
        out += ToString(log.level);
        out += ']';

        if (show_thread_id_) {
            out += " [";
            AppendUnsigned(out, log.thread_id);
            out += ']';
        }

        if (show_location_) {
            out += " [";
            out += file;
            out += ':';
            AppendUnsigned(out, log.location.line());
            out += ']';
        }

        out += ' ';
        out += log.message;
    } catch (...) {
        // Строгая гарантия: убираем частично записанную строку. resize вниз не бросает.
        out.resize(start_size);
        throw;
    }
}

}  // namespace async_logger
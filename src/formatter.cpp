#include <array>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "async_logger/formatter.hpp"

namespace async_logger {
namespace {

// Длина "YYYY-MM-DD HH:MM:SS".
constexpr std::size_t kTimeTextSize = 19;

// Оценка длины служебной части строки (без пути и сообщения), только для reserve.
// Учитывает время, уровень, tid, номер строки, цветовые последовательности и '\n'.
constexpr std::size_t kPrefixReserve = 96;

// Сброс цвета. Выводится только если перед строкой был выведен цвет.
constexpr std::string_view kColorReset = "\x1b[0m";

// ANSI-цвет для уровня. Пустая строка означает "без цвета" (Info и неизвестное значение).
constexpr std::string_view ColorPrefix(LogLevel level) noexcept {
    switch (level) {
        case LogLevel::kDebug:   return "\x1b[90m";
        case LogLevel::kInfo:    return {};
        case LogLevel::kWarning: return "\x1b[33m";
        case LogLevel::kError:   return "\x1b[31m";
        case LogLevel::kFatal:   return "\x1b[1;31m";
    }
    return {};
}

// Кэш текста времени для текущего потока: перевод в локальное время и разбор даты
// выполняются только при смене секунды. Тип тривиально разрушаем и инициализируется
// константно (constinit), поэтому нет защиты инициализации и деструктора TLS.
struct TimeCache {
    bool valid = false;
    std::chrono::sys_seconds second{};
    std::array<char, kTimeTextSize> text{};
};

constinit thread_local TimeCache t_time_cache;

// Пишет value ровно в width десятичных цифр с ведущими нулями. Требует 0 <= value < 10^width.
void WriteDigits(char* dst, int value, int width) noexcept {
    for (int i = width - 1; i >= 0; --i) {
        dst[i] = static_cast<char>('0' + value % 10);
        value /= 10;
    }
}

void WriteFallbackTime(std::array<char, kTimeTextSize>& text) noexcept {
    constexpr std::string_view kFallback = "0000-00-00 00:00:00";
    kFallback.copy(text.data(), text.size());
}

// Заполняет text строкой "YYYY-MM-DD HH:MM:SS" для локального времени через C++20 tzdb.
// Если часовой пояс недоступен или год не влезает в 4 цифры, пишет нули:
// потеря точной даты лучше, чем потеря самой записи.
void FillTimeText(std::chrono::sys_seconds whole_second,
                  std::array<char, kTimeTextSize>& text) noexcept {
    try {
        const auto local_tp = std::chrono::current_zone()->to_local(whole_second);
        const auto local_days = std::chrono::floor<std::chrono::days>(local_tp);
        const std::chrono::year_month_day ymd{
            std::chrono::sys_days{local_days.time_since_epoch()}};
        const std::chrono::hh_mm_ss hms{local_tp - local_days};

        const int year = static_cast<int>(ymd.year());
        if (year < 0 || year > 9999) {
            WriteFallbackTime(text);
            return;
        }

        char* p = text.data();
        WriteDigits(p, year, 4);
        p[4] = '-';
        WriteDigits(p + 5, static_cast<int>(static_cast<unsigned>(ymd.month())), 2);
        p[7] = '-';
        WriteDigits(p + 8, static_cast<int>(static_cast<unsigned>(ymd.day())), 2);
        p[10] = ' ';
        WriteDigits(p + 11, static_cast<int>(hms.hours().count()), 2);
        p[13] = ':';
        WriteDigits(p + 14, static_cast<int>(hms.minutes().count()), 2);
        p[16] = ':';
        WriteDigits(p + 17, static_cast<int>(hms.seconds().count()), 2);
    } catch (...) {
        WriteFallbackTime(text);
    }
}

void AppendTimestamp(std::string& out, std::chrono::system_clock::time_point time,
                     bool show_millis) {
    // Вычисляем целую секунду (floor) и неотрицательный остаток без умножения
    // floor<seconds> обратно на наносекунды — так нет переполнения вблизи time_point::min().
    const auto since_epoch = time.time_since_epoch();
    auto sec = std::chrono::duration_cast<std::chrono::seconds>(since_epoch);
    auto subsec = since_epoch - sec;
    if (subsec < decltype(subsec)::zero()) {
        --sec;
        subsec += std::chrono::seconds{1};
    }
    const std::chrono::sys_seconds whole_second{sec};

    TimeCache& cache = t_time_cache;
    if (!cache.valid || cache.second != whole_second) {
        FillTimeText(whole_second, cache.text);
        cache.second = whole_second;
        cache.valid = true;
    }
    out.append(cache.text.data(), cache.text.size());

    if (show_millis) {
        const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(subsec).count();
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

        // Для kInfo и при color_ == false префикс пуст: escape-кодов в строке нет совсем.
        const std::string_view color_prefix = color_ ? ColorPrefix(log.level) : std::string_view{};

        // Один reserve вместо серии реаллокаций на append-ах.
        out.reserve(start_size + kPrefixReserve + (show_location_ ? file.size() : 0) +
                    log.message.size());

        out += color_prefix;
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

        // Сброс цвета строго перед '\n', чтобы цвет не "протекал" на следующую строку.
        if (!color_prefix.empty()) {
            out += kColorReset;
        }
        out += '\n';
    } catch (...) {
        // Строгая гарантия: убираем частично записанную строку. resize вниз не бросает.
        out.resize(start_size);
        throw;
    }
}

}  // namespace async_logger
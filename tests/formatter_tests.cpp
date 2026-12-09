#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <source_location>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include "async_logger/formatter.hpp"
#include "async_logger/log.hpp"

namespace {

using async_logger::Formatter;
using async_logger::Log;
using async_logger::LogLevel;
using Clock = std::chrono::system_clock;
using namespace std::chrono_literals;

// Форматтер хранится в AsyncLogger по значению и читается N шифтерами.
static_assert(std::is_trivially_copyable_v<Formatter>);

// Позиция, которая попадает в [путь:строка]. Ожидаемый текст строится из неё же,
// поэтому тест не зависит от пути к исходнику на конкретной машине.
const std::source_location kLoc = std::source_location::current();

std::string LocationText(const std::source_location& loc) {
    return std::string("[") + loc.file_name() + ':' + std::to_string(loc.line()) + ']';
}

// Переводит ожидаемое локальное время в system_clock::time_point через current_zone(),
// чтобы тесты не зависели от часового пояса машины (tzdb на Linux игнорирует TZ).
Clock::time_point MakeTime(int year, unsigned month, unsigned day, int hour, int minute,
                           int second, std::chrono::nanoseconds fraction = {}) {
    const std::chrono::year_month_day ymd{std::chrono::year{year}, std::chrono::month{month},
                                          std::chrono::day{day}};
    const std::chrono::local_seconds local_sec =
        std::chrono::local_days{std::chrono::sys_days{ymd}.time_since_epoch()} +
        std::chrono::hours{hour} + std::chrono::minutes{minute} + std::chrono::seconds{second};
    const auto sys_sec =
        std::chrono::current_zone()->to_sys(local_sec, std::chrono::choose::earliest);
    return std::chrono::time_point_cast<Clock::duration>(sys_sec) + fraction;
}

// Независимый эталон для проверки абсолютных точек времени (например, Unix epoch)
// в локальном часовом поясе текущей Linux-системы.
std::string ExpectedLocalSecondText(std::time_t sec) {
    std::tm tm{};
    if (::localtime_r(&sec, &tm) == nullptr) {
        ADD_FAILURE() << "localtime_r failed for sec=" << sec;
        return "0000-00-00 00:00:00";
    }
    char buf[32]{};
    const std::size_t len = std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);
    if (len != 19) {
        ADD_FAILURE() << "strftime failed for sec=" << sec;
        return "0000-00-00 00:00:00";
    }
    return std::string(buf, len);
}

// 2026-12-08 14:03:05.123
Clock::time_point DefaultTime() { return MakeTime(2026, 12, 8, 14, 3, 5, 123ms); }

Log MakeLog(LogLevel level, std::string message, Clock::time_point time,
            std::uint32_t thread_id = 12345,
            const std::source_location& location = kLoc) {
    Log log;
    log.level = level;
    log.time = time;
    log.thread_id = thread_id;
    log.location = location;
    log.message = std::move(message);
    return log;
}

std::string FormatToString(const Formatter& formatter, const Log& log) {
    std::string out;
    formatter.format(log, out);
    return out;
}

// ---------- Точный вывод и опции ----------

TEST(FormatterTest, DefaultConstructorEnablesAllDetailsAndDisablesColor) {
    const Formatter formatter;
    const Log log = MakeLog(LogLevel::kError, "hello", DefaultTime());

    EXPECT_EQ(FormatToString(formatter, log),
              "[2026-12-08 14:03:05.123] [ERROR] [12345] " + LocationText(kLoc) + " hello\n");
}

TEST(FormatterTest, AllOptionsEnabledWithoutColorProducesExactLine) {
    const Formatter formatter{true, true, true, false};
    const Log log = MakeLog(LogLevel::kInfo, "hello", DefaultTime());

    EXPECT_EQ(FormatToString(formatter, log),
              "[2026-12-08 14:03:05.123] [INFO] [12345] " + LocationText(kLoc) + " hello\n");
}

TEST(FormatterTest, AllOptionsDisabledProducesMinimalLine) {
    const Formatter formatter{false, false, false, false};
    const Log log = MakeLog(LogLevel::kInfo, "hello", DefaultTime());

    EXPECT_EQ(FormatToString(formatter, log), "[2026-12-08 14:03:05] [INFO] hello\n");
}

TEST(FormatterTest, FullPathIsPrintedNotBaseName) {
    const Formatter formatter{false, true, false, false};
    const std::string out = FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", DefaultTime()));

    // Путь выводится ровно так, как его вернул компилятор.
    EXPECT_NE(out.find(std::string(kLoc.file_name()) + ":"), std::string::npos);
}

// Все 16 комбинаций опций. Используется kError, чтобы флаг color реально влиял на вывод.
class FormatterOptionsTest : public ::testing::TestWithParam<std::tuple<bool, bool, bool, bool>> {};

TEST_P(FormatterOptionsTest, OutputMatchesEnabledOptions) {
    const auto [show_tid, show_loc, show_ms, color] = GetParam();
    const Formatter formatter{show_tid, show_loc, show_ms, color};

    std::string expected;
    if (color) {
        expected += "\x1b[31m";
    }
    expected += "[2026-12-08 14:03:05";
    if (show_ms) {
        expected += ".123";
    }
    expected += "] [ERROR]";
    if (show_tid) {
        expected += " [12345]";
    }
    if (show_loc) {
        expected += " " + LocationText(kLoc);
    }
    expected += " text";
    if (color) {
        expected += "\x1b[0m";
    }
    expected += '\n';

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kError, "text", DefaultTime())),
              expected);
}

INSTANTIATE_TEST_SUITE_P(
    AllCombinations, FormatterOptionsTest,
    ::testing::Combine(::testing::Bool(), ::testing::Bool(), ::testing::Bool(), ::testing::Bool()),
    [](const ::testing::TestParamInfo<std::tuple<bool, bool, bool, bool>>& param_info) {
        return std::string("Tid") + (std::get<0>(param_info.param) ? "1" : "0") + "_Loc" +
               (std::get<1>(param_info.param) ? "1" : "0") + "_Ms" +
               (std::get<2>(param_info.param) ? "1" : "0") + "_Color" +
               (std::get<3>(param_info.param) ? "1" : "0");
    });

// ---------- Контракт буфера вывода и завершающий '\n' ----------

TEST(FormatterTest, AppendsToNonEmptyOutWithoutOverwriting) {
    const Formatter formatter{false, false, false, false};
    const Log log = MakeLog(LogLevel::kInfo, "x", DefaultTime());

    std::string out = "prefix|";
    formatter.format(log, out);

    EXPECT_EQ(out, "prefix|[2026-12-08 14:03:05] [INFO] x\n");
}

TEST(FormatterTest, TwoCallsProduceTwoNewlineTerminatedLines) {
    const Formatter formatter{false, false, false, false};
    const Log log = MakeLog(LogLevel::kInfo, "x", DefaultTime());

    std::string out;
    formatter.format(log, out);
    formatter.format(log, out);

    EXPECT_EQ(out, "[2026-12-08 14:03:05] [INFO] x\n[2026-12-08 14:03:05] [INFO] x\n");
}

TEST(FormatterTest, ResultIsAlwaysNonEmptyAndEndsWithNewline) {
    const LogLevel levels[] = {
        LogLevel::kDebug, LogLevel::kInfo, LogLevel::kWarning,
        LogLevel::kError, LogLevel::kFatal, static_cast<LogLevel>(200),
    };
    for (bool color : {false, true}) {
        const Formatter formatter{false, false, false, color};
        for (LogLevel level : levels) {
            const std::string out = FormatToString(formatter, MakeLog(level, "", DefaultTime()));
            ASSERT_FALSE(out.empty());
            EXPECT_EQ(out.back(), '\n');
        }
    }
}

// ---------- Содержимое сообщения ----------

TEST(FormatterTest, EmptyMessageKeepsTrailingSpaceBeforeNewline) {
    const Formatter formatter{false, false, false, false};

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "", DefaultTime())),
              "[2026-12-08 14:03:05] [INFO] \n");
}

TEST(FormatterTest, NewlinesInsideMessageAreKeptAsIs) {
    const Formatter formatter{false, false, false, false};

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "a\nb\r\nc", DefaultTime())),
              "[2026-12-08 14:03:05] [INFO] a\nb\r\nc\n");
}

TEST(FormatterTest, EmbeddedNulIsPreserved) {
    const Formatter formatter{false, false, false, false};
    const std::string message("a\0b", 3);

    const std::string out = FormatToString(formatter, MakeLog(LogLevel::kInfo, message, DefaultTime()));

    const std::string prefix = "[2026-12-08 14:03:05] [INFO] ";
    const std::string expected_tail = message + '\n';
    ASSERT_EQ(out.size(), prefix.size() + expected_tail.size());
    EXPECT_EQ(out.compare(0, prefix.size(), prefix), 0);
    EXPECT_EQ(out.substr(prefix.size()), expected_tail);
}

TEST(FormatterTest, LongMessageIsCopiedWhole) {
    const Formatter formatter{false, false, false, false};
    const std::string message(1 << 20, 'x');  // 1 МиБ

    const std::string out = FormatToString(formatter, MakeLog(LogLevel::kInfo, message, DefaultTime()));

    const std::string prefix = "[2026-12-08 14:03:05] [INFO] ";
    ASSERT_EQ(out.size(), prefix.size() + message.size() + 1);
    EXPECT_EQ(out.compare(0, prefix.size(), prefix), 0);
    EXPECT_EQ(out.compare(prefix.size(), message.size(), message), 0);
    EXPECT_EQ(out.back(), '\n');
}

// ---------- Уровни и цвет ----------

TEST(FormatterTest, EveryLevelIsPrintedByNameWithoutColor) {
    const Formatter formatter{false, false, false, false};
    const std::pair<LogLevel, std::string> cases[] = {
        {LogLevel::kDebug, "DEBUG"},     {LogLevel::kInfo, "INFO"},
        {LogLevel::kWarning, "WARNING"}, {LogLevel::kError, "ERROR"},
        {LogLevel::kFatal, "FATAL"},
    };
    for (const auto& [level, name] : cases) {
        const std::string out = FormatToString(formatter, MakeLog(level, "m", DefaultTime()));
        EXPECT_EQ(out, "[2026-12-08 14:03:05] [" + name + "] m\n");
        EXPECT_EQ(out.find('\x1b'), std::string::npos);
    }
}

TEST(FormatterTest, OutOfRangeLevelIsPrintedAsUnknownWithoutColor) {
    // У enum с фиксированным базовым типом любое значение uint8_t допустимо.
    const auto level = static_cast<LogLevel>(200);

    for (bool color : {false, true}) {
        const Formatter formatter{false, false, false, color};
        const std::string out = FormatToString(formatter, MakeLog(level, "m", DefaultTime()));
        EXPECT_EQ(out, "[2026-12-08 14:03:05] [UNKNOWN] m\n");
        EXPECT_EQ(out.find('\x1b'), std::string::npos);
    }
}

TEST(FormatterColorTest, ColorEnabledWrapsEachLevelAccordingToSpec) {
    const Formatter formatter{false, false, false, true};

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kDebug, "m", DefaultTime())),
              "\x1b[90m[2026-12-08 14:03:05] [DEBUG] m\x1b[0m\n");

    // Для kInfo цвет не добавляется ни в начале, ни в конце строки.
    const std::string info_out =
        FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", DefaultTime()));
    EXPECT_EQ(info_out, "[2026-12-08 14:03:05] [INFO] m\n");
    EXPECT_EQ(info_out.find('\x1b'), std::string::npos);

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kWarning, "m", DefaultTime())),
              "\x1b[33m[2026-12-08 14:03:05] [WARNING] m\x1b[0m\n");
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kError, "m", DefaultTime())),
              "\x1b[31m[2026-12-08 14:03:05] [ERROR] m\x1b[0m\n");
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kFatal, "m", DefaultTime())),
              "\x1b[1;31m[2026-12-08 14:03:05] [FATAL] m\x1b[0m\n");
}

TEST(FormatterColorTest, ColorResetIsPlacedStrictlyBeforeNewline) {
    const Formatter formatter{true, true, true, true};
    const LogLevel colored_levels[] = {
        LogLevel::kDebug, LogLevel::kWarning, LogLevel::kError, LogLevel::kFatal,
    };

    for (LogLevel level : colored_levels) {
        const std::string out = FormatToString(formatter, MakeLog(level, "", DefaultTime()));
        const std::string_view suffix = "\x1b[0m\n";
        ASSERT_GE(out.size(), suffix.size());
        EXPECT_EQ(std::string_view(out).substr(out.size() - suffix.size()), suffix);
    }
}

TEST(FormatterColorTest, ColorWrapsFullLineWithAllOptionsEnabled) {
    const Formatter formatter{true, true, true, true};
    const Log log = MakeLog(LogLevel::kFatal, "boom", DefaultTime());

    EXPECT_EQ(FormatToString(formatter, log),
              "\x1b[1;31m[2026-12-08 14:03:05.123] [FATAL] [12345] " + LocationText(kLoc) +
                  " boom\x1b[0m\n");
}

TEST(FormatterColorTest, AppendingMultipleColoredAndPlainLinesDoesNotLeakColor) {
    const Formatter formatter{false, false, false, true};

    std::string out = "prefix|";
    formatter.format(MakeLog(LogLevel::kError, "err", DefaultTime()), out);
    formatter.format(MakeLog(LogLevel::kInfo, "ok", DefaultTime()), out);
    formatter.format(MakeLog(LogLevel::kWarning, "warn", DefaultTime()), out);

    EXPECT_EQ(out,
              "prefix|\x1b[31m[2026-12-08 14:03:05] [ERROR] err\x1b[0m\n"
              "[2026-12-08 14:03:05] [INFO] ok\n"
              "\x1b[33m[2026-12-08 14:03:05] [WARNING] warn\x1b[0m\n");
}

// ---------- Идентификатор потока и позиция ----------

TEST(FormatterTest, ThreadIdBoundaryValues) {
    const Formatter formatter{true, false, false, false};

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", DefaultTime(), 0)),
              "[2026-12-08 14:03:05] [INFO] [0] m\n");
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", DefaultTime(), UINT32_MAX)),
              "[2026-12-08 14:03:05] [INFO] [4294967295] m\n");
}

TEST(FormatterTest, DefaultSourceLocationDoesNotBreakFormatting) {
    const Formatter formatter{false, true, false, false};
    const std::source_location empty{};
    const Log log = MakeLog(LogLevel::kInfo, "m", DefaultTime(), 1, empty);

    // Для source_location{} line() == 0, file_name() пустой.
    EXPECT_EQ(FormatToString(formatter, log), "[2026-12-08 14:03:05] [INFO] [:0] m\n");
}

// ---------- Время ----------

TEST(FormatterTimeTest, MillisecondsAreZeroPadded) {
    const Formatter formatter{false, false, true, false};
    const struct {
        std::chrono::nanoseconds fraction;
        const char* expected;
    } cases[] = {
        {0ns, "[2026-12-08 14:03:05.000] [INFO] m\n"},
        {1ms, "[2026-12-08 14:03:05.001] [INFO] m\n"},
        {10ms, "[2026-12-08 14:03:05.010] [INFO] m\n"},
        {999ms, "[2026-12-08 14:03:05.999] [INFO] m\n"},
    };
    for (const auto& c : cases) {
        const auto time = MakeTime(2026, 12, 8, 14, 3, 5, c.fraction);
        EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", time)), c.expected);
    }
}

TEST(FormatterTimeTest, SubMillisecondPartIsTruncatedNotRounded) {
    const Formatter formatter{false, false, true, false};
    const auto time = MakeTime(2026, 12, 8, 14, 3, 5, 123'999'999ns);

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", time)),
              "[2026-12-08 14:03:05.123] [INFO] m\n");
}

TEST(FormatterTimeTest, SecondBoundary) {
    const Formatter formatter{false, false, true, false};

    const auto before = MakeTime(2026, 12, 8, 14, 3, 5, 999'999'999ns);
    const auto after = MakeTime(2026, 12, 8, 14, 3, 6);

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", before)),
              "[2026-12-08 14:03:05.999] [INFO] m\n");
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", after)),
              "[2026-12-08 14:03:06.000] [INFO] m\n");
}

TEST(FormatterTimeTest, UnixEpoch) {
    const Formatter formatter{false, false, true, false};

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", Clock::time_point{})),
              "[" + ExpectedLocalSecondText(0) + ".000] [INFO] m\n");
}

TEST(FormatterTimeTest, BeforeEpochUsesFloorForMilliseconds) {
    const Formatter formatter{false, false, true, false};

    // Остаток секунды обязан быть неотрицательным: -1 мс это секунда -1 и .999, а не .001.
    EXPECT_EQ(FormatToString(formatter,
                             MakeLog(LogLevel::kInfo, "m", Clock::time_point{} - 1ms)),
              "[" + ExpectedLocalSecondText(-1) + ".999] [INFO] m\n");
    EXPECT_EQ(FormatToString(formatter,
                             MakeLog(LogLevel::kInfo, "m", Clock::time_point{} - 1500ms)),
              "[" + ExpectedLocalSecondText(-2) + ".500] [INFO] m\n");
}

TEST(FormatterTimeTest, CalendarEdgeCases) {
    const Formatter formatter{false, false, false, false};

    // Високосный день и переход через год.
    EXPECT_EQ(FormatToString(formatter,
                             MakeLog(LogLevel::kInfo, "m", MakeTime(2024, 2, 29, 23, 59, 59))),
              "[2024-02-29 23:59:59] [INFO] m\n");
    EXPECT_EQ(FormatToString(formatter,
                             MakeLog(LogLevel::kInfo, "m", MakeTime(2027, 1, 1, 0, 0, 0))),
              "[2027-01-01 00:00:00] [INFO] m\n");
}

TEST(FormatterTimeTest, ExtremeTimePointsDoNotOverflow) {
    const Formatter formatter{false, false, true, false};

    for (const auto tp : {Clock::time_point::min(), Clock::time_point::max()}) {
        const std::string out = FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", tp));
        ASSERT_FALSE(out.empty());
        EXPECT_EQ(out.back(), '\n');
        EXPECT_NE(out.find("] [INFO] m\n"), std::string::npos);
    }
}

// ---------- Кэш времени (thread_local) ----------

TEST(FormatterCacheTest, CacheIsRefreshedWhenSecondChangesAndWhenItReturns) {
    const Formatter formatter{false, false, true, false};
    const auto t1 = MakeTime(2026, 12, 8, 14, 3, 5, 100ms);
    const auto t2 = MakeTime(2026, 12, 8, 14, 3, 6, 200ms);

    // t1 -> t2 -> t1: возврат к прежней секунде не должен отдать текст от t2.
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", t1)),
              "[2026-12-08 14:03:05.100] [INFO] m\n");
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", t2)),
              "[2026-12-08 14:03:06.200] [INFO] m\n");
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", t1)),
              "[2026-12-08 14:03:05.100] [INFO] m\n");
}

TEST(FormatterCacheTest, SameSecondDifferentMillisecondsReuseCacheCorrectly) {
    const Formatter formatter{false, false, true, false};

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m",
                                                MakeTime(2026, 12, 8, 14, 3, 5, 111ms))),
              "[2026-12-08 14:03:05.111] [INFO] m\n");
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m",
                                                MakeTime(2026, 12, 8, 14, 3, 5, 222ms))),
              "[2026-12-08 14:03:05.222] [INFO] m\n");
}

TEST(FormatterCacheTest, CacheIsPerThread) {
    const Formatter formatter{false, false, false, false};

    // Основной поток прогревает свой кэш временем t1.
    const auto t1 = MakeTime(2026, 12, 8, 10, 0, 0);
    const auto t2 = MakeTime(2026, 12, 8, 11, 0, 0);
    ASSERT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", t1)),
              "[2026-12-08 10:00:00] [INFO] m\n");

    // Другой поток начинает с пустого кэша и форматирует t2.
    std::string from_other_thread;
    std::thread other([&] {
        from_other_thread = FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", t2));
    });
    other.join();

    EXPECT_EQ(from_other_thread, "[2026-12-08 11:00:00] [INFO] m\n");
    // Кэш основного потока не затронут.
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", t1)),
              "[2026-12-08 10:00:00] [INFO] m\n");
}

// ---------- Конкурентность (основной тест под TSan) ----------

TEST(FormatterConcurrencyTest, SharedFormatterGivesIndependentResultsPerThread) {
    constexpr int kThreads = 4;
    constexpr int kIterations = 20'000;
    const Formatter formatter{true, false, true, false};

    std::vector<std::thread> threads;
    for (int worker = 0; worker < kThreads; ++worker) {
        threads.emplace_back([&formatter, worker] {
            const int hour = 10 + worker;  // 10..13: всегда две цифры
            const Clock::time_point times[2] = {
                MakeTime(2026, 12, 8, hour, 0, 0),
                MakeTime(2026, 12, 8, hour, 0, 1, 456ms),
            };
            const std::string tid = "[" + std::to_string(worker) + "]";
            const std::string expected[2] = {
                "[2026-12-08 " + std::to_string(hour) + ":00:00.000] [INFO] " + tid + " msg\n",
                "[2026-12-08 " + std::to_string(hour) + ":00:01.456] [INFO] " + tid + " msg\n",
            };

            Log log = MakeLog(LogLevel::kInfo, "msg", times[0], static_cast<std::uint32_t>(worker));
            std::string out;
            for (int i = 0; i < kIterations; ++i) {
                const int k = i % 2;  // каждая итерация меняет секунду: кэш обновляется постоянно
                log.time = times[k];
                out.clear();
                formatter.format(log, out);
                if (out != expected[k]) {
                    ADD_FAILURE() << "worker " << worker << ", iteration " << i << ": got '" << out
                                  << "', expected '" << expected[k] << "'";
                    return;
                }
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
}

TEST(FormatterConcurrencyTest, SharedColoredFormatterWorksAcrossThreadsAndLevels) {
    constexpr int kThreads = 4;
    constexpr int kIterations = 5'000;
    const Formatter formatter{true, true, true, true};

    struct LevelCase {
        LogLevel level;
        const char* name;
        const char* prefix;
        const char* suffix;
    };
    const LevelCase cases[] = {
        {LogLevel::kDebug, "DEBUG", "\x1b[90m", "\x1b[0m\n"},
        {LogLevel::kInfo, "INFO", "", "\n"},
        {LogLevel::kWarning, "WARNING", "\x1b[33m", "\x1b[0m\n"},
        {LogLevel::kError, "ERROR", "\x1b[31m", "\x1b[0m\n"},
        {LogLevel::kFatal, "FATAL", "\x1b[1;31m", "\x1b[0m\n"},
    };
    const std::string loc_text = LocationText(kLoc);

    std::vector<std::thread> threads;
    for (int worker = 0; worker < kThreads; ++worker) {
        threads.emplace_back([&formatter, &cases, &loc_text, worker] {
            const int hour = 10 + worker;
            const auto time = MakeTime(2026, 12, 8, hour, 0, 0, 789ms);
            const std::string tid = std::to_string(worker);

            std::string expected[5];
            for (std::size_t idx = 0; idx < 5; ++idx) {
                expected[idx] = std::string(cases[idx].prefix) + "[2026-12-08 " +
                                std::to_string(hour) + ":00:00.789] [" + cases[idx].name + "] [" +
                                tid + "] " + loc_text + " msg" + cases[idx].suffix;
            }

            Log log = MakeLog(LogLevel::kInfo, "msg", time, static_cast<std::uint32_t>(worker));
            std::string out;
            for (int i = 0; i < kIterations; ++i) {
                const std::size_t idx = static_cast<std::size_t>(i % 5);
                log.level = cases[idx].level;
                out.clear();
                formatter.format(log, out);
                if (out != expected[idx]) {
                    ADD_FAILURE() << "worker " << worker << ", iteration " << i << ": got '" << out
                                  << "', expected '" << expected[idx] << "'";
                    return;
                }
            }
        });
    }
    for (auto& t : threads) {
        t.join();
    }
}

}  // namespace

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <ctime>
#include <source_location>
#include <string>
#include <thread>
#include <tuple>
#include <type_traits>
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

// Форматтер переводит время через localtime_r, поэтому ожидаемые строки в тестах
// записаны для UTC. TZ выставляется один раз до запуска любого теста.
// Менять TZ внутри отдельных тестов нельзя: thread_local-кэш времени хранит текст
// в том часовом поясе, который действовал при его заполнении.
class UtcEnvironment : public ::testing::Environment {
public:
    void SetUp() override {
        ASSERT_EQ(::setenv("TZ", "UTC", 1), 0);
        ::tzset();
    }
};

// gtest берёт владение объектом.
[[maybe_unused]] ::testing::Environment* const kUtcEnvironment =
    ::testing::AddGlobalTestEnvironment(new UtcEnvironment);

// Позиция, которая попадает в [путь:строка]. Ожидаемый текст строится из неё же,
// поэтому тест не зависит от пути к исходнику на конкретной машине.
const std::source_location kLoc = std::source_location::current();

std::string LocationText(const std::source_location& loc) {
    return std::string("[") + loc.file_name() + ':' + std::to_string(loc.line()) + ']';
}

// Момент времени по календарю (UTC) с дробной частью секунды.
Clock::time_point MakeTime(int year, unsigned month, unsigned day, int hour, int minute,
                           int second, std::chrono::nanoseconds fraction = {}) {
    const std::chrono::year_month_day ymd{std::chrono::year{year}, std::chrono::month{month},
                                          std::chrono::day{day}};
    return std::chrono::time_point_cast<Clock::duration>(
        std::chrono::sys_days{ymd} + std::chrono::hours{hour} + std::chrono::minutes{minute} +
        std::chrono::seconds{second} + fraction);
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

// ---------- Точный вывод ----------

TEST(FormatterTest, AllOptionsEnabledProducesExactLine) {
    const Formatter formatter{true, true, true};
    const Log log = MakeLog(LogLevel::kInfo, "hello", DefaultTime());

    EXPECT_EQ(FormatToString(formatter, log),
              "[2026-12-08 14:03:05.123] [INFO] [12345] " + LocationText(kLoc) + " hello");
}

TEST(FormatterTest, AllOptionsDisabledProducesMinimalLine) {
    const Formatter formatter{false, false, false};
    const Log log = MakeLog(LogLevel::kInfo, "hello", DefaultTime());

    EXPECT_EQ(FormatToString(formatter, log), "[2026-12-08 14:03:05] [INFO] hello");
}

TEST(FormatterTest, FullPathIsPrintedNotBaseName) {
    const Formatter formatter{false, true, false};
    const std::string out = FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", DefaultTime()));

    // Путь выводится ровно так, как его вернул компилятор.
    EXPECT_NE(out.find(std::string(kLoc.file_name()) + ":"), std::string::npos);
}

// Все 8 комбинаций опций. Ожидаемая строка собирается из независимых кусков.
class FormatterOptionsTest : public ::testing::TestWithParam<std::tuple<bool, bool, bool>> {};

TEST_P(FormatterOptionsTest, OutputMatchesEnabledOptions) {
    const auto [show_tid, show_loc, show_ms] = GetParam();
    const Formatter formatter{show_tid, show_loc, show_ms};

    std::string expected = "[2026-12-08 14:03:05";
    if (show_ms) {
        expected += ".123";
    }
    expected += "] [INFO]";
    if (show_tid) {
        expected += " [12345]";
    }
    if (show_loc) {
        expected += " " + LocationText(kLoc);
    }
    expected += " text";

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "text", DefaultTime())), expected);
}

INSTANTIATE_TEST_SUITE_P(
    AllCombinations, FormatterOptionsTest,
    ::testing::Combine(::testing::Bool(), ::testing::Bool(), ::testing::Bool()),
    [](const ::testing::TestParamInfo<std::tuple<bool, bool, bool>>& param_info) {
        return std::string("Tid") + (std::get<0>(param_info.param) ? "1" : "0") + "_Loc" +
               (std::get<1>(param_info.param) ? "1" : "0") + "_Ms" +
               (std::get<2>(param_info.param) ? "1" : "0");
    });

// ---------- Контракт буфера вывода ----------

TEST(FormatterTest, AppendsToNonEmptyOutWithoutOverwriting) {
    const Formatter formatter{false, false, false};
    const Log log = MakeLog(LogLevel::kInfo, "x", DefaultTime());

    std::string out = "prefix|";
    formatter.format(log, out);

    EXPECT_EQ(out, "prefix|[2026-12-08 14:03:05] [INFO] x");
}

TEST(FormatterTest, TwoCallsConcatenateWithoutSeparator) {
    const Formatter formatter{false, false, false};
    const Log log = MakeLog(LogLevel::kInfo, "x", DefaultTime());

    std::string out;
    formatter.format(log, out);
    formatter.format(log, out);

    // Ни '\n', ни цвет форматтер не добавляет.
    EXPECT_EQ(out, "[2026-12-08 14:03:05] [INFO] x[2026-12-08 14:03:05] [INFO] x");
}

// ---------- Содержимое сообщения ----------

TEST(FormatterTest, EmptyMessageKeepsTrailingSpace) {
    const Formatter formatter{false, false, false};

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "", DefaultTime())),
              "[2026-12-08 14:03:05] [INFO] ");
}

TEST(FormatterTest, NewlinesInsideMessageAreKeptAsIs) {
    const Formatter formatter{false, false, false};

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "a\nb\r\nc", DefaultTime())),
              "[2026-12-08 14:03:05] [INFO] a\nb\r\nc");
}

TEST(FormatterTest, EmbeddedNulIsPreserved) {
    const Formatter formatter{false, false, false};
    const std::string message("a\0b", 3);

    const std::string out = FormatToString(formatter, MakeLog(LogLevel::kInfo, message, DefaultTime()));

    const std::string prefix = "[2026-12-08 14:03:05] [INFO] ";
    ASSERT_EQ(out.size(), prefix.size() + 3);
    EXPECT_EQ(out.substr(prefix.size()), message);
}

TEST(FormatterTest, LongMessageIsCopiedWhole) {
    const Formatter formatter{false, false, false};
    const std::string message(1 << 20, 'x');  // 1 МиБ

    const std::string out = FormatToString(formatter, MakeLog(LogLevel::kInfo, message, DefaultTime()));

    const std::string prefix = "[2026-12-08 14:03:05] [INFO] ";
    ASSERT_EQ(out.size(), prefix.size() + message.size());
    EXPECT_EQ(out.compare(0, prefix.size(), prefix), 0);
    EXPECT_TRUE(out.compare(prefix.size(), std::string::npos, message) == 0);
}

// ---------- Уровни ----------

TEST(FormatterTest, EveryLevelIsPrintedByName) {
    const Formatter formatter{false, false, false};
    const std::pair<LogLevel, std::string> cases[] = {
        {LogLevel::kDebug, "DEBUG"},     {LogLevel::kInfo, "INFO"},
        {LogLevel::kWarning, "WARNING"}, {LogLevel::kError, "ERROR"},
        {LogLevel::kFatal, "FATAL"},
    };
    for (const auto& [level, name] : cases) {
        EXPECT_EQ(FormatToString(formatter, MakeLog(level, "m", DefaultTime())),
                  "[2026-12-08 14:03:05] [" + name + "] m");
    }
}

TEST(FormatterTest, OutOfRangeLevelIsPrintedAsUnknown) {
    const Formatter formatter{false, false, false};
    // У enum с фиксированным базовым типом любое значение uint8_t допустимо.
    const auto level = static_cast<LogLevel>(200);

    EXPECT_EQ(FormatToString(formatter, MakeLog(level, "m", DefaultTime())),
              "[2026-12-08 14:03:05] [UNKNOWN] m");
}

// ---------- Идентификатор потока и позиция ----------

TEST(FormatterTest, ThreadIdBoundaryValues) {
    const Formatter formatter{true, false, false};

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", DefaultTime(), 0)),
              "[2026-12-08 14:03:05] [INFO] [0] m");
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", DefaultTime(), UINT32_MAX)),
              "[2026-12-08 14:03:05] [INFO] [4294967295] m");
}

TEST(FormatterTest, DefaultSourceLocationDoesNotBreakFormatting) {
    const Formatter formatter{false, true, false};
    const std::source_location empty{};
    const Log log = MakeLog(LogLevel::kInfo, "m", DefaultTime(), 1, empty);

    // Для source_location{} line() == 0, file_name() пустой.
    EXPECT_EQ(FormatToString(formatter, log), "[2026-12-08 14:03:05] [INFO] [:0] m");
}

// ---------- Время ----------

TEST(FormatterTimeTest, MillisecondsAreZeroPadded) {
    const Formatter formatter{false, false, true};
    const struct {
        std::chrono::nanoseconds fraction;
        const char* expected;
    } cases[] = {
        {0ns, "[2026-12-08 14:03:05.000] [INFO] m"},
        {1ms, "[2026-12-08 14:03:05.001] [INFO] m"},
        {10ms, "[2026-12-08 14:03:05.010] [INFO] m"},
        {999ms, "[2026-12-08 14:03:05.999] [INFO] m"},
    };
    for (const auto& c : cases) {
        const auto time = MakeTime(2026, 12, 8, 14, 3, 5, c.fraction);
        EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", time)), c.expected);
    }
}

TEST(FormatterTimeTest, SubMillisecondPartIsTruncatedNotRounded) {
    const Formatter formatter{false, false, true};
    const auto time = MakeTime(2026, 12, 8, 14, 3, 5, 123'999'999ns);

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", time)),
              "[2026-12-08 14:03:05.123] [INFO] m");
}

TEST(FormatterTimeTest, SecondBoundary) {
    const Formatter formatter{false, false, true};

    const auto before = MakeTime(2026, 12, 8, 14, 3, 5, 999'999'999ns);
    const auto after = MakeTime(2026, 12, 8, 14, 3, 6);

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", before)),
              "[2026-12-08 14:03:05.999] [INFO] m");
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", after)),
              "[2026-12-08 14:03:06.000] [INFO] m");
}

TEST(FormatterTimeTest, UnixEpoch) {
    const Formatter formatter{false, false, true};

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", Clock::time_point{})),
              "[1970-01-01 00:00:00.000] [INFO] m");
}

TEST(FormatterTimeTest, BeforeEpochUsesFloorForMilliseconds) {
    const Formatter formatter{false, false, true};

    // Остаток секунды обязан быть неотрицательным: -1 мс это 23:59:59.999, а не .001.
    EXPECT_EQ(FormatToString(formatter,
                             MakeLog(LogLevel::kInfo, "m", Clock::time_point{} - 1ms)),
              "[1969-12-31 23:59:59.999] [INFO] m");
    EXPECT_EQ(FormatToString(formatter,
                             MakeLog(LogLevel::kInfo, "m", Clock::time_point{} - 1500ms)),
              "[1969-12-31 23:59:58.500] [INFO] m");
}

TEST(FormatterTimeTest, CalendarEdgeCases) {
    const Formatter formatter{false, false, false};

    // Високосный день и переход через год.
    EXPECT_EQ(FormatToString(formatter,
                             MakeLog(LogLevel::kInfo, "m", MakeTime(2024, 2, 29, 23, 59, 59))),
              "[2024-02-29 23:59:59] [INFO] m");
    EXPECT_EQ(FormatToString(formatter,
                             MakeLog(LogLevel::kInfo, "m", MakeTime(2027, 1, 1, 0, 0, 0))),
              "[2027-01-01 00:00:00] [INFO] m");
}

// ---------- Кэш времени (thread_local) ----------

TEST(FormatterCacheTest, CacheIsRefreshedWhenSecondChangesAndWhenItReturns) {
    const Formatter formatter{false, false, true};
    const auto t1 = MakeTime(2026, 12, 8, 14, 3, 5, 100ms);
    const auto t2 = MakeTime(2026, 12, 8, 14, 3, 6, 200ms);

    // t1 -> t2 -> t1: возврат к прежней секунде не должен отдать текст от t2.
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", t1)),
              "[2026-12-08 14:03:05.100] [INFO] m");
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", t2)),
              "[2026-12-08 14:03:06.200] [INFO] m");
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", t1)),
              "[2026-12-08 14:03:05.100] [INFO] m");
}

TEST(FormatterCacheTest, SameSecondDifferentMillisecondsReuseCacheCorrectly) {
    const Formatter formatter{false, false, true};

    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m",
                                                MakeTime(2026, 12, 8, 14, 3, 5, 111ms))),
              "[2026-12-08 14:03:05.111] [INFO] m");
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m",
                                                MakeTime(2026, 12, 8, 14, 3, 5, 222ms))),
              "[2026-12-08 14:03:05.222] [INFO] m");
}

TEST(FormatterCacheTest, CacheIsPerThread) {
    const Formatter formatter{false, false, false};

    // Основной поток прогревает свой кэш временем t1.
    const auto t1 = MakeTime(2026, 12, 8, 10, 0, 0);
    const auto t2 = MakeTime(2026, 12, 8, 11, 0, 0);
    ASSERT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", t1)),
              "[2026-12-08 10:00:00] [INFO] m");

    // Другой поток начинает с пустого кэша и форматирует t2.
    std::string from_other_thread;
    std::thread other([&] {
        from_other_thread = FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", t2));
    });
    other.join();

    EXPECT_EQ(from_other_thread, "[2026-12-08 11:00:00] [INFO] m");
    // Кэш основного потока не затронут.
    EXPECT_EQ(FormatToString(formatter, MakeLog(LogLevel::kInfo, "m", t1)),
              "[2026-12-08 10:00:00] [INFO] m");
}

// ---------- Конкурентность (основной тест под TSan) ----------

TEST(FormatterConcurrencyTest, SharedFormatterGivesIndependentResultsPerThread) {
    constexpr int kThreads = 4;
    constexpr int kIterations = 20'000;
    const Formatter formatter{true, false, true};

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
                "[2026-12-08 " + std::to_string(hour) + ":00:00.000] [INFO] " + tid + " msg",
                "[2026-12-08 " + std::to_string(hour) + ":00:01.456] [INFO] " + tid + " msg",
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

}  // namespace
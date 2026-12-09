#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "async_logger/console_sink.hpp"
#include "async_logger/log_level.hpp"
#include "async_logger/message.hpp"
#include "async_logger/sink.hpp"

// fopencookie это расширение GNU (glibc, musl). Тесты, которым нужна точная наблюдаемость
// сброса буфера, зависят от него и на других платформах не собираются.
#if defined(__linux__)
#define ASYNC_LOGGER_TEST_COOKIE_STREAMS 1
#include <sys/types.h>

#include <cerrno>
#endif

namespace {

using async_logger::ConsoleSink;
using async_logger::LogLevel;
using async_logger::Message;
using async_logger::SinkBase;

static_assert(std::is_base_of_v<SinkBase, ConsoleSink>);
static_assert(std::is_final_v<ConsoleSink>);
static_assert(!std::is_copy_constructible_v<ConsoleSink>);
static_assert(!std::is_copy_assignable_v<ConsoleSink>);
static_assert(!std::is_move_constructible_v<ConsoleSink>);
static_assert(!std::is_move_assignable_v<ConsoleSink>);
static_assert(noexcept(std::declval<ConsoleSink&>().write(std::declval<const Message&>())));
static_assert(noexcept(std::declval<ConsoleSink&>().flush()));

// Порог, который в тестах недостижим: сброс происходит только по уровню или явному flush().
constexpr std::size_t kNeverFlush = std::numeric_limits<std::size_t>::max();

Message MakeMessage(std::string body, LogLevel level = LogLevel::kInfo, std::uint64_t seq = 0) {
    Message msg;
    msg.body = std::move(body);
    msg.level = level;
    msg.queue_number = seq;
    return msg;
}

struct FileCloser {
    void operator()(std::FILE* f) const noexcept {
        if (f != nullptr) {
            std::fclose(f);
        }
    }
};

using UniqueFile = std::unique_ptr<std::FILE, FileCloser>;

// ---------- Конструктор ----------

TEST(ConsoleSinkTest, NullStreamThrowsInvalidArgument) {
    EXPECT_THROW(ConsoleSink(0, nullptr), std::invalid_argument);
    EXPECT_THROW(ConsoleSink(1024, nullptr), std::invalid_argument);
}

TEST(ConsoleSinkTest, DefaultStreamIsValid) {
    EXPECT_NO_THROW({
        const ConsoleSink sink(0);
        EXPECT_EQ(sink.write_errors(), 0u);
    });
}

// ---------- Переносимые тесты данных (только стандартная библиотека) ----------

TEST(ConsoleSinkTest, PreservesEmbeddedNulAndLargePayloads) {
    UniqueFile tmp(std::tmpfile());
    ASSERT_NE(tmp, nullptr);

    const std::string nul_msg("ab\0cd\n", 6);
    const std::string big_msg(16384, 'Z');

    ConsoleSink sink(65536, tmp.get());
    EXPECT_TRUE(sink.write(MakeMessage(nul_msg)));
    EXPECT_TRUE(sink.write(MakeMessage(big_msg)));
    EXPECT_TRUE(sink.flush());
    EXPECT_EQ(sink.write_errors(), 0u);

    std::rewind(tmp.get());
    std::string actual(nul_msg.size() + big_msg.size(), '\0');
    ASSERT_EQ(std::fread(actual.data(), 1, actual.size(), tmp.get()), actual.size());
    EXPECT_TRUE(actual == nul_msg + big_msg);  // не EXPECT_EQ: при ошибке напечатал бы 16 КБ
}

TEST(ConsoleSinkTest, WorksPolymorphicallyThroughSinkBase) {
    UniqueFile tmp(std::tmpfile());
    ASSERT_NE(tmp, nullptr);

    std::unique_ptr<SinkBase> sink = std::make_unique<ConsoleSink>(kNeverFlush, tmp.get());
    EXPECT_TRUE(sink->write(MakeMessage("msg1\n", LogLevel::kInfo)));
    EXPECT_TRUE(sink->flush());
    EXPECT_EQ(sink->write_errors(), 0u);

    std::rewind(tmp.get());
    std::string actual(5, '\0');
    ASSERT_EQ(std::fread(actual.data(), 1, actual.size(), tmp.get()), actual.size());
    EXPECT_EQ(actual, "msg1\n");
}

// ---------- Ошибки записи: поток только для чтения ----------
// fwrite в поток, открытый на чтение, возвращает 0. Это переносимый способ получить сбой.

class ConsoleSinkReadOnlyTest : public ::testing::Test {
protected:
    void SetUp() override {
        const ::testing::TestInfo* info = ::testing::UnitTest::GetInstance()->current_test_info();
        std::random_device device;  // ctest может запускать тесты параллельно: имя уникально
        path_ = std::filesystem::temp_directory_path() /
                (std::string("async_logger_ro_") + info->name() + "_" +
                 std::to_string(device()) + ".tmp");
        {
            const UniqueFile created(std::fopen(path_.string().c_str(), "wb"));
            ASSERT_NE(created, nullptr);
        }
        stream_.reset(std::fopen(path_.string().c_str(), "rb"));
        ASSERT_NE(stream_, nullptr);
    }

    void TearDown() override {
        stream_.reset();  // закрываем до удаления файла
        std::error_code ignored;
        std::filesystem::remove(path_, ignored);
    }

    std::filesystem::path path_;
    UniqueFile stream_;
};

TEST_F(ConsoleSinkReadOnlyTest, FwriteFailureReturnsFalseAndRecordsSingleErrorEvenWithFlush) {
    ConsoleSink sink(1024, stream_.get());

    // Падение fwrite ниже порога: одна ошибка.
    EXPECT_FALSE(sink.write(MakeMessage("info\n", LogLevel::kInfo)));
    EXPECT_EQ(sink.write_errors(), 1u);

    // Для kError вызываются и fwrite, и fflush, но одна write() даёт ровно одну ошибку.
    EXPECT_FALSE(sink.write(MakeMessage("err\n", LogLevel::kError)));
    EXPECT_EQ(sink.write_errors(), 2u);

    // Порог 0: fwrite падает и сразу за ним идёт fflush, всё равно ровно +1 ошибка.
    ConsoleSink immediate_sink(0, stream_.get());
    EXPECT_FALSE(immediate_sink.write(MakeMessage("dbg\n", LogLevel::kDebug)));
    EXPECT_EQ(immediate_sink.write_errors(), 1u);
}

TEST_F(ConsoleSinkReadOnlyTest, EachFailedWriteCountsSeparately) {
    ConsoleSink sink(kNeverFlush, stream_.get());

    for (int i = 0; i < 5; ++i) {
        EXPECT_FALSE(sink.write(MakeMessage("0123456789")));
    }
    EXPECT_EQ(sink.write_errors(), 5u);
}

// Основной тест под TSan: счётчик читают из другого потока, пока писатель его увеличивает.
TEST_F(ConsoleSinkReadOnlyTest, WriteErrorsCanBeReadWhileWriterIsFailing) {
    ConsoleSink sink(kNeverFlush, stream_.get());
    const Message message = MakeMessage("0123456789");

    constexpr std::uint64_t kWrites = 20'000;
    std::atomic<bool> done{false};

    std::thread observer([&sink, &done] {
        std::uint64_t previous = 0;
        while (!done.load()) {
            const std::uint64_t current = sink.write_errors();
            EXPECT_GE(current, previous);  // счётчик не убывает
            previous = current;
        }
    });

    for (std::uint64_t i = 0; i < kWrites; ++i) {
        EXPECT_FALSE(sink.write(message));
    }
    done.store(true);
    observer.join();

    EXPECT_EQ(sink.write_errors(), kWrites);
}

// ---------- Пустое тело ----------
// Контракт SinkBase: пустое тело в sink не передаётся. В debug это assert,
// в release пустая запись безвредна.

#ifdef NDEBUG

TEST(ConsoleSinkTest, EmptyBodyIsHarmlessInRelease) {
    UniqueFile tmp(std::tmpfile());
    ASSERT_NE(tmp, nullptr);
    ConsoleSink sink(kNeverFlush, tmp.get());

    EXPECT_TRUE(sink.write(MakeMessage("")));
    EXPECT_EQ(sink.write_errors(), 0u);
}

#elif GTEST_HAS_DEATH_TEST

TEST(ConsoleSinkDeathTest, EmptyMessageBodyAsserts) {
    EXPECT_DEATH(
        {
            ConsoleSink sink(0, stdout);  // assert срабатывает до любого вывода
            sink.write(MakeMessage(""));
        },
        "");
}

#endif

// ---------- Тесты на потоке fopencookie ----------

#ifdef ASYNC_LOGGER_TEST_COOKIE_STREAMS

struct CookieState {
    std::string flushed_data;  // то, что реально дошло до "устройства"
    std::size_t backend_write_calls = 0;
    bool fail_writes = false;
    bool closed = false;
};

ssize_t CookieWrite(void* raw_cookie, const char* buf, std::size_t size) {
    auto* state = static_cast<CookieState*>(raw_cookie);
    ++state->backend_write_calls;
    if (state->fail_writes) {
        errno = EIO;
        return 0;  // В glibc fopencookie 0 сигнализирует об ошибке записи.
    }
    state->flushed_data.append(buf, size);
    return static_cast<ssize_t>(size);
}

int CookieClose(void* raw_cookie) {
    auto* state = static_cast<CookieState*>(raw_cookie);
    state->closed = true;
    return 0;
}

// Буферизованный поток поверх fopencookie для точного отслеживания fflush и сбоев ввода-вывода.
class TestStream {
public:
    explicit TestStream(std::size_t buffer_size = 4096) : buffer_(buffer_size) {
        const cookie_io_functions_t funcs{nullptr, &CookieWrite, nullptr, &CookieClose};
        stream_ = ::fopencookie(&state_, "w", funcs);
        if (stream_ != nullptr) {
            std::setvbuf(stream_, buffer_.data(), _IOFBF, buffer_.size());
        }
    }

    ~TestStream() {
        if (stream_ != nullptr) {
            std::fclose(stream_);
        }
    }

    TestStream(const TestStream&) = delete;
    TestStream& operator=(const TestStream&) = delete;

    std::FILE* get() const noexcept { return stream_; }
    CookieState& state() noexcept { return state_; }
    const CookieState& state() const noexcept { return state_; }

private:
    CookieState state_;
    std::vector<char> buffer_;  // объявлен до stream_: переживает fclose в деструкторе
    std::FILE* stream_ = nullptr;
};

// ---------- Запись данных ----------

TEST(ConsoleSinkTest, WritesMultipleMessagesVerbatimWithoutModification) {
    TestStream stream;
    ASSERT_NE(stream.get(), nullptr);

    ConsoleSink sink(0, stream.get());
    EXPECT_TRUE(sink.write(MakeMessage("\x1b[31mline1\x1b[0m\n", LogLevel::kError)));
    EXPECT_TRUE(sink.write(MakeMessage("line2\n", LogLevel::kInfo)));
    EXPECT_EQ(sink.write_errors(), 0u);
    EXPECT_EQ(stream.state().flushed_data, "\x1b[31mline1\x1b[0m\nline2\n");
}

TEST(ConsoleSinkTest, KeepsWriteOrderAcrossManyMessages) {
    TestStream stream;
    ASSERT_NE(stream.get(), nullptr);
    ConsoleSink sink(kNeverFlush, stream.get());

    std::string expected;
    for (int i = 0; i < 100; ++i) {
        const std::string line = "line-" + std::to_string(i) + "\n";
        ASSERT_TRUE(sink.write(MakeMessage(line)));
        expected += line;
    }
    ASSERT_TRUE(sink.flush());

    EXPECT_EQ(stream.state().flushed_data, expected);
}

TEST(ConsoleSinkTest, MessageLargerThanStreamBufferIsDeliveredWhole) {
    TestStream stream(16);
    ASSERT_NE(stream.get(), nullptr);
    ConsoleSink sink(kNeverFlush, stream.get());
    const std::string body(3 * 16 + 5, 'x');

    ASSERT_TRUE(sink.write(MakeMessage(body)));
    ASSERT_TRUE(sink.flush());

    EXPECT_EQ(stream.state().flushed_data, body);
    EXPECT_EQ(sink.write_errors(), 0u);
}

// ---------- Политика сброса буфера ----------

TEST(ConsoleSinkTest, ZeroThresholdFlushesEveryWriteImmediately) {
    TestStream stream;
    ASSERT_NE(stream.get(), nullptr);

    ConsoleSink sink(0, stream.get());

    EXPECT_TRUE(sink.write(MakeMessage("d\n", LogLevel::kDebug)));
    EXPECT_EQ(stream.state().flushed_data, "d\n");
    EXPECT_EQ(stream.state().backend_write_calls, 1u);

    EXPECT_TRUE(sink.write(MakeMessage("i\n", LogLevel::kInfo)));
    EXPECT_EQ(stream.state().flushed_data, "d\ni\n");
    EXPECT_EQ(stream.state().backend_write_calls, 2u);

    EXPECT_TRUE(sink.write(MakeMessage("w\n", LogLevel::kWarning)));
    EXPECT_EQ(stream.state().flushed_data, "d\ni\nw\n");
    EXPECT_EQ(stream.state().backend_write_calls, 3u);
}

TEST(ConsoleSinkTest, LevelsBelowErrorDoNotFlushOnTheirOwn) {
    TestStream stream;
    ASSERT_NE(stream.get(), nullptr);
    ConsoleSink sink(kNeverFlush, stream.get());

    EXPECT_TRUE(sink.write(MakeMessage("d\n", LogLevel::kDebug)));
    EXPECT_TRUE(sink.write(MakeMessage("i\n", LogLevel::kInfo)));
    EXPECT_TRUE(sink.write(MakeMessage("w\n", LogLevel::kWarning)));

    EXPECT_TRUE(stream.state().flushed_data.empty());
    EXPECT_EQ(stream.state().backend_write_calls, 0u);
}

TEST(ConsoleSinkTest, BuffersBelowThresholdAndFlushesWhenReached) {
    TestStream stream;
    ASSERT_NE(stream.get(), nullptr);

    ConsoleSink sink(10, stream.get());

    // 4 байта (< 10): остаётся в буфере потока.
    EXPECT_TRUE(sink.write(MakeMessage("1234", LogLevel::kDebug)));
    EXPECT_TRUE(stream.state().flushed_data.empty());
    EXPECT_EQ(stream.state().backend_write_calls, 0u);

    // 4 + 5 = 9 байт (< 10): всё ещё в буфере.
    EXPECT_TRUE(sink.write(MakeMessage("56789", LogLevel::kWarning)));
    EXPECT_TRUE(stream.state().flushed_data.empty());
    EXPECT_EQ(stream.state().backend_write_calls, 0u);

    // 9 + 1 = 10 байт (== threshold): немедленный сброс всех 10 байт.
    EXPECT_TRUE(sink.write(MakeMessage("0", LogLevel::kInfo)));
    EXPECT_EQ(stream.state().flushed_data, "1234567890");
    EXPECT_EQ(stream.state().backend_write_calls, 1u);

    // Счётчик байт должен был обнулиться: следующая запись < 10 снова буферизуется.
    EXPECT_TRUE(sink.write(MakeMessage("abcde", LogLevel::kInfo)));
    EXPECT_EQ(stream.state().flushed_data, "1234567890");
    EXPECT_EQ(stream.state().backend_write_calls, 1u);
}

TEST(ConsoleSinkTest, SingleMessageExceedingThresholdFlushesImmediatelyAndResetsCounter) {
    TestStream stream;
    ASSERT_NE(stream.get(), nullptr);

    ConsoleSink sink(8, stream.get());

    EXPECT_TRUE(sink.write(MakeMessage("1234567890", LogLevel::kInfo)));
    EXPECT_EQ(stream.state().flushed_data, "1234567890");
    EXPECT_EQ(stream.state().backend_write_calls, 1u);

    // После сброса счётчик равен 0: 7 байт (< 8) не должны сбрасываться.
    EXPECT_TRUE(sink.write(MakeMessage("abcdefg", LogLevel::kInfo)));
    EXPECT_EQ(stream.state().flushed_data, "1234567890");
}

TEST(ConsoleSinkTest, ManyMessagesWithSmallThresholdLoseNothing) {
    TestStream stream;
    ASSERT_NE(stream.get(), nullptr);
    ConsoleSink sink(100, stream.get());

    std::string expected;
    for (int i = 0; i < 1000; ++i) {
        const std::string line = "message number " + std::to_string(i) + "\n";
        ASSERT_TRUE(sink.write(MakeMessage(line)));
        expected += line;
    }
    ASSERT_TRUE(sink.flush());

    EXPECT_TRUE(stream.state().flushed_data == expected);  // не EXPECT_EQ: длинная строка
    EXPECT_EQ(sink.write_errors(), 0u);
}

TEST(ConsoleSinkTest, ErrorAndFatalFlushImmediatelyAndResetByteCounter) {
    for (const LogLevel urgent : {LogLevel::kError, LogLevel::kFatal}) {
        TestStream stream;
        ASSERT_NE(stream.get(), nullptr);

        ConsoleSink sink(10, stream.get());

        // Копим 6 байт (< 10).
        EXPECT_TRUE(sink.write(MakeMessage("123456", LogLevel::kInfo)));
        EXPECT_TRUE(stream.state().flushed_data.empty());

        // Запись kError/kFatal длиной 1 байт (сумма 7 < 10) обязана сбросить всё сразу.
        EXPECT_TRUE(sink.write(MakeMessage("!", urgent)));
        EXPECT_EQ(stream.state().flushed_data, "123456!");
        EXPECT_EQ(stream.state().backend_write_calls, 1u);

        // Счётчик обнулён: следующие 5 байт (< 10) снова буферизуются, а не суммируются с 7.
        EXPECT_TRUE(sink.write(MakeMessage("abcde", LogLevel::kInfo)));
        EXPECT_EQ(stream.state().flushed_data, "123456!");
    }
}

TEST(ConsoleSinkTest, ExplicitFlushDrainsBufferAndResetsByteCounter) {
    TestStream stream;
    ASSERT_NE(stream.get(), nullptr);

    ConsoleSink sink(10, stream.get());

    // Явный flush на пустом буфере успешен и не увеличивает счётчик ошибок.
    EXPECT_TRUE(sink.flush());
    EXPECT_EQ(sink.write_errors(), 0u);

    EXPECT_TRUE(sink.write(MakeMessage("123456", LogLevel::kInfo)));
    EXPECT_TRUE(stream.state().flushed_data.empty());

    EXPECT_TRUE(sink.flush());
    EXPECT_EQ(stream.state().flushed_data, "123456");
    EXPECT_EQ(sink.write_errors(), 0u);

    // После явного flush счётчик сброшен: ещё 6 байт (< 10) остаются в буфере.
    EXPECT_TRUE(sink.write(MakeMessage("789012", LogLevel::kInfo)));
    EXPECT_EQ(stream.state().flushed_data, "123456");
}

// ---------- Ошибки сброса и счётчик write_errors ----------

TEST(ConsoleSinkTest, FlushFailureInWriteRecordsErrorAndResetsCounter) {
    TestStream stream;
    ASSERT_NE(stream.get(), nullptr);
    stream.state().fail_writes = true;

    ConsoleSink sink(10, stream.get());

    // Запись 12 байт помещается в буфер 4096 и запускает fflush, который падает.
    EXPECT_FALSE(sink.write(MakeMessage("123456789012", LogLevel::kInfo)));
    EXPECT_EQ(sink.write_errors(), 1u);

    // Счётчик байт обязан сброситься даже при неудачном fflush:
    // следующая короткая запись (4 < 10) не должна пытаться сбрасывать буфер.
    const std::size_t calls_before = stream.state().backend_write_calls;
    EXPECT_TRUE(sink.write(MakeMessage("abcd", LogLevel::kInfo)));
    EXPECT_EQ(stream.state().backend_write_calls, calls_before);
    EXPECT_EQ(sink.write_errors(), 1u);
}

TEST(ConsoleSinkTest, ExplicitFlushFailureRecordsError) {
    TestStream stream;
    ASSERT_NE(stream.get(), nullptr);

    ConsoleSink sink(1024, stream.get());
    EXPECT_TRUE(sink.write(MakeMessage("buffered", LogLevel::kInfo)));
    EXPECT_EQ(sink.write_errors(), 0u);

    stream.state().fail_writes = true;
    EXPECT_FALSE(sink.flush());
    EXPECT_EQ(sink.write_errors(), 1u);
}

TEST(ConsoleSinkTest, LargeWriteFailureMidStreamRecordsSingleError) {
    // Буфер потока меньше сообщения, поэтому fwrite сам вызовет CookieWrite и упадёт.
    TestStream stream(16);
    ASSERT_NE(stream.get(), nullptr);
    stream.state().fail_writes = true;

    ConsoleSink sink(1024, stream.get());
    EXPECT_FALSE(sink.write(MakeMessage(std::string(64, 'x'), LogLevel::kError)));
    EXPECT_EQ(sink.write_errors(), 1u);
}

// ---------- Владение потоком ----------

TEST(ConsoleSinkTest, DestructorDoesNotFlushAndDoesNotCloseStream) {
    TestStream stream;
    ASSERT_NE(stream.get(), nullptr);

    {
        ConsoleSink sink(1024, stream.get());
        EXPECT_TRUE(sink.write(MakeMessage("pending\n", LogLevel::kInfo)));
        EXPECT_TRUE(stream.state().flushed_data.empty());
    }

    // Деструктор не сбрасывает буфер и не закрывает поток.
    EXPECT_FALSE(stream.state().closed);
    EXPECT_TRUE(stream.state().flushed_data.empty());

    // Поток остаётся рабочим после уничтожения sink.
    EXPECT_EQ(std::fwrite("after\n", 1, 6, stream.get()), 6u);
    EXPECT_EQ(std::fflush(stream.get()), 0);
    EXPECT_EQ(stream.state().flushed_data, "pending\nafter\n");
}

#endif  // ASYNC_LOGGER_TEST_COOKIE_STREAMS

}  // namespace
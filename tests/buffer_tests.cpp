#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <limits>
#include <memory>
#include <new>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "async_logger/buffer.hpp"
#include "async_logger/message.hpp"

namespace {

using async_logger::Buffer;
using async_logger::LogLevel;
using async_logger::Message;
using namespace std::chrono_literals;

Message MakeMessage(std::uint64_t seq, LogLevel level = LogLevel::kInfo) {
    Message msg;
    msg.body = "msg-" + std::to_string(seq);
    msg.queue_number = seq;
    msg.level = level;
    return msg;
}

// Забирает из буфера весь доступный непрерывный префикс и возвращает номера выданных сообщений.
std::vector<std::uint64_t> Drain(Buffer& buffer) {
    std::vector<std::uint64_t> numbers;
    while (std::optional<Message> msg = buffer.take_next()) {
        numbers.push_back(msg->queue_number);
    }
    return numbers;
}

// Последовательность first, first+1, ..., first+count-1.
std::vector<std::uint64_t> Range(std::uint64_t first, std::uint64_t count) {
    std::vector<std::uint64_t> numbers;
    for (std::uint64_t i = 0; i < count; ++i) {
        numbers.push_back(first + i);
    }
    return numbers;
}

// ---------- Ёмкость ----------

TEST(BufferCapacityTest, RoundsUpToPowerOfTwo) {
    const std::pair<std::size_t, std::size_t> cases[] = {
        {1, 1},   {2, 2},       {3, 4},       {4, 4},
        {5, 8},   {1000, 1024}, {1024, 1024}, {1025, 2048},
    };
    for (const auto& [requested, expected] : cases) {
        const Buffer buffer{requested};
        EXPECT_EQ(buffer.capacity(), expected) << "запрошено " << requested;
    }
}

TEST(BufferCapacityTest, ZeroCapacityThrowsInvalidArgument) {
    EXPECT_THROW(Buffer{0}, std::invalid_argument);
}

TEST(BufferCapacityTest, CapacityAboveMaxThrowsInvalidArgument) {
    EXPECT_THROW(Buffer{Buffer::kMaxCapacity + 1}, std::invalid_argument);
    EXPECT_THROW(Buffer{std::numeric_limits<std::size_t>::max()}, std::invalid_argument);
}

// kMaxCapacity сама по себе допустима для проверки диапазона, но память под неё выделить
// нельзя. Важно, что отказ приходит не как invalid_argument и не как UB в bit_ceil.
TEST(BufferCapacityTest, MaxCapacityPassesRangeCheckAndFailsOnAllocation) {
    try {
        const Buffer buffer{Buffer::kMaxCapacity};
        ADD_FAILURE() << "выделение 2^63 слотов не должно удаваться";
    } catch (const std::invalid_argument&) {
        ADD_FAILURE() << "kMaxCapacity не должна отклоняться проверкой диапазона";
    } catch (const std::length_error&) {
        // ожидаемый исход для libstdc++: размер больше vector::max_size()
    } catch (const std::bad_alloc&) {
        // допустимый исход для другой реализации
    }
}

// ---------- Базовая семантика ----------

TEST(BufferTest, NewBufferIsEmpty) {
    Buffer buffer{4};
    EXPECT_EQ(buffer.pending(), 0u);
    EXPECT_FALSE(buffer.take_next().has_value());
}

TEST(BufferTest, InOrderPutsAreTakenInOrder) {
    Buffer buffer{8};
    for (std::uint64_t seq = 0; seq < 3; ++seq) {
        buffer.put(MakeMessage(seq));
    }

    EXPECT_EQ(Drain(buffer), Range(0, 3));
    EXPECT_EQ(buffer.pending(), 0u);
    EXPECT_FALSE(buffer.take_next().has_value());
}

TEST(BufferTest, ReverseOrderPutsAreHeldUntilHeadArrives) {
    Buffer buffer{8};
    for (std::uint64_t seq = 7; seq >= 1; --seq) {
        buffer.put(MakeMessage(seq));
    }

    // Головы (0) ещё нет: наружу ничего не выходит, всё лежит в буфере.
    EXPECT_FALSE(buffer.take_next().has_value());
    EXPECT_EQ(buffer.pending(), 7u);

    buffer.put(MakeMessage(0));
    EXPECT_EQ(Drain(buffer), Range(0, 8));
    EXPECT_EQ(buffer.pending(), 0u);
}

TEST(BufferTest, GapBlocksEverythingAfterIt) {
    Buffer buffer{8};
    buffer.put(MakeMessage(0));
    buffer.put(MakeMessage(2));
    buffer.put(MakeMessage(3));

    // Выдаётся только непрерывный префикс: 0. Номера 2 и 3 ждут номер 1.
    EXPECT_EQ(Drain(buffer), Range(0, 1));
    EXPECT_EQ(buffer.pending(), 2u);

    buffer.put(MakeMessage(1));
    EXPECT_EQ(Drain(buffer), Range(1, 3));
    EXPECT_EQ(buffer.pending(), 0u);
}

TEST(BufferTest, PermanentGapKeepsTailPendingForLostLogsAccounting) {
    Buffer buffer{4};
    buffer.put(MakeMessage(1));
    buffer.put(MakeMessage(2));

    // Номер 0 так и не пришёл (случай остановки). Писатель берёт pending() в lost_logs_.
    EXPECT_FALSE(buffer.take_next().has_value());
    EXPECT_EQ(buffer.pending(), 2u);
}

// ---------- Границы окна ----------

TEST(BufferWindowTest, LastSlotOfWindowIsAccepted) {
    Buffer buffer{4};
    buffer.put(MakeMessage(3));  // seq - next_ == capacity - 1: допустимый максимум
    buffer.put(MakeMessage(0));
    buffer.put(MakeMessage(1));
    buffer.put(MakeMessage(2));

    EXPECT_EQ(Drain(buffer), Range(0, 4));
}

TEST(BufferWindowTest, WindowSlidesForwardAfterTake) {
    Buffer buffer{4};
    for (std::uint64_t seq = 0; seq < 4; ++seq) {
        buffer.put(MakeMessage(seq));
    }
    EXPECT_EQ(Drain(buffer), Range(0, 4));

    // next_ == 4, окно [4, 8). Номер 7 теперь крайний допустимый и делит слот с номером 3.
    buffer.put(MakeMessage(7));
    buffer.put(MakeMessage(4));
    buffer.put(MakeMessage(5));
    buffer.put(MakeMessage(6));
    EXPECT_EQ(Drain(buffer), Range(4, 4));
}

// Окно сдвигается по одному элементу: слоты многократно переиспользуются.
// Если take_next не сбрасывает слот, assert в put сработает уже на втором круге.
TEST(BufferWindowTest, SlotsAreReusedAfterManyWraparounds) {
    constexpr std::uint64_t kCapacity = 4;
    constexpr std::uint64_t kTotal = 10'000;
    Buffer buffer{kCapacity};

    for (std::uint64_t seq = 0; seq < kCapacity; ++seq) {
        buffer.put(MakeMessage(seq));
    }
    for (std::uint64_t seq = kCapacity; seq < kTotal; ++seq) {
        std::optional<Message> taken = buffer.take_next();
        ASSERT_TRUE(taken.has_value());
        ASSERT_EQ(taken->queue_number, seq - kCapacity);
        buffer.put(MakeMessage(seq));  // seq - next_ == capacity - 1
    }
    EXPECT_EQ(Drain(buffer), Range(kTotal - kCapacity, kCapacity));
}

TEST(BufferWindowTest, CapacityOneWorks) {
    Buffer buffer{1};
    ASSERT_EQ(buffer.capacity(), 1u);

    for (std::uint64_t seq = 0; seq < 100; ++seq) {
        buffer.put(MakeMessage(seq));
        std::optional<Message> taken = buffer.take_next();
        ASSERT_TRUE(taken.has_value());
        EXPECT_EQ(taken->queue_number, seq);
        EXPECT_FALSE(buffer.take_next().has_value());
    }
}

// ---------- Содержимое сообщений ----------

TEST(BufferTest, MessageFieldsSurviveRoundTrip) {
    Buffer buffer{4};
    Message msg = MakeMessage(0, LogLevel::kError);
    msg.body = "тело сообщения\nс переводом строки";
    buffer.put(std::move(msg));

    std::optional<Message> taken = buffer.take_next();
    ASSERT_TRUE(taken.has_value());
    EXPECT_EQ(taken->body, "тело сообщения\nс переводом строки");
    EXPECT_EQ(taken->queue_number, 0u);
    EXPECT_EQ(taken->level, LogLevel::kError);
    EXPECT_EQ(taken->done, nullptr);
}

TEST(BufferTest, EmptyBodyMessageStillOccupiesItsNumber) {
    Buffer buffer{4};
    Message failed = MakeMessage(0);
    failed.body.clear();  // сбой форматирования: пустое тело, но номер не теряется
    buffer.put(std::move(failed));
    buffer.put(MakeMessage(1));

    std::optional<Message> first = buffer.take_next();
    ASSERT_TRUE(first.has_value());
    EXPECT_EQ(first->queue_number, 0u);
    EXPECT_TRUE(first->body.empty());

    std::optional<Message> second = buffer.take_next();
    ASSERT_TRUE(second.has_value());
    EXPECT_EQ(second->queue_number, 1u);
}

// ---------- Владение promise ----------

TEST(BufferPromiseTest, PromiseTravelsThroughBufferIntact) {
    Buffer buffer{4};
    Message msg = MakeMessage(0, LogLevel::kFatal);
    msg.done = std::make_shared<std::promise<void>>();
    std::future<void> future = msg.done->get_future();
    buffer.put(std::move(msg));

    // Пока сообщение лежит в буфере, promise жив и не выполнен.
    EXPECT_EQ(future.wait_for(0ms), std::future_status::timeout);

    std::optional<Message> taken = buffer.take_next();
    ASSERT_TRUE(taken.has_value());
    ASSERT_NE(taken->done, nullptr);
    EXPECT_EQ(future.wait_for(0ms), std::future_status::timeout);

    taken->done->set_value();
    ASSERT_EQ(future.wait_for(1s), std::future_status::ready);
    EXPECT_NO_THROW(future.get());  // set_value, а не broken_promise
}

// Остаток за дырой при остановке: уничтожение Buffer не должно оставлять ждущих Fatal
// без ответа, future получает broken_promise и ожидание заканчивается сразу.
TEST(BufferPromiseTest, DestroyingBufferWithPendingMessageBreaksPromise) {
    std::future<void> future;
    {
        Buffer buffer{4};
        Message msg = MakeMessage(1, LogLevel::kFatal);  // номер 0 не придёт
        msg.done = std::make_shared<std::promise<void>>();
        future = msg.done->get_future();
        buffer.put(std::move(msg));
        ASSERT_FALSE(buffer.take_next().has_value());
    }
    ASSERT_EQ(future.wait_for(1s), std::future_status::ready);
    EXPECT_THROW(future.get(), std::future_error);
}

// ---------- Модельный тест со случайным порядком ----------
// Эталон: множество номеров, которые положены, но не выданы. Буфер должен выдавать
// ровно непрерывный префикс от ожидаемого номера. Сид фиксирован: тест детерминирован.

void RunRandomizedAgainstModel(std::size_t requested_capacity, std::uint64_t steps) {
    Buffer buffer{requested_capacity};
    const std::uint64_t window = buffer.capacity();

    std::mt19937_64 rng{12345};
    std::set<std::uint64_t> in_buffer;  // положены, но ещё не выданы
    std::uint64_t next_expected = 0;    // совпадает с next_ внутри Buffer

    for (std::uint64_t step = 0; step < steps; ++step) {
        if (rng() % 3 != 0) {
            // Положить случайный номер из окна [next_expected, next_expected + window).
            const std::uint64_t seq = next_expected + rng() % window;
            if (in_buffer.contains(seq)) {
                continue;
            }
            buffer.put(MakeMessage(seq));
            in_buffer.insert(seq);
        } else {
            // Забрать всё, что доступно, и сверить с моделью.
            while (true) {
                std::optional<Message> taken = buffer.take_next();
                if (in_buffer.contains(next_expected)) {
                    ASSERT_TRUE(taken.has_value()) << "шаг " << step;
                    ASSERT_EQ(taken->queue_number, next_expected) << "шаг " << step;
                    in_buffer.erase(next_expected);
                    ++next_expected;
                } else {
                    ASSERT_FALSE(taken.has_value()) << "шаг " << step;
                    break;
                }
            }
        }
        ASSERT_EQ(buffer.pending(), in_buffer.size()) << "шаг " << step;
    }

    // Окно должно было много раз обойти кольцо, иначе тест ничего не проверяет.
    EXPECT_GT(next_expected, 10 * window);
}

TEST(BufferRandomizedTest, MatchesReferenceModelForSeveralCapacities) {
    for (const std::size_t capacity : {1u, 2u, 3u, 16u, 64u}) {
        SCOPED_TRACE("capacity " + std::to_string(capacity));
        RunRandomizedAgainstModel(capacity, 200'000);
    }
}

// ---------- Нарушение предусловий ----------
// assert работает только в сборках без NDEBUG. В release эти нарушения не проверяются,
// поэтому тесты там не компилируются, а не запускаются вхолостую.

#if !defined(NDEBUG) && GTEST_HAS_DEATH_TEST

TEST(BufferDeathTest, PutBeyondWindowAsserts) {
    // Регулярное выражение пустое: текст сообщения assert зависит от реализации в .cpp.
    EXPECT_DEATH(
        {
            Buffer buffer{4};
            buffer.put(MakeMessage(4));  // seq - next_ == capacity
        },
        "");
}

TEST(BufferDeathTest, PutAlreadyTakenNumberAsserts) {
    EXPECT_DEATH(
        {
            Buffer buffer{4};
            buffer.put(MakeMessage(0));
            static_cast<void>(buffer.take_next());
            buffer.put(MakeMessage(0));  // устаревший номер: разность беззнаковая, огромная
        },
        "");
}

TEST(BufferDeathTest, PutIntoOccupiedSlotAsserts) {
    EXPECT_DEATH(
        {
            Buffer buffer{4};
            buffer.put(MakeMessage(1));
            buffer.put(MakeMessage(1));  // дубликат номера
        },
        "");
}

#endif

}  // namespace
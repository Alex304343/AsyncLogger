#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#include "async_logger/queue.hpp"
#include "async_logger/log.hpp"

namespace {

using async_logger::Log;
using async_logger::Queue;
using namespace std::chrono_literals;

// Параметры стресс-теста. Значение в очереди кодирует пару (producer, index):
// producer * kPerProducer + index.
constexpr std::uint32_t kProducers = 4;
constexpr std::uint32_t kConsumers = 4;
constexpr std::uint32_t kPerProducer = 20'000;

// ---------- Базовая семантика ----------

TEST(QueueTest, NewQueueIsEmpty) {
    Queue<int> q;
    EXPECT_TRUE(q.empty());
    EXPECT_EQ(q.size(), 0u);
}

TEST(QueueTest, PushThenPopReturnsSameValue) {
    Queue<std::string> q;
    ASSERT_TRUE(q.push("hello"));

    std::string out;
    ASSERT_TRUE(q.pop(out));
    EXPECT_EQ(out, "hello");
}

TEST(QueueTest, SizeAndEmptyTrackPushAndPop) {
    Queue<int> q;
    ASSERT_TRUE(q.push(1));
    ASSERT_TRUE(q.push(2));
    EXPECT_FALSE(q.empty());
    EXPECT_EQ(q.size(), 2u);

    int out = 0;
    ASSERT_TRUE(q.pop(out));
    EXPECT_EQ(q.size(), 1u);
    ASSERT_TRUE(q.pop(out));
    EXPECT_TRUE(q.empty());
}

TEST(QueueTest, SingleProducerKeepsFifoOrder) {
    Queue<int> q;
    for (int i = 0; i < 100; ++i) {
        ASSERT_TRUE(q.push(int{i}));
    }
    for (int i = 0; i < 100; ++i) {
        int out = -1;
        ASSERT_TRUE(q.pop(out));
        EXPECT_EQ(out, i);
    }
}

// ---------- Остановка ----------

TEST(QueueTest, PushAfterStopReturnsFalseAndKeepsValue) {
    Queue<std::string> q;
    q.stop();

    std::string value = "payload";
    EXPECT_FALSE(q.push(std::move(value)));
    // Контракт: при отказе значение не тронуто.
    EXPECT_EQ(value, "payload");  // NOLINT(bugprone-use-after-move)
    EXPECT_TRUE(q.empty());
}

TEST(QueueTest, PopOnStoppedEmptyQueueReturnsFalseAndKeepsOut) {
    Queue<int> q;
    q.stop();

    int out = 42;
    EXPECT_FALSE(q.pop(out));
    EXPECT_EQ(out, 42);
}

TEST(QueueTest, StopDrainsRemainingElementsBeforeReturningFalse) {
    Queue<int> q;
    ASSERT_TRUE(q.push(1));
    ASSERT_TRUE(q.push(2));
    ASSERT_TRUE(q.push(3));
    q.stop();

    int out = 0;
    ASSERT_TRUE(q.pop(out));
    EXPECT_EQ(out, 1);
    ASSERT_TRUE(q.pop(out));
    EXPECT_EQ(out, 2);
    ASSERT_TRUE(q.pop(out));
    EXPECT_EQ(out, 3);
    EXPECT_FALSE(q.pop(out));
}

TEST(QueueTest, StopIsIdempotent) {
    Queue<int> q;
    q.stop();
    q.stop();

    int out = 0;
    EXPECT_FALSE(q.pop(out));
    EXPECT_FALSE(q.push(1));
}

// ---------- Блокировка и пробуждение ----------
// Паузы sleep_for нужны только, чтобы потоки успели дойти до wait.
// От тайминга результат не зависит: тест корректен при любом порядке.
// Зависание при регрессии ловится TIMEOUT в ctest.

TEST(QueueTest, StopWakesAllBlockedConsumers) {
    Queue<int> q;
    constexpr int kBlocked = 3;
    std::atomic<int> returned_false{0};

    std::vector<std::thread> threads;
    for (int i = 0; i < kBlocked; ++i) {
        threads.emplace_back([&q, &returned_false] {
            int out = 0;
            if (!q.pop(out)) {
                returned_false.fetch_add(1);
            }
        });
    }

    std::this_thread::sleep_for(50ms);
    q.stop();
    for (auto& t : threads) {
        t.join();
    }
    EXPECT_EQ(returned_false.load(), kBlocked);
}

TEST(QueueTest, BlockedPopReceivesLaterPush) {
    Queue<int> q;
    int received = 0;
    bool ok = false;

    std::thread consumer([&] { ok = q.pop(received); });

    std::this_thread::sleep_for(50ms);
    ASSERT_TRUE(q.push(7));
    consumer.join();

    EXPECT_TRUE(ok);
    EXPECT_EQ(received, 7);
}

// ---------- Конкурентность (основной тест под TSan) ----------

TEST(QueueTest, ManyProducersManyConsumersLoseNothingAndKeepPerProducerOrder) {
    Queue<std::uint32_t> q;
    std::vector<std::vector<std::uint32_t>> received(kConsumers);

    std::vector<std::thread> consumers;
    for (std::uint32_t c = 0; c < kConsumers; ++c) {
        consumers.emplace_back([&q, &received, c] {
            std::uint32_t value = 0;
            while (q.pop(value)) {
                received[c].push_back(value);  // received[c] принадлежит только этому потоку
            }
        });
    }

    std::vector<std::thread> producers;
    for (std::uint32_t p = 0; p < kProducers; ++p) {
        producers.emplace_back([&q, p] {
            for (std::uint32_t i = 0; i < kPerProducer; ++i) {
                const bool pushed = q.push(p * kPerProducer + i);
                EXPECT_TRUE(pushed);
            }
        });
    }

    for (auto& t : producers) {
        t.join();
    }
    q.stop();  // потребители дренируют остаток и выходят
    for (auto& t : consumers) {
        t.join();
    }

    // Порядок: один потребитель видит элементы одного продюсера строго по возрастанию,
    // потому что очередь FIFO, а продюсер кладёт их последовательно.
    for (const auto& per_consumer : received) {
        std::vector<std::int64_t> last(kProducers, -1);
        for (const std::uint32_t value : per_consumer) {
            const std::uint32_t producer = value / kPerProducer;
            const auto index = static_cast<std::int64_t>(value % kPerProducer);
            ASSERT_LT(producer, kProducers);
            ASSERT_GT(index, last[producer]);
            last[producer] = index;
        }
    }

    // Целостность: каждое значение получено ровно один раз, ничего не потеряно и не задублировано.
    std::vector<std::uint32_t> merged;
    for (const auto& per_consumer : received) {
        merged.insert(merged.end(), per_consumer.begin(), per_consumer.end());
    }
    std::sort(merged.begin(), merged.end());

    std::vector<std::uint32_t> expected(kProducers * kPerProducer);
    std::iota(expected.begin(), expected.end(), 0u);

    EXPECT_EQ(merged.size(), expected.size());
    EXPECT_TRUE(merged == expected);  // не EXPECT_EQ: при ошибке напечатал бы 80 тысяч чисел
}

// ---------- Работа с Log (владеет promise) ----------

TEST(QueueLogTest, FailedPushKeepsLogAndPromiseAlive) {
    Queue<Log> q;
    q.stop();

    Log log;
    log.message = "fatal message";
    log.done = std::make_shared<std::promise<void>>();
    std::future<void> future = log.done->get_future();

    EXPECT_FALSE(q.push(std::move(log)));

    // Log остался у вызывающего целым.
    EXPECT_EQ(log.message, "fatal message");  // NOLINT(bugprone-use-after-move)
    ASSERT_NE(log.done, nullptr);             // NOLINT(bugprone-use-after-move)
    // Если бы push уничтожил Log, promise умер бы без set_value, и future стал бы
    // готов с broken_promise.
    EXPECT_EQ(future.wait_for(0ms), std::future_status::timeout);
}

TEST(QueueLogTest, PopTransfersPromiseToConsumer) {
    Queue<Log> q;

    Log log;
    log.message = "to writer";
    log.queue_number = 5;
    log.done = std::make_shared<std::promise<void>>();
    std::future<void> future = log.done->get_future();
    ASSERT_TRUE(q.push(std::move(log)));

    Log out;
    ASSERT_TRUE(q.pop(out));
    EXPECT_EQ(out.message, "to writer");
    EXPECT_EQ(out.queue_number, 5u);
    ASSERT_NE(out.done, nullptr);

    out.done->set_value();
    ASSERT_EQ(future.wait_for(1s), std::future_status::ready);
    EXPECT_NO_THROW(future.get());  // set_value, а не broken_promise
}

}  // namespace
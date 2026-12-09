#include <gtest/gtest.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <thread>
#include <type_traits>
#include <utility>

#include "async_logger/message.hpp"
#include "async_logger/sink.hpp"

namespace {

using async_logger::Message;
using async_logger::SinkBase;

static_assert(std::is_abstract_v<SinkBase>);
static_assert(std::has_virtual_destructor_v<SinkBase>);
static_assert(!std::is_copy_constructible_v<SinkBase>);
static_assert(!std::is_copy_assignable_v<SinkBase>);
static_assert(!std::is_move_constructible_v<SinkBase>);
static_assert(!std::is_move_assignable_v<SinkBase>);
static_assert(noexcept(std::declval<SinkBase&>().write(std::declval<const Message&>())));
static_assert(noexcept(std::declval<SinkBase&>().flush()));
static_assert(noexcept(std::declval<const SinkBase&>().write_errors()));

// Минимальная реализация: открывает protected record_error() для тестов.
class TestSink final : public SinkBase {
public:
    bool write(const Message& /*message*/) noexcept override { return true; }
    bool flush() noexcept override { return true; }

    void AddError() noexcept { record_error(); }
};

// Фиксирует факт вызова деструктора наследника через указатель на базу.
class DestructionProbe final : public SinkBase {
public:
    explicit DestructionProbe(bool& destroyed) noexcept : destroyed_(destroyed) {}
    ~DestructionProbe() override { destroyed_ = true; }

    bool write(const Message& /*message*/) noexcept override { return true; }
    bool flush() noexcept override { return true; }

private:
    bool& destroyed_;
};

TEST(SinkBaseTest, NewSinkHasNoErrors) {
    const TestSink sink;
    EXPECT_EQ(sink.write_errors(), 0u);
}

TEST(SinkBaseTest, RecordErrorIncrementsCounterByOne) {
    TestSink sink;
    sink.AddError();
    EXPECT_EQ(sink.write_errors(), 1u);
    sink.AddError();
    sink.AddError();
    EXPECT_EQ(sink.write_errors(), 3u);
}

TEST(SinkBaseTest, DeletingThroughBasePointerRunsDerivedDestructor) {
    bool destroyed = false;
    std::unique_ptr<SinkBase> sink = std::make_unique<DestructionProbe>(destroyed);
    EXPECT_FALSE(destroyed);

    sink.reset();
    EXPECT_TRUE(destroyed);
}

// Счётчик читают из любого потока, пока писатель его увеличивает (основной тест под TSan).
TEST(SinkBaseConcurrencyTest, ErrorsCanBeReadWhileWriterRecords) {
    constexpr std::uint64_t kErrors = 50'000;
    TestSink sink;
    std::atomic<bool> done{false};

    std::thread observer([&sink, &done] {
        std::uint64_t previous = 0;
        while (!done.load()) {
            const std::uint64_t current = sink.write_errors();
            EXPECT_GE(current, previous);  // счётчик не убывает
            previous = current;
        }
    });

    for (std::uint64_t i = 0; i < kErrors; ++i) {
        sink.AddError();
    }
    done.store(true);
    observer.join();

    EXPECT_EQ(sink.write_errors(), kErrors);
}

}  // namespace
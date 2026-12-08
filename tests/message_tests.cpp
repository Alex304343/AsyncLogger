#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "async_logger/log_level.hpp"
#include "async_logger/message.hpp"

namespace {

using async_logger::LogLevel;
using async_logger::Message;
using namespace std::chrono_literals;

// ---------- Базовая инициализация и поля ----------

TEST(MessageTest, DefaultConstructedMessageHasExpectedDefaults) {
    const Message msg;

    EXPECT_TRUE(msg.body.empty());
    EXPECT_EQ(msg.queue_number, 0u);
    EXPECT_EQ(msg.level, LogLevel::kInfo);
    EXPECT_EQ(msg.done, nullptr);
}

TEST(MessageTest, FieldsStoreAssignedValues) {
    auto promise = std::make_shared<std::promise<void>>();

    Message msg;
    msg.body = "formatted line\n";
    msg.queue_number = 42u;
    msg.level = LogLevel::kError;
    msg.done = promise;

    EXPECT_EQ(msg.body, "formatted line\n");
    EXPECT_EQ(msg.queue_number, 42u);
    EXPECT_EQ(msg.level, LogLevel::kError);
    EXPECT_EQ(msg.done, promise);
}

TEST(MessageTest, FormattingFailureKeepsEmptyBodyWithQueueNumberAndDone) {
    // Контракт: при сбое форматирования тело пустое, но номер и done сохраняются.
    Message msg;
    msg.queue_number = 17u;
    msg.level = LogLevel::kFatal;
    msg.done = std::make_shared<std::promise<void>>();
    std::future<void> future = msg.done->get_future();

    EXPECT_TRUE(msg.body.empty());
    EXPECT_EQ(msg.queue_number, 17u);
    ASSERT_NE(msg.done, nullptr);

    msg.done->set_value();
    ASSERT_EQ(future.wait_for(1s), std::future_status::ready);
    EXPECT_NO_THROW(future.get());
}

// ---------- Перемещение, копирование и хранение в Buffer ----------

TEST(MessageTest, TypeTraitsSupportNothrowMoveInOptional) {
    EXPECT_TRUE(std::is_nothrow_move_constructible_v<Message>);
    EXPECT_TRUE(std::is_nothrow_move_assignable_v<Message>);
    EXPECT_TRUE(std::is_nothrow_move_constructible_v<std::optional<Message>>);
    EXPECT_TRUE(std::is_nothrow_move_assignable_v<std::optional<Message>>);
    EXPECT_TRUE(std::is_copy_constructible_v<Message>);
    EXPECT_TRUE(std::is_copy_assignable_v<Message>);
}

TEST(MessageTest, MoveConstructorTransfersFieldsAndPromiseOwnership) {
    Message src;
    src.body = "moved message";
    src.queue_number = 99u;
    src.level = LogLevel::kFatal;
    src.done = std::make_shared<std::promise<void>>();
    std::future<void> future = src.done->get_future();

    Message dst(std::move(src));

    EXPECT_EQ(dst.body, "moved message");
    EXPECT_EQ(dst.queue_number, 99u);
    EXPECT_EQ(dst.level, LogLevel::kFatal);
    ASSERT_NE(dst.done, nullptr);

    EXPECT_EQ(src.done, nullptr);  // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(future.wait_for(0ms), std::future_status::timeout);

    dst.done->set_value();
    ASSERT_EQ(future.wait_for(1s), std::future_status::ready);
    EXPECT_NO_THROW(future.get());
}

TEST(MessageTest, MoveAssignmentTransfersFieldsAndPromiseOwnership) {
    Message src;
    src.body = "assigned message";
    src.queue_number = 55u;
    src.level = LogLevel::kError;
    src.done = std::make_shared<std::promise<void>>();
    std::future<void> future = src.done->get_future();

    Message dst;
    dst.body = "old";
    dst.queue_number = 1u;

    dst = std::move(src);

    EXPECT_EQ(dst.body, "assigned message");
    EXPECT_EQ(dst.queue_number, 55u);
    EXPECT_EQ(dst.level, LogLevel::kError);
    ASSERT_NE(dst.done, nullptr);

    EXPECT_EQ(src.done, nullptr);  // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(future.wait_for(0ms), std::future_status::timeout);

    dst.done->set_value();
    ASSERT_EQ(future.wait_for(1s), std::future_status::ready);
    EXPECT_NO_THROW(future.get());
}

TEST(MessageTest, CopySharesPromiseOwnership) {
    std::future<void> future;
    Message copy;

    {
        Message original;
        original.body = "shared";
        original.queue_number = 3u;
        original.level = LogLevel::kFatal;
        original.done = std::make_shared<std::promise<void>>();
        future = original.done->get_future();

        copy = original;
        EXPECT_EQ(original.done.use_count(), 2);
    }

    ASSERT_NE(copy.done, nullptr);
    EXPECT_EQ(copy.done.use_count(), 1);
    EXPECT_EQ(future.wait_for(0ms), std::future_status::timeout);

    copy.done->set_value();
    ASSERT_EQ(future.wait_for(1s), std::future_status::ready);
    EXPECT_NO_THROW(future.get());
}

TEST(MessageTest, VectorOfOptionalReallocatesWithoutBreakingPromise) {
    std::vector<std::optional<Message>> slots;
    slots.reserve(1);

    Message msg;
    msg.body = "fatal";
    msg.queue_number = 0u;
    msg.level = LogLevel::kFatal;
    msg.done = std::make_shared<std::promise<void>>();
    std::future<void> future = msg.done->get_future();

    slots.emplace_back(std::move(msg));
    const std::size_t initial_capacity = slots.capacity();

    // Вынуждаем vector переаллоцировать память и переместить optional<Message>.
    for (std::size_t i = 1; i <= initial_capacity * 4; ++i) {
        Message filler;
        filler.queue_number = i;
        slots.emplace_back(std::move(filler));
    }

    EXPECT_GT(slots.capacity(), initial_capacity);
    ASSERT_TRUE(slots[0].has_value());
    EXPECT_EQ(slots[0]->body, "fatal");
    ASSERT_NE(slots[0]->done, nullptr);
    EXPECT_EQ(future.wait_for(0ms), std::future_status::timeout);

    slots[0]->done->set_value();
    ASSERT_EQ(future.wait_for(1s), std::future_status::ready);
    EXPECT_NO_THROW(future.get());
}

// ---------- Контракт done (promise / future) ----------

TEST(MessageTest, DestroyingMessageWithoutSetValueBreaksPromise) {
    std::future<void> future;

    {
        Message msg;
        msg.level = LogLevel::kFatal;
        msg.done = std::make_shared<std::promise<void>>();
        future = msg.done->get_future();

        EXPECT_EQ(future.wait_for(0ms), std::future_status::timeout);
    }

    ASSERT_EQ(future.wait_for(0ms), std::future_status::ready);
    try {
        future.get();
        FAIL() << "Expected std::future_error with broken_promise";
    } catch (const std::future_error& e) {
        EXPECT_EQ(e.code(), std::future_errc::broken_promise);
    }
}

TEST(MessageTest, ResettingOptionalMessageWithoutSetValueBreaksPromise) {
    Message msg;
    msg.level = LogLevel::kFatal;
    msg.done = std::make_shared<std::promise<void>>();
    std::future<void> future = msg.done->get_future();

    std::optional<Message> slot(std::move(msg));
    EXPECT_EQ(future.wait_for(0ms), std::future_status::timeout);

    slot.reset();

    ASSERT_EQ(future.wait_for(0ms), std::future_status::ready);
    EXPECT_THROW(future.get(), std::future_error);
}

TEST(MessageTest, OverwritingMessageWithUnfulfilledDoneBreaksPreviousPromise) {
    Message msg;
    msg.level = LogLevel::kFatal;
    msg.done = std::make_shared<std::promise<void>>();
    std::future<void> old_future = msg.done->get_future();

    Message replacement;
    replacement.body = "next";
    replacement.queue_number = 2u;

    msg = std::move(replacement);

    ASSERT_EQ(old_future.wait_for(0ms), std::future_status::ready);
    EXPECT_THROW(old_future.get(), std::future_error);
    EXPECT_EQ(msg.done, nullptr);
}

}  // namespace
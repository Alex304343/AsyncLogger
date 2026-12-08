#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "async_logger/log.hpp"
#include "async_logger/log_level.hpp"

namespace {

using async_logger::Log;
using async_logger::LogLevel;
using namespace std::chrono_literals;

// ---------- Базовая инициализация и поля ----------

TEST(LogTest, DefaultConstructedLogHasExpectedDefaults) {
    const Log log;

    EXPECT_EQ(log.level, LogLevel::kInfo);
    EXPECT_EQ(log.time, std::chrono::system_clock::time_point{});
    EXPECT_EQ(log.thread_id, 0u);
    EXPECT_TRUE(log.message.empty());
    EXPECT_EQ(log.queue_number, 0u);
    EXPECT_EQ(log.done, nullptr);
}

TEST(LogTest, FieldsStoreAssignedValues) {
    const auto now = std::chrono::system_clock::now();
    const auto loc = std::source_location::current();
    auto promise = std::make_shared<std::promise<void>>();

    Log log;
    log.level = LogLevel::kFatal;
    log.time = now;
    log.thread_id = 42u;
    log.location = loc;
    log.message = "fatal error";
    log.queue_number = 100500u;
    log.done = promise;

    EXPECT_EQ(log.level, LogLevel::kFatal);
    EXPECT_EQ(log.time, now);
    EXPECT_EQ(log.thread_id, 42u);
    EXPECT_EQ(log.location.line(), loc.line());
    EXPECT_EQ(log.location.column(), loc.column());
    EXPECT_EQ(std::string_view(log.location.file_name()), std::string_view(loc.file_name()));
    EXPECT_EQ(std::string_view(log.location.function_name()),
              std::string_view(loc.function_name()));
    EXPECT_EQ(log.message, "fatal error");
    EXPECT_EQ(log.queue_number, 100500u);
    EXPECT_EQ(log.done, promise);
}

// ---------- Перемещение и копирование ----------

TEST(LogTest, TypeTraitsSupportNothrowMove) {
    EXPECT_TRUE(std::is_nothrow_move_constructible_v<Log>);
    EXPECT_TRUE(std::is_nothrow_move_assignable_v<Log>);
    EXPECT_TRUE(std::is_copy_constructible_v<Log>);
    EXPECT_TRUE(std::is_copy_assignable_v<Log>);
}

TEST(LogTest, MoveConstructorTransfersFieldsAndPromiseOwnership) {
    const auto now = std::chrono::system_clock::now();
    const auto loc = std::source_location::current();

    Log src;
    src.level = LogLevel::kFatal;
    src.time = now;
    src.thread_id = 7u;
    src.location = loc;
    src.message = "moved payload";
    src.queue_number = 99u;
    src.done = std::make_shared<std::promise<void>>();
    std::future<void> future = src.done->get_future();

    Log dst(std::move(src));

    EXPECT_EQ(dst.level, LogLevel::kFatal);
    EXPECT_EQ(dst.time, now);
    EXPECT_EQ(dst.thread_id, 7u);
    EXPECT_EQ(dst.location.line(), loc.line());
    EXPECT_EQ(dst.message, "moved payload");
    EXPECT_EQ(dst.queue_number, 99u);
    ASSERT_NE(dst.done, nullptr);

    // Перемещение забрало владение shared_ptr, но сам promise не был разрушен.
    EXPECT_EQ(src.done, nullptr);  // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(future.wait_for(0ms), std::future_status::timeout);

    dst.done->set_value();
    ASSERT_EQ(future.wait_for(1s), std::future_status::ready);
    EXPECT_NO_THROW(future.get());
}

TEST(LogTest, MoveAssignmentTransfersFieldsAndPromiseOwnership) {
    const auto now = std::chrono::system_clock::now();

    Log src;
    src.level = LogLevel::kFatal;
    src.time = now;
    src.thread_id = 12u;
    src.message = "assigned payload";
    src.queue_number = 55u;
    src.done = std::make_shared<std::promise<void>>();
    std::future<void> future = src.done->get_future();

    Log dst;
    dst.message = "old";
    dst.queue_number = 1u;

    dst = std::move(src);

    EXPECT_EQ(dst.level, LogLevel::kFatal);
    EXPECT_EQ(dst.time, now);
    EXPECT_EQ(dst.thread_id, 12u);
    EXPECT_EQ(dst.message, "assigned payload");
    EXPECT_EQ(dst.queue_number, 55u);
    ASSERT_NE(dst.done, nullptr);

    EXPECT_EQ(src.done, nullptr);  // NOLINT(bugprone-use-after-move)
    EXPECT_EQ(future.wait_for(0ms), std::future_status::timeout);

    dst.done->set_value();
    ASSERT_EQ(future.wait_for(1s), std::future_status::ready);
    EXPECT_NO_THROW(future.get());
}

TEST(LogTest, CopySharesPromiseOwnership) {
    std::future<void> future;
    Log copy;

    {
        Log original;
        original.level = LogLevel::kFatal;
        original.message = "shared";
        original.done = std::make_shared<std::promise<void>>();
        future = original.done->get_future();

        copy = original;
        EXPECT_EQ(original.done.use_count(), 2);
    }

    // original уничтожен, но copy всё ещё удерживает promise.
    ASSERT_NE(copy.done, nullptr);
    EXPECT_EQ(copy.done.use_count(), 1);
    EXPECT_EQ(future.wait_for(0ms), std::future_status::timeout);

    copy.done->set_value();
    ASSERT_EQ(future.wait_for(1s), std::future_status::ready);
    EXPECT_NO_THROW(future.get());
}

// ---------- Контракт done (promise / future) ----------

TEST(LogTest, DestroyingLogWithoutSetValueBreaksPromise) {
    std::future<void> future;

    {
        Log log;
        log.level = LogLevel::kFatal;
        log.message = "dropped fatal log";
        log.done = std::make_shared<std::promise<void>>();
        future = log.done->get_future();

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

TEST(LogTest, OverwritingLogWithUnfulfilledDoneBreaksPreviousPromise) {
    Log log;
    log.level = LogLevel::kFatal;
    log.done = std::make_shared<std::promise<void>>();
    std::future<void> old_future = log.done->get_future();

    Log replacement;
    replacement.level = LogLevel::kInfo;
    replacement.message = "next";

    log = std::move(replacement);

    ASSERT_EQ(old_future.wait_for(0ms), std::future_status::ready);
    EXPECT_THROW(old_future.get(), std::future_error);
    EXPECT_EQ(log.done, nullptr);
}

}  // namespace
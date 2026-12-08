#include <gtest/gtest.h>

#include <cstdint>
#include <string_view>
#include <type_traits>

#include "async_logger/log_level.hpp"

namespace {

using async_logger::LogLevel;
using async_logger::ToString;

// ---------- Значения и порядок уровней ----------

TEST(LogLevelTest, UnderlyingTypeIsUint8) {
    constexpr bool kIsUint8 = std::is_same_v<std::underlying_type_t<LogLevel>, std::uint8_t>;
    EXPECT_TRUE(kIsUint8);
}

TEST(LogLevelTest, LevelsHaveExpectedNumericValuesAndOrder) {
    EXPECT_EQ(static_cast<std::uint8_t>(LogLevel::kDebug), 0u);
    EXPECT_EQ(static_cast<std::uint8_t>(LogLevel::kInfo), 1u);
    EXPECT_EQ(static_cast<std::uint8_t>(LogLevel::kWarning), 2u);
    EXPECT_EQ(static_cast<std::uint8_t>(LogLevel::kError), 3u);
    EXPECT_EQ(static_cast<std::uint8_t>(LogLevel::kFatal), 4u);

    // Порядок используется для сравнения порогов (например, flush на kError и выше).
    EXPECT_LT(LogLevel::kDebug, LogLevel::kInfo);
    EXPECT_LT(LogLevel::kInfo, LogLevel::kWarning);
    EXPECT_LT(LogLevel::kWarning, LogLevel::kError);
    EXPECT_LT(LogLevel::kError, LogLevel::kFatal);
}

// ---------- Преобразование в строку ----------

TEST(LogLevelTest, ToStringReturnsExpectedNamesForAllKnownLevels) {
    EXPECT_EQ(ToString(LogLevel::kDebug), "DEBUG");
    EXPECT_EQ(ToString(LogLevel::kInfo), "INFO");
    EXPECT_EQ(ToString(LogLevel::kWarning), "WARNING");
    EXPECT_EQ(ToString(LogLevel::kError), "ERROR");
    EXPECT_EQ(ToString(LogLevel::kFatal), "FATAL");
}

TEST(LogLevelTest, ToStringReturnsUnknownForOutOfRangeValues) {
    EXPECT_EQ(ToString(static_cast<LogLevel>(5)), "UNKNOWN");
    EXPECT_EQ(ToString(static_cast<LogLevel>(255)), "UNKNOWN");
}

TEST(LogLevelTest, ToStringIsConstexprAndNoexcept) {
    constexpr std::string_view kDebugName = ToString(LogLevel::kDebug);
    constexpr std::string_view kFatalName = ToString(LogLevel::kFatal);
    constexpr std::string_view kUnknownName = ToString(static_cast<LogLevel>(99));

    EXPECT_EQ(kDebugName, "DEBUG");
    EXPECT_EQ(kFatalName, "FATAL");
    EXPECT_EQ(kUnknownName, "UNKNOWN");
    EXPECT_TRUE(noexcept(ToString(LogLevel::kInfo)));
}

}  // namespace
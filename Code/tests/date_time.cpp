#include <common/DateTime.h>

#include <cmath>
#include <limits>

#include <catch2/catch.hpp>

// AUD-NET-05: the join-time calendar comes from an untrusted client.

namespace
{
TimeModel MakeTime(uint32_t aYear, uint32_t aMonth, uint32_t aDay, float aHour)
{
    TimeModel model;
    model.Year = aYear;
    model.Month = aMonth;
    model.Day = aDay;
    model.Time = aHour;
    return model;
}
} // namespace

TEST_CASE("Calendar plausibility rejects forged join times", "[calendar]")
{
    REQUIRE(MakeTime(201, 7, 17, 8.5f).IsPlausibleCalendarTime());
    REQUIRE(MakeTime(201, 0, 1, 0.f).IsPlausibleCalendarTime());
    REQUIRE(MakeTime(201, 11, 31, 24.f).IsPlausibleCalendarTime());
    REQUIRE(TimeModel{}.IsPlausibleCalendarTime());

    REQUIRE_FALSE(MakeTime(201, 12, 1, 8.f).IsPlausibleCalendarTime());
    REQUIRE_FALSE(MakeTime(201, 0xFFFFFFFFu, 1, 8.f).IsPlausibleCalendarTime());
    REQUIRE_FALSE(MakeTime(201, 0, 32, 8.f).IsPlausibleCalendarTime());
    REQUIRE_FALSE(MakeTime(TimeModel::kMaxPlausibleYear + 1, 0, 1, 8.f).IsPlausibleCalendarTime());
    REQUIRE_FALSE(MakeTime(201, 0, 1, -1.f).IsPlausibleCalendarTime());
    REQUIRE_FALSE(MakeTime(201, 0, 1, 24.5f).IsPlausibleCalendarTime());
    REQUIRE_FALSE(MakeTime(201, 0, 1, std::numeric_limits<float>::quiet_NaN()).IsPlausibleCalendarTime());
    REQUIRE_FALSE(MakeTime(201, 0, 1, std::numeric_limits<float>::infinity()).IsPlausibleCalendarTime());
}

TEST_CASE("Calendar day count uses constant-time month offsets", "[calendar]")
{
    const uint32_t cMonthLengths[12] = {31u, 28u, 31u, 30u, 31u, 30u, 31u, 31u, 30u, 31u, 30u, 31u};

    for (uint32_t month = 0; month < 12; ++month)
    {
        // Reference: the previous implementation summed the month lengths one by one.
        float expected = 201.f * 365.f;
        for (uint32_t i = 0; i < month; ++i)
            expected += static_cast<float>(cMonthLengths[i]);
        expected += 5.f + 6.f / 24.f;

        const DateTime cDate(MakeTime(201, month, 5, 6.f));
        REQUIRE(cDate.GetTimeInDays() == expected);
        REQUIRE(DateTime::GetNumberOfDaysByMonthIndex(month) == cMonthLengths[month]);
    }

    // Out-of-range months no longer loop billions of times or index the table negatively.
    const DateTime cForged(MakeTime(0, 0xFFFFFFFFu, 0, 0.f));
    REQUIRE(std::isfinite(cForged.GetTimeInDays()));
    REQUIRE(DateTime::GetNumberOfDaysByMonthIndex(0x80000000u) == cMonthLengths[0x80000000u % 12u]);
}

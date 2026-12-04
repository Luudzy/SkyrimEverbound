#pragma once

#include <cstdint>

#include <TiltedCore/Buffer.hpp>

using TiltedPhoques::Buffer;

struct TimeModel
{
    // Default time: 01/01/01 at 12:00
    float TimeScale = 20.f;
    float Time = 12.f;
    uint32_t Year = 1;
    uint32_t Month = 1;
    uint32_t Day = 1;

    // Bounds for a calendar value received from an untrusted peer (AUD-NET-05). Skyrim's GameMonth is 0-11 and GameDay
    // 1-31; the year bound only rejects absurd values that would dominate the furthest-date comparison.
    static constexpr uint32_t kMaxPlausibleYear = 100000;

    // True when Month, Day, Year and Time are within Skyrim's calendar ranges and Time is finite. TimeScale is not
    // checked because the server never adopts a client's time scale.
    [[nodiscard]] bool IsPlausibleCalendarTime() const noexcept;

    void Serialize(TiltedPhoques::Buffer::Writer& aWriter) const noexcept;
    void Deserialize(TiltedPhoques::Buffer::Reader& aReader) noexcept;

    bool operator==(const TimeModel& achRhs) const noexcept { return TimeScale == achRhs.TimeScale && Time == achRhs.Time && Day == achRhs.Day && Month == achRhs.Month && Year == achRhs.Year; }
    bool operator!=(const TimeModel& achRhs) const noexcept { return !this->operator==(achRhs); }
};

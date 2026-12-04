#include "DateTime.h"
#include <cmath>

bool DateTime::operator==(const DateTime& other) const
{
    return m_timeModel == other.m_timeModel;
}

const uint32_t cDayLengthArray[12] = {31u, 28u, 31u, 30u, 31u, 30u, 31u, 31u, 30u, 31u, 30u, 31u};

// Days elapsed before the start of each month, so GetTimeInDays does not loop Month times (AUD-NET-05).
const uint32_t cDaysBeforeMonthArray[12] = {0u, 31u, 59u, 90u, 120u, 151u, 181u, 212u, 243u, 273u, 304u, 334u};

uint32_t DateTime::GetNumberOfDaysByMonthIndex(const uint32_t aIndex) noexcept
{
    // Unsigned so an out-of-range month can never produce a negative array index.
    return cDayLengthArray[aIndex % 12u];
}

void DateTime::Update(uint64_t aDeltaTick)
{
    m_timeModel.Time += GetDeltaTime(aDeltaTick);

    m_timeModel.Day += static_cast<uint32_t>(m_timeModel.Time / 24.f);
    m_timeModel.Time = std::fmod(m_timeModel.Time, 24.f);

    while (m_timeModel.Day > GetNumberOfDaysByMonthIndex(m_timeModel.Month))
    {
        m_timeModel.Day -= GetNumberOfDaysByMonthIndex(m_timeModel.Month);
        m_timeModel.Month++;
    }
    m_timeModel.Year += m_timeModel.Month / 12;
    m_timeModel.Month %= 12;
}

float DateTime::GetDeltaTime(uint64_t aDeltaTick) const noexcept
{
    float deltaSeconds = static_cast<float>(aDeltaTick) / 1000.f;
    return (deltaSeconds * (m_timeModel.TimeScale * 0.00027777778f));
}

float DateTime::GetTimeInDays() const noexcept
{
    float totalDays = static_cast<float>(m_timeModel.Year) * 365.f;
    // Identical to summing the month lengths for Month < 12; a larger month counts whole years in constant time.
    totalDays += static_cast<float>(m_timeModel.Month / 12u) * 365.f;
    totalDays += static_cast<float>(cDaysBeforeMonthArray[m_timeModel.Month % 12u]);
    totalDays += m_timeModel.Day;
    totalDays += (m_timeModel.Time / 24.f);
    return totalDays;
}

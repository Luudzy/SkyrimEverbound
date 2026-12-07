#include "TESContainer.h"

int64_t TESContainer::GetItemCount(TESForm* apItem) const noexcept
{
    if (!apItem)
        return 0;

    TP_THIS_FUNCTION(TGetItemCount, int32_t, const TESContainer, TESForm*);

    POINTER_SKYRIMSE(TGetItemCount, s_getItemCount, 14529);
    if (!s_getItemCount.Get())
        return 0;

    return static_cast<int64_t>(TiltedPhoques::ThisCall(s_getItemCount, this, apItem));
}

#include "TESWorldSpace.h"

#include <ActorNativeGuard.h>
#include <cstddef>

namespace
{
struct BGSSaveLoadGame
{
    uint8_t pad0[0x340];
    uint32_t flags;
};

static_assert(offsetof(BGSSaveLoadGame, flags) == 0x340);
} // namespace

TESObjectCELL* TESWorldSpace::LoadCell(int32_t aXCoordinate, int32_t aYCoordinate) noexcept
{
    TP_THIS_FUNCTION(TLoadCell, TESObjectCELL*, TESWorldSpace, int32_t aXCoordinate, int32_t aYCoordinate);
    TP_THIS_FUNCTION(TInitDeferredForms, void, BGSSaveLoadGame, bool aUnk);
    using TPromoteTasks = void();

    POINTER_SKYRIMSE(TLoadCell, s_loadCell, 20460);
    POINTER_SKYRIMSE(TPromoteTasks, s_pausePromoteTasks, 13333);
    POINTER_SKYRIMSE(TPromoteTasks, s_resumePromoteTasks, 13334);
    POINTER_SKYRIMSE(TInitDeferredForms, s_initDeferredForms, 35567);
    POINTER_SKYRIMSE(BGSSaveLoadGame*, s_saveLoadGame, 403330);

    // Loading a cell queues its references' saved changes on BGSSaveLoadGame without a lock, and
    // QueuedPromoteReferencesTasks drain that queue on worker threads. Verified on SE 1.7.104.0
    // (13333/13334, 35567, 403330, flags +0x340; adapted from TiltedEvolutionScriptFixes f1554ea6):
    // pause promote tasks and flush deferred forms before resuming so freed references cannot remain queued.
    auto* const pLoadCell = s_loadCell.Get();
    if (!pLoadCell)
        return nullptr;

    auto* const pPause = s_pausePromoteTasks.Get();
    auto* const pResume = s_resumePromoteTasks.Get();
    const bool cPaused = pPause && pResume;
    if (cPaused)
        pPause();

    TESObjectCELL* pCell = TiltedPhoques::ThisCall(pLoadCell, this, aXCoordinate, aYCoordinate);

    BGSSaveLoadGame** const ppSaveLoadGame = s_saveLoadGame.Get();
    BGSSaveLoadGame* const pSaveLoadGame = ppSaveLoadGame ? *ppSaveLoadGame : nullptr;
    auto* const pInitDeferredForms = s_initDeferredForms.Get();
    if (pInitDeferredForms &&
        ActorNativeGuard::ShouldInitDeferredFormsAfterLoadCell(
            pSaveLoadGame != nullptr, pSaveLoadGame ? pSaveLoadGame->flags : 0u))
    {
        TiltedPhoques::ThisCall(pInitDeferredForms, pSaveLoadGame, false);
    }

    if (cPaused)
        pResume();

    return pCell;
}

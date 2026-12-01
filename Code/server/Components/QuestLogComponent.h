#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <Structs/QuestLog.h>
#include <QuestEntityRegistry.h>

struct QuestLogComponent
{
    QuestLog QuestContent;
    QuestEntityRegistry::QuestRun SoloMq104Run;
};

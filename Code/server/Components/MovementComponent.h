#pragma once

#ifndef TP_INTERNAL_COMPONENTS_GUARD
#error Include Components.h instead
#endif

#include <Structs/AnimationVariables.h>

struct MovementComponent
{
    uint64_t Tick;
    // Zero until a capture tick has been accepted for this actor's current ownership epoch.
    uint32_t CaptureEpoch{};
    glm::vec3 Position;
    glm::vec3 Rotation;
    AnimationVariables Variables;
    float Direction;
    // Cell and worldspace sampled together with Position, so consumers (e.g. /tp) never pair a new cell with old coordinates.
    GameId PositionCell{};
    GameId PositionWorldSpace{};
};

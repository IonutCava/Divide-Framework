// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_PLANT_FOOT_H_
#define DVD_PLANT_FOOT_H_

namespace Divide
{

/// Where a plant meets the ground
struct PlantFoot
{
    float3 _position{ 0.f, 0.f, 0.f };
    F32 _growth{ 1.f }; ///< Its size as a multiple of its mesh's scale
    U32 _mesh{ 0u };    ///< The number of its `<treeMeshN>`, counted from zero
};

} // namespace Divide

#endif //DVD_PLANT_FOOT_H_

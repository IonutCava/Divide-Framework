// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_CARD_LOD_H_
#define DVD_CARD_LOD_H_

#include "Geometry/Importer/Headers/MeshImporter.h"

namespace Divide::Import
{
    /// Part of the cards each level keeps. LoD 0 keeps them all.
    constexpr std::array<F32, MAX_LOD_LEVELS> CARD_LOD_SHARES{ 1.f, 0.5f, 0.25f, 0.125f };
    constexpr F32 MAX_CARD_LOD_FULLNESS = 3.f; ///< With more, the first level would keep every card
    /// A connected piece with more triangles than this is not a card. It keeps its simplified levels.
    constexpr size_t MAX_CARD_TRIANGLES = 32u;

    /// Reads the `<cardLoD>` element of a model's import settings (decision 0019): the materials whose submeshes are
    /// built from separate cards, how far kept cards may grow and how much card area far levels add.
    /// Without the element the settings name no material.
    [[nodiscard]] CardLoDSettings ReadCardLoDSettings( const XML::Node& importSettings, std::string_view source );

    /// What the settings add to the geometry cache name. Empty when they name no material. Change the version in it
    /// when BuildCardLoDs gives other levels for the same input.
    [[nodiscard]] string CardLoDCacheSuffix( const CardLoDSettings& settings );

    /// Replaces a submesh's levels past LoD 0 with fewer, larger cards, chosen evenly over the submesh. Levels are nested,
    /// so a coarser level never shows a card a finer one dropped. Copied vertices hold the larger cards. LoD 0 and its
    /// bounds stay as they are: a card that would grow out of LoD 0's box moves back inside. fullness is the
    /// coarsest level's card area as a multiple of LoD 0's; the levels before it step towards it. Returns the number of
    /// cards found, or 0 when none can be dropped and the levels are left as they were.
    size_t BuildCardLoDs( SubMeshData& subMesh, F32 maxScale, F32 fullness = 1.f );
} // namespace Divide::Import

#endif //DVD_CARD_LOD_H_

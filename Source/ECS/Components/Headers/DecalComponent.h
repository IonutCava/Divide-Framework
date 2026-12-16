/*
   Copyright (c) 2026 DIVIDE-Studio
   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_DECAL_COMPONENT_H_
#define DVD_DECAL_COMPONENT_H_

#include "SGNComponent.h"
#include "Rendering/Decals/Headers/DecalTypes.h"

namespace Divide
{
class DecalSystem;

/// The authored values of a decal and their validation. Each setter returns true when it changed the value.
class DecalSettings
{
public:
    /// Name of a definition descriptor in Paths::g_decalsLocation, without its extension
    [[nodiscard]] const Str<64>& definitionName() const noexcept { return _definitionName; }
    bool definitionName(std::string_view name);

    /// Box width, height and projection depth in metres, before the node's scale
    [[nodiscard]] const float3& size() const noexcept { return _size; }
    /// Ignored unless every axis is finite and positive; each axis is clamped to
    /// [Config::Decals::MIN_AUTHORED_SIZE, Config::Decals::MAX_AUTHORED_SIZE]
    bool size(const float3& value) noexcept;

    [[nodiscard]] const FColour3& tint() const noexcept { return _tint; }
    /// Ignored unless every channel is finite; each channel is clamped to [0, 1], as albedo is
    bool tint(const FColour3& value) noexcept;

    [[nodiscard]] F32 opacity() const noexcept { return _opacity; }
    /// Clamped to [0, 1]; ignored unless finite
    bool opacity(F32 value) noexcept;

    /// Cell of the definition's texture sheet, numbered left to right from the top row. Wraps past the last cell.
    [[nodiscard]] U16 variant() const noexcept { return _variant; }
    bool variant(U16 value) noexcept;

private:
    Str<64> _definitionName{};
    float3 _size{ 1.f, 1.f, 0.5f };
    FColour3 _tint{ 1.f, 1.f, 1.f };
    F32 _opacity{ 1.f };
    U16 _variant{ 0u };
};

/// An authored decal placement. The box is the node's world transform: it projects along the node's local -Z, and its size
/// in metres is the component size times the node's world scale. Author the orientation on the node with yaw, pitch and roll.
/// DecalSystem writes changes into the scene's DecalPool; the component itself never touches the pool. A component without a
/// definition name draws nothing. In editor builds a name the scene did not load is loaded after the frame that names it.
BEGIN_COMPONENT(Decal, ComponentType::DECAL)
    public:
        /// Called after every accepted field edit; definitionChanged is true when the definition name changed
        using SettingsChanged = std::function<void(bool definitionChanged)>;

        /// Registers the serialised editor fields over settings, so they can be exercised without a scene graph node
        static void RegisterFields(EditorComponent& editorComponent, DecalSettings& settings, const SettingsChanged& onChanged);

        DecalComponent(SceneGraphNode* parentSGN, PlatformContext& context);
        ~DecalComponent() override;

        [[nodiscard]] const DecalSettings& settings() const noexcept { return _settings; }

        void definitionName(std::string_view name);
        void size(const float3& value) noexcept;
        void tint(const FColour3& value) noexcept;
        void opacity(F32 value) noexcept;
        void variant(U16 value) noexcept;

        [[nodiscard]] bool enabled() const override;
                      void enabled(bool state) override;

        void OnData(const ECS::CustomEvent& data) override;

        class Attorney
        {
            /// True once per change; DecalSystem re-reads the component after taking it
            [[nodiscard]] static bool takeDirty(DecalComponent& comp) noexcept
            {
                return comp._dirty.exchange(false, std::memory_order_acq_rel);
            }
            [[nodiscard]] static U32& slot(DecalComponent& comp) noexcept { return comp._slot; }
            [[nodiscard]] static U16& definition(DecalComponent& comp) noexcept { return comp._definition; }
            [[nodiscard]] static bool& reportedMissingDefinition(DecalComponent& comp) noexcept { return comp._reportedMissingDefinition; }
            static void markDirty(DecalComponent& comp) noexcept { comp.markDirty(); }
            /// The editor's definition picker lists catalogue, which must outlive the component or be replaced first
            static void definitionCatalogue(DecalComponent& comp, const vector<Str<64>>& catalogue) { comp.definitionCatalogue(catalogue); }
            /// True once after the editor's rescan button was pressed
            [[nodiscard]] static bool takeRescanRequest(DecalComponent& comp) noexcept
            {
                return std::exchange(comp._rescanRequested, false);
            }

            friend class Divide::DecalSystem;
        };

    private:
        void onSettingsChanged(bool definitionChanged) noexcept;
        void markDirty() noexcept { _dirty.store(true, std::memory_order_release); }
        void registerPickerFields();
        void definitionCatalogue(const vector<Str<64>>& catalogue);
        /// The picker entry of the current definition name, or the entry count when the catalogue does not list it
        [[nodiscard]] U32 catalogueIndex() const noexcept;

    private:
        DecalSettings _settings{};
        /// The scene's definition files, for the editor's picker. Set by DecalSystem; null until then.
        const vector<Str<64>>* _definitionCatalogue{ nullptr };
        /// Store slot while registered, Decals::INVALID_SLOT otherwise. Owned by DecalSystem.
        U32 _slot{ Decals::INVALID_SLOT };
        /// Pool definition index resolved from the name. Owned by DecalSystem; a definition name change resets it.
        U16 _definition{ Decals::INVALID_DEFINITION };
        /// Set by field edits, transform updates and activation changes, which can arrive on worker threads
        std::atomic_bool _dirty{ true };
        bool _reportedMissingDefinition{ false };
        /// Set by the editor's rescan button on the main thread, taken by DecalSystem on the main thread
        bool _rescanRequested{ false };
END_COMPONENT(Decal)

} // namespace Divide

#endif //DVD_DECAL_COMPONENT_H_

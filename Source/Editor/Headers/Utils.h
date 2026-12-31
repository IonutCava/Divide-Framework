/*
Copyright (c) 2021-2026 DIVIDE-Studio
Copyright (c) 2009-2026 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
IN CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_EDITOR_UTILS_H_
#define DVD_EDITOR_UTILS_H_

#include "UndoManager.h"
#include "Editor/Headers/Editor.h"
#include "Utility/Headers/Localization.h"

#include <IconsForkAwesome.h>

enum class PushConstantType;

namespace ImGui {
    bool InputDoubleN(const char* label, double* v, int components, const char* display_format, ImGuiInputTextFlags extra_flags);
    bool InputDouble2(const char* label, double v[2], const char* display_format, ImGuiInputTextFlags extra_flags);
    bool InputDouble3(const char* label, double v[3], const char* display_format, ImGuiInputTextFlags extra_flags);
    bool InputDouble4(const char* label, double v[4], const char* display_format, ImGuiInputTextFlags extra_flags);
    typedef int ImGuiPopupFlags;

} // namespace ImGui

namespace Divide {

    [[nodiscard]] ImGuiKey DivideKeyToImGuiKey(const Input::KeyCode key) noexcept;
    /// Ctrl, Shift, Alt and Super stay down until both sides are released
    void AddImGuiKeyEvent( ImGuiIO& io, Input::KeyCode key, bool pressed, const KeyRouting& routing );
    /// Releases every key and mouse button, drops the waiting events and forgets the mouse position
    void ClearImGuiInput( ImGuiIO& io );

namespace Util {
    static const ImVec4 Colours[] = {
         {0.8f, 0.1f, 0.15f, 1.f},
         {0.2f, 0.7f, 0.2f, 1.f},
         {0.1f, 0.25f, 0.8f, 1.f}
    };
    static const ImVec4 ColoursHovered[] = {
         {0.9f, 0.2f, 0.2f, 1.f},
         {0.3f, 0.8f, 0.3f, 1.f},
         {0.2f, 0.35f, 0.8f, 1.f}
    };

    constexpr const char* FieldLabels[] = {
        "X", "Y", "Z", "W", "U", "V", "T"
    };
    // Separate activate is used for stuff that do continuous value changes, e.g. colour selectors, but you only want to register the old val once
    template<typename T, bool SeparateActivate, typename Pred>
    void RegisterUndo(Editor& editor, PushConstantType type, const T& oldVal, const T& newVal, const char* name, Pred&& dataSetter,
                      const DELEGATE<void, std::string_view>& onChanged = {}, I64 ownerGUID = -1);

    template<typename T>
    void RegisterFieldUndo(Editor& editor, const EditorComponentField& field, const char* name, const T& oldValue, const T& newValue);

    struct DrawReturnValue {
        bool wasChanged = false;
        bool wasDeactivated = false;
        bool wasDeactivatedAfterEdit = false;
        bool wasReset = false;
        U32 activatedItem = 0u;
        U32 deactivatedItem = 0u;
    };

    template<typename T, size_t N, bool isSlider>
    DrawReturnValue DrawVec(ImGuiDataType data_type,
                            const char* label,
                            T* values,
                            ImGuiInputTextFlags flags,
                            T resetValue = 0,
                            const char* format = "%.2f");

    template<typename T, size_t N, bool isSlider>
    DrawReturnValue DrawVec( ImGuiDataType data_type,
                             const char* label,
                             const char* const compLabels[],
                             T* values,
                             ImGuiInputTextFlags flags,
                             T resetValue = 0,
                             T minValue = 0,
                             T maxValue = 0,
                             T step = 0,
                             T stepFast = 0,
                             const char* format = "%.2f",
                             U64 labelKey = 0u );

    template<typename T, bool isSlider>
    DrawReturnValue DrawVecComponent(ImGuiDataType data_type,
                                     const char* label,
                                     T& value,
                                     T resetValue,
                                     T minValue,
                                     T maxValue,
                                     T step,
                                     T stepFast,
                                     ImVec4 buttonColour,
                                     ImVec4 buttonColourHovered,
                                     ImVec4 buttonColourActive,
                                     ImGuiInputTextFlags flags,
                                     const char* format = "%.2f",
                                     bool boldLabel = true); // The bold font has no icons

    const char* GetFormat(ImGuiDataType dataType, const char* input, bool hex);
    [[nodiscard]] string FormatFieldValue(ImGuiDataType dataType, const void* value, const char* format);
    bool colourInput4(Editor& parent, EditorComponentField& field);
    bool colourInput3(Editor& parent, EditorComponentField& field);

    template<typename Pred>
    bool colourInput4(Editor& parent, const char* name, FColour4& col, const bool readOnly, Pred&& dataSetter, I64 ownerGUID = -1);
    template<typename Pred>
    bool colourInput3(Editor& parent, const char* name, FColour3& col, const bool readOnly, Pred&& dataSetter, I64 ownerGUID = -1);
    template<typename Pred>
    bool colourInput3(Editor& parent, const char* name, FColour3& col, const bool readOnly, const ImGuiColorEditFlags flags, Pred&& dataSetter, I64 ownerGUID = -1);

    template<typename FieldDataType, typename ComponentType, size_t num_comp>
    bool inputOrSlider(Editor& parent, const bool isSlider, const char* label, const F32 stepIn, ImGuiDataType data_type, EditorComponentField& field, ImGuiInputTextFlags flags, const char* format);

    template<typename FieldDataType, typename ComponentType, size_t num_comp, bool IsSlider>
    bool inputOrSlider(Editor& parent, const char* label, const F32 stepIn, const ImGuiDataType data_type, EditorComponentField& field, const ImGuiInputTextFlags flags, const char* format);

    template<typename T, size_t num_rows>
    bool inputMatrix(Editor& parent, const char* label, const F32 stepIn, const ImGuiDataType data_type, EditorComponentField& field, const ImGuiInputTextFlags flags, const char* format);

    [[nodiscard]] F32 GetLineHeight() noexcept;
    [[nodiscard]] ImVec2 ResetButtonSize() noexcept;
    void AddUnderLine();

    /// otherItemsWidth is what the row needs next to its fields. The fields share the rest of the column if they don't fit otherwise
    void BeginPropertyTable( I32 numComponents, const char* label, F32 otherItemsWidth = 0.f, U64 labelKey = 0u );
    /// The colour field gets the room its channels need, up to the whole column
    void BeginColourPropertyTable( I32 numChannels, const char* label );
    void EndPropertyTable();

    void PushButtonStyle(bool bold,
                        ImVec4 buttonColour,
                        ImVec4 buttonColourHovered,
                        ImVec4 buttonColourActive);
    void PopButtonStyle();
    // Green while `used` is at most half of `budget`, amber at three quarters, red once the budget is spent.
    [[nodiscard]] ImVec4 BudgetColour( F32 used, F32 budget );

    struct AnchoredSliderState
    {
        F32 _dragTrackMinX = 0.f;
        F32 _dragTrackMaxX = 0.f;
        F32 _dragGrabMinSize = 0.f;
        bool _dragging = false;
        bool _active = false;
    };

    // Int slider that anchors its horizontal mouse-drag track to its drag-start screen bounds and grab size so live
    // UI rescaling can shift and resize the control without feeding back into the pointer position.
    [[nodiscard]] bool AnchoredSliderInt( const char* label,
                                          I32& value,
                                          I32 minValue,
                                          I32 maxValue,
                                          const char* format,
                                          AnchoredSliderState& state );

    void PushBoldFont();
    void PopBoldFont();
    void PushNarrowLabelWidth();
    void PopNarrowLabelWidth();
    void PushTooltip(const char* tooltip);
    void PopTooltip();
    [[nodiscard]] bool IsPushedTooltip();
    const char* PushedToolTip();

    // ImGui fields with their text centred
    bool InputText(const char* label,
                   char* buffer,
                   size_t bufferSize,
                   ImGuiInputTextFlags flags = 0,
                   ImGuiInputTextCallback callback = nullptr,
                   void* userData = nullptr);
    bool InputTextWithHint(const char* label, const char* hint, std::string& text, ImGuiInputTextFlags flags = 0);
    bool InputScalar(const char* label,
                     ImGuiDataType dataType,
                     void* data,
                     const void* step = nullptr,
                     const void* stepFast = nullptr,
                     const char* format = nullptr,
                     ImGuiInputTextFlags flags = 0);
    bool InputScalarN(const char* label,
                      ImGuiDataType dataType,
                      void* data,
                      I32 components,
                      const void* step = nullptr,
                      const void* stepFast = nullptr,
                      const char* format = nullptr,
                      ImGuiInputTextFlags flags = 0);
    bool InputFloat(const char* label,
                    F32* value,
                    F32 step = 0.f,
                    F32 stepFast = 0.f,
                    const char* format = "%.3f",
                    ImGuiInputTextFlags flags = 0);
    bool DragScalar(const char* label,
                    ImGuiDataType dataType,
                    void* data,
                    F32 speed,
                    const void* min,
                    const void* max,
                    const char* format,
                    ImGuiSliderFlags flags = 0);
    bool SliderScalar(const char* label,
                      ImGuiDataType dataType,
                      void* data,
                      const void* min,
                      const void* max,
                      const char* format = nullptr,
                      ImGuiSliderFlags flags = 0);
    bool ColorEdit3(const char* label, FColour3& colour, ImGuiColorEditFlags flags = ImGuiColorEditFlags_DefaultOptions_);
    bool ColorEdit4(const char* label, FColour4& colour, ImGuiColorEditFlags flags = ImGuiColorEditFlags_DefaultOptions_);
    bool SliderFloat(const char* label,
                     F32* value,
                     F32 min,
                     F32 max,
                     const char* format = "%.3f",
                     ImGuiSliderFlags flags = 0);
    bool SliderFloat2(const char* label,
                      F32 values[2],
                      F32 min,
                      F32 max,
                      const char* format = "%.3f",
                      ImGuiSliderFlags flags = 0);
    bool SliderFloat3(const char* label,
                      F32 values[3],
                      F32 min,
                      F32 max,
                      const char* format = "%.3f",
                      ImGuiSliderFlags flags = 0);
    bool SliderInt(const char* label,
                   I32* value,
                   I32 min,
                   I32 max,
                   const char* format = "%d",
                   ImGuiSliderFlags flags = 0);
    bool DrawTextFilter(ImGuiTextFilter& filter, const char* label, F32 width = 0.f);
    bool BeginCombo(const char* label, const char* preview, ImGuiComboFlags flags = 0);
    bool Combo(const char* label, I32* selection, const char* const items[], I32 itemCount);

    /// The image files that a material can use
    inline constexpr const char* IMAGE_FILE_EXTENSIONS = "png;jpg;jpeg;tga;bmp;dds";
    [[nodiscard]] bool IsImageFile(const ResourcePath& file);
    /// Lets the user drag the last item as this image file
    void DragImageFile(const ResourcePath& file);
    /// The image file that was dropped on the current table row in this frame. Empty if there is none
    [[nodiscard]] ResourcePath ImageFileDroppedOnRow();

    /// Stays on the line unless the next item needs more room
    void SameLineIfRoom( F32 width );
    void CenterNextWindow( ImGuiCond condition = ImGuiCond_Always );
    void OpenCenteredPopup(const char* name, ImGui::ImGuiPopupFlags popup_flags = 0);
    void PrintColouredText(const std::string_view text, const ImVec4& colour);

    [[nodiscard]] ImGuiInputTextFlags GetDefaultFlagsForSettings(bool readOnly, bool hex, bool isSlider);
    [[nodiscard]] ImGuiInputTextFlags GetDefaultFlagsForField(const EditorComponentField& field);

} //namespace Util
} //namespace Divide

DISABLE_MSVC_WARNING_PUSH(4127) // conditional expression is constant
#include "Utils.inl"
DISABLE_MSVC_WARNING_POP()

#endif // DVD_EDITOR_UTILS_H_

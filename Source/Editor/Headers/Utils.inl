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
#ifndef DVD_EDITOR_UTILS_INL_
#define DVD_EDITOR_UTILS_INL_

#include "ECS/Components/Headers/EditorComponent.h"
#include "Editor.h"
#include "PropertyEditState.h"
#include "UndoManager.h"

#include <imgui.h>

namespace Divide::Util
{

template<typename T, bool SeparateActivate, typename Pred>
inline void RegisterUndo(Editor& editor, PushConstantType type, const T& oldVal, const T& newVal, const char* name, Pred&& dataSetter,
                         const DELEGATE<void, std::string_view>& onChanged, const I64 ownerGUID)
{
    NO_DESTROY static hashMapDefaultAlloc<U64, UndoEntry<T>> _undoEntries;

    UndoEntry<T>& undo = _undoEntries[_ID(name)];
    if (!SeparateActivate || ImGui::IsItemActivated())
    {
        undo._oldVal = oldVal;
    }

    if (ImGui::IsItemDeactivatedAfterEdit())
    {
        undo._type = type;
        undo._name = name;
        undo._newVal = newVal;
        undo._dataSetter = dataSetter;
        undo._onChangedCbk = onChanged;
        undo._ownerGUID = ownerGUID;
        editor.registerUndoEntry(undo);
    }
}

// Scalar floats compare by representation, so small edits to tiny values (e.g. a shadow variance floor) are not lost.
template<typename FieldDataType>
[[nodiscard]] constexpr bool FieldValueUnchanged(const FieldDataType& lhs, const FieldDataType& rhs) noexcept
{
    if constexpr (std::is_floating_point_v<FieldDataType>)
    {
        return COMPARE_TOLERANCE_ACCURATE(lhs, rhs, FieldDataType{0});
    }
    else
    {
        return COMPARE(lhs, rhs);
    }
}

template<typename T>
inline void RegisterFieldUndo(Editor& editor, const EditorComponentField& field, const char* name, const T& oldValue, const T& newValue)
{
    if (FieldValueUnchanged(oldValue, newValue))
    {
        return;
    }

    UndoEntry<T> undo = {};
    undo._type = field._basicType;
    undo._name = name;
    undo._oldVal = oldValue;
    undo._newVal = newValue;
    undo._onChangedCbk = field._onUndoRedo;
    undo._ownerGUID = field._undoOwnerGUID;
    if ( field._labelKey != 0u )
    {
        undo._name = Locale::Get( field._labelKey, false );
        if ( field._onUndoRedo )
        {
            undo._onChangedCbk = [notify = field._onUndoRedo, fieldName = field._name]( std::string_view )
            {
                notify( fieldName.c_str() );
            };
        }
    }
    if ( field._activeNumericEdit )
    {
        undo._dataSetter = [setter = field._activeNumericEdit]( const T& value )
        {
            ( *setter )( &value );
        };
    }
    else if ( field._undoDataSetterFactory != nullptr )
    {
        const EditorComponentField::UndoSetter undoSetter = field._undoDataSetterFactory(&oldValue, &newValue);
        undo._dataSetter = [undoSetter](const T& value)
        {
            undoSetter(&value);
        };
    }
    else
    {
        undo._dataSetter = [data = field._data, setter = field._dataSetter, userData = field._userData](const T& value)
        {
            if (setter != nullptr)
            {
                setter(&value, userData);
            }
            else
            {
                *static_cast<T*>(data) = value;
            }
        };
    }
    editor.registerUndoEntry(undo);
}

template<typename T, bool isSlider>
inline DrawReturnValue DrawVecComponent(ImGuiDataType data_type,
                                        const char* label,
                                        T& value,
                                        const T resetValue,
                                        const T minValue,
                                        const T maxValue,
                                        const T step,
                                        const T stepFast,
                                        const ImVec4 buttonColour,
                                        const ImVec4 buttonColourHovered,
                                        const ImVec4 buttonColourActive,
                                        ImGuiInputTextFlags flags,
                                        const char* format,
                                        const bool boldLabel)
{
    bool ret = false;

    const T cStep = IS_ZERO( step ) ? 100 : (step * 100);
    const void* step_ptr = IS_ZERO(step) ? nullptr : (void*)&step;
    const void* step_fast_ptr = IS_ZERO(stepFast) ? (step_ptr == nullptr ? nullptr : (void*)&cStep) : (void*)&stepFast;

    const bool readOnly = (flags & ImGuiInputTextFlags_ReadOnly);
    if (readOnly)
    {
        ImGui::BeginDisabled();
    }

    PushButtonStyle(boldLabel, buttonColour, buttonColourHovered, buttonColourActive);
    const bool wasReset = ImGui::Button( label, ResetButtonSize() );
    if (wasReset) {
        value = resetValue;
        ret = true;
    }
    PopButtonStyle();

    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip( LOCALE_TEXT( "EDITOR_TOOLTIP_RESET_TO" ), FormatFieldValue( data_type, &resetValue, format ).c_str() );
    }

    ImGui::SameLine();

    const string fieldName = Util::StringFormat( "##_value_{}_", label );
    const U32 item = ImGui::GetID(fieldName.c_str());
    if constexpr(isSlider)
    {
        ret = Util::DragScalar( fieldName.c_str(), data_type, &value, 0.1f, &minValue, &maxValue, format, readOnly ? ImGuiSliderFlags_NoInput : 0u ) || ret;
    }
    else
    {
        ret = Util::InputScalar( fieldName.c_str(), data_type, &value, step_ptr, step_fast_ptr, format, flags) || ret;
    }

    const bool wasActivated = ImGui::IsItemActivated();
    const bool wasDeactivated = ImGui::IsItemDeactivated();
    const bool wasDeactivatedAfterEdit = ImGui::IsItemDeactivatedAfterEdit();
    // Non-slider InputScalar +/- step buttons can change the value without activating the text
    // field, so IsItemDeactivatedAfterEdit never fires. Treat those presses as immediate commits
    // (same RecordPropertyEdits path as the component reset button). Do not do this while the
    // item is still active — that would spam undo entries during DragScalar drags.
    const bool immediateStepCommit = !isSlider && ret && !wasActivated && !wasDeactivated &&
                                     !wasDeactivatedAfterEdit && !ImGui::IsItemActive();

    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::SetTooltip("%s", FormatFieldValue(data_type, &value, format).c_str());
    }

    if (readOnly)
    {
        ImGui::EndDisabled();
    }

    return { ret, wasDeactivated, wasDeactivatedAfterEdit, wasReset || immediateStepCommit,
             wasActivated ? item : 0u, wasDeactivated ? item : 0u };
}

template<typename T, size_t N, bool isSlider>
inline DrawReturnValue DrawVec( ImGuiDataType data_type,
                                 const char* label,
                                 const char* const compLabels[],
                                 T* values,
                                 const ImGuiInputTextFlags flags,
                                 const T resetValue,
                                 const T minValue,
                                 const T maxValue,
                                 const T step,
                                 const T stepFast,
                                 const char* format,
                                 const U64 labelKey )
{
    DrawReturnValue result;
    const ImGuiStyle& style = ImGui::GetStyle();
    constexpr F32 count = to_F32( N );
    // One reset button per field, with a gap between all of them. ImGui already leaves out the inner gaps between the fields
    const F32 buttonsWidth = count * ResetButtonSize().x + (2.f * count - 1.f) * style.ItemSpacing.x - (count - 1.f) * style.ItemInnerSpacing.x;
    BeginPropertyTable( N, label, buttonsWidth, labelKey );
    for (size_t i = 0; i < N; ++i)
    {
        const DrawReturnValue temp = DrawVecComponent<T, isSlider>(data_type,                                                                         //data_type
                                                                   N == 1 ? ICON_FK_UNDO : compLabels[i],                                             //label
                                                                   values[i],                                                                         //value
                                                                   resetValue,                                                                        //resetValue
                                                                   minValue,                                                                          //minValue
                                                                   maxValue,                                                                          //maxValue
                                                                   step,                                                                              //step
                                                                   stepFast,                                                                          //stepFast
                                                                   N == 1 ? ImGui::GetStyleColorVec4(ImGuiCol_Button) : Colours[i % 3],               //buttonColour
                                                                   N == 1 ? ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered) : ColoursHovered[i % 3], //buttonColourHovered
                                                                   N == 1 ? ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive) : Colours[i % 3],         //buttonColourActive
                                                                   flags,                                                                             //flags
                                                                   format,                                                                            //format
                                                                   N != 1);                                                                           //boldLabel
        result.wasChanged = temp.wasChanged || result.wasChanged;
        result.wasDeactivated = temp.wasDeactivated || result.wasDeactivated;
        result.wasDeactivatedAfterEdit = temp.wasDeactivatedAfterEdit || result.wasDeactivatedAfterEdit;
        result.wasReset = temp.wasReset || result.wasReset;
        if (temp.activatedItem != 0u) result.activatedItem = temp.activatedItem;
        if (temp.deactivatedItem != 0u) result.deactivatedItem = temp.deactivatedItem;
        ImGui::SameLine();
    }
    ImGui::Dummy(ImVec2(0,0));
    EndPropertyTable();

    return result;
}

template<typename T, size_t N, bool isSlider>
FORCE_INLINE DrawReturnValue DrawVec(ImGuiDataType data_type,
                                     const char* label,
                                     T* values,
                                     const ImGuiInputTextFlags flags,
                                     T resetValue,
                                     const char* format)
{
    return DrawVec<T, N, isSlider>(data_type, label, FieldLabels, values, flags, resetValue, T{ 0 }, T{ 0 }, T{ 0 }, T{ 0 }, format);
}

template<typename Pred>
inline bool colourInput4(Editor& parent, const char* name, FColour4& col, const bool readOnly, Pred&& dataSetter, const I64 ownerGUID)
{
    BeginColourPropertyTable( 4, name );
    if (readOnly) 
    {
        ImGui::BeginDisabled();
    }

    ImGui::PushID(name);
    const U32 item = ImGui::GetID( "" );
    const FColour4 previous = col;
    const bool ret = ColorEdit4("", col);
    // Capture before EndPropertyTable; Dummy/table close would make IsItem* miss this widget.
    const bool activated = ImGui::IsItemActivated();
    const bool deactivated = ImGui::IsItemDeactivated();
    const bool deactivatedAfterEdit = ImGui::IsItemDeactivatedAfterEdit();
    ImGui::PopID();

    if (readOnly)
    {
        ImGui::EndDisabled();
    }

    EndPropertyTable();

    if (readOnly)
    {
        return false;
    }

    if (ret)
    {
        dataSetter(col);
    }

    NO_DESTROY static PropertyEditState<FColour4> editState;
    RecordPropertyEdits( editState, activated ? item : 0u, deactivated ? item : 0u,
                         deactivatedAfterEdit, false, previous, col,
                         [&]( const FColour4& oldValue, const FColour4& newValue )
                         {
                             if ( COMPARE( oldValue, newValue ) )
                             {
                                 return;
                             }
                             UndoEntry<FColour4> undo{};
                             undo._type = PushConstantType::FCOLOUR4;
                             undo._name = name;
                             undo._oldVal = oldValue;
                             undo._newVal = newValue;
                             undo._ownerGUID = ownerGUID;
                             undo._dataSetter = dataSetter;
                             parent.registerUndoEntry( undo );
                         } );

    return ret;
}

template<typename Pred>
inline bool colourInput3(Editor& parent, const char* name, FColour3& col, const bool readOnly, Pred&& dataSetter, const I64 ownerGUID)
{
    return colourInput3(parent, name, col, readOnly, ImGuiColorEditFlags_DefaultOptions_, FWD(dataSetter), ownerGUID);
}

template<typename Pred>
inline bool colourInput3(Editor& parent, const char* name, FColour3& col, const bool readOnly, const ImGuiColorEditFlags flags, Pred&& dataSetter, const I64 ownerGUID)
{
    BeginColourPropertyTable( 3, name );

    if (readOnly)
    {
        ImGui::BeginDisabled();
    }

    ImGui::PushID(name);
    const U32 item = ImGui::GetID( "" );
    const FColour3 previous = col;
    const bool ret = ColorEdit3("", col, flags);
    // Capture before EndPropertyTable; Dummy/table close would make IsItem* miss this widget.
    const bool activated = ImGui::IsItemActivated();
    const bool deactivated = ImGui::IsItemDeactivated();
    const bool deactivatedAfterEdit = ImGui::IsItemDeactivatedAfterEdit();
    ImGui::PopID();

    if (readOnly)
    {
        ImGui::EndDisabled();
    }

    EndPropertyTable();

    if (readOnly)
    {
        return false;
    }

    if (ret)
    {
        dataSetter(col);
    }

    NO_DESTROY static PropertyEditState<FColour3> editState;
    RecordPropertyEdits( editState, activated ? item : 0u, deactivated ? item : 0u,
                         deactivatedAfterEdit, false, previous, col,
                         [&]( const FColour3& oldValue, const FColour3& newValue )
                         {
                             if ( COMPARE( oldValue, newValue ) )
                             {
                                 return;
                             }
                             UndoEntry<FColour3> undo{};
                             undo._type = PushConstantType::FCOLOUR3;
                             undo._name = name;
                             undo._oldVal = oldValue;
                             undo._newVal = newValue;
                             undo._ownerGUID = ownerGUID;
                             undo._dataSetter = dataSetter;
                             parent.registerUndoEntry( undo );
                         } );

    return ret;
}

template<typename FieldDataType, typename ComponentType, size_t num_comp>
inline bool inputOrSlider(Editor& parent, const bool isSlider, const char* label, const F32 stepIn, ImGuiDataType data_type, EditorComponentField& field, ImGuiInputTextFlags flags, const char* format)
{
    if (isSlider)
    {
        return inputOrSlider<FieldDataType, ComponentType, num_comp, true>(parent, label, stepIn, data_type, field, flags, format);
    }

    return inputOrSlider<FieldDataType, ComponentType, num_comp, false>(parent, label, stepIn, data_type, field, flags, format);
}

template<typename FieldDataType, typename ComponentType, size_t num_comp, bool IsSlider>
inline bool inputOrSlider(Editor& parent, const char* label, const F32 stepIn, const ImGuiDataType data_type, EditorComponentField& field, const ImGuiInputTextFlags flags, const char* format)
{
    const FieldDataType previous = field.get<FieldDataType>();
    FieldDataType val = previous;

    const ComponentType cStep = static_cast<ComponentType>(stepIn * 100);
    const ComponentType min   = static_cast<ComponentType>(field._range.min);
    const ComponentType max   = static_cast<ComponentType>(field._range.max);

    DIVIDE_ASSERT(min <= max);

    DIVIDE_ASSERT(!field._readOnly || (flags & ImGuiInputTextFlags_ReadOnly));
    DIVIDE_ASSERT(!field._hexadecimal || (flags & ImGuiInputTextFlags_CharsHexadecimal));

    ComponentType* data = nullptr;
    if constexpr (num_comp > 1)
    {
        data = &val[0];
    }
    else
    {
        data = &val;
    }

    const char* const* const labels       = field._labels == nullptr ? FieldLabels : field._labels;
    const char* const        parsedFormat = GetFormat( data_type, format, field._hexadecimal );

    const DrawReturnValue ret =
        Util::DrawVec<ComponentType, num_comp, IsSlider>( data_type,                                        //data_type
                                                          label,                                            //label
                                                          labels,                                           //compLabels
                                                          data,                                             //values
                                                          flags,                                            //flags
                                                          static_cast<ComponentType>( field._resetValue ),  //resetValue
                                                          min,                                              //minValue
                                                          max,                                              //maxValue
                                                          static_cast<ComponentType>( stepIn ),             //step
                                                          cStep,                                            //stepFast
                                                          parsedFormat,                                     //format
                                                          field._labelKey );                                //labelKey
    ClampPropertyEdit<num_comp>( val, min, max, ret.wasDeactivatedAfterEdit, ret.wasReset );

    if ( field._readOnly )
    {
        return false;
    }

    const bool writeValue = ( ret.wasChanged || ret.wasDeactivatedAfterEdit || ret.wasReset ) &&
                            !FieldValueUnchanged( val, previous );
    // A reset can finish a drag and start a second undo entry in the same frame.
    const bool splitReset = ret.wasReset && ret.wasDeactivatedAfterEdit && ret.deactivatedItem != 0u;
    auto priorEdit = splitReset ? MOV( field._activeNumericEdit ) : nullptr;
    if ( field._captureBeforeEdit &&
         ( ret.activatedItem != 0u || ret.wasReset || ( writeValue && !field._activeNumericEdit ) ) )
    {
        field._activeNumericEdit = std::make_shared<EditorComponentField::UndoSetter>(
            field._undoDataSetterFactory( &previous, &val ) );
    }
    if ( writeValue )
    {
        if ( field._activeNumericEdit )
        {
            ( *field._activeNumericEdit )( &val );
        }
        else
        {
            field.set( val );
        }
    }

    const FieldDataType current = field.get<FieldDataType>();

    const auto record = [&parent, &field, &priorEdit, label]( const FieldDataType& oldValue,
                                                              const FieldDataType& newValue )
    {
        if ( priorEdit )
        {
            field._activeNumericEdit.swap( priorEdit );
            RegisterFieldUndo( parent, field, label, oldValue, newValue );
            field._activeNumericEdit.swap( priorEdit );
            priorEdit.reset();
            return;
        }
        RegisterFieldUndo( parent, field, label, oldValue, newValue );
    };

    // DrawVec captures the scalar IDs before the property table replaces ImGui's last item.
    NO_DESTROY static PropertyEditState<FieldDataType> s_editState;
    RecordPropertyEdits( s_editState,                  //state
                         ret.activatedItem,            //activatedItem
                         ret.deactivatedItem,          //deactivatedItem
                         ret.wasDeactivatedAfterEdit,  //deactivatedAfterEdit
                         ret.wasReset,                 //reset
                         previous,                     //previous
                         current,                      //current
                         record );                     //record

    if ( ret.wasReset || ret.deactivatedItem != 0u )
    {
        field._activeNumericEdit.reset();
    }

    return ret.wasChanged || !FieldValueUnchanged( current, previous );
}

template<typename T, size_t num_rows>
inline bool inputMatrix(Editor & parent, const char* label, const F32 stepIn, const ImGuiDataType data_type, EditorComponentField& field, const ImGuiInputTextFlags flags, const char* format)
{
    const bool open = ImGui::TreeNode(label);
    if (Util::IsPushedTooltip() && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    {
        ImGui::SetTooltip("%s", Util::PushedToolTip());
    }
    if (!open)
    {
        return false;
    }

    const T cStep = static_cast<T>(stepIn * 100);
    const void* step = IS_ZERO(stepIn) ? nullptr : (void*)&stepIn;
    const void* step_fast = step == nullptr ? nullptr : (void*)&cStep;

    const T previous = field.get<T>();
    T mat = previous;
    if (field._readOnly)
    {
        ImGui::BeginDisabled();
    }

    bool showTooltip = false, copyToClipboard = false;;
    const char* parsedFormat = GetFormat(data_type, format, field._hexadecimal);
    bool ret = false;
    DrawReturnValue edit = {};

    ImGui::PushItemWidth(250);
    for (size_t row = 0u; row < num_rows; ++row)
    {
        const string rowName = Util::StringFormat("##{}_{}", label, row);
        const U32 item = ImGui::GetID(rowName.c_str());
        ret = Util::InputScalarN(rowName.c_str(), data_type, (void*)mat._vec[row]._v, num_rows, step, step_fast, parsedFormat, flags) || ret;
        if (ImGui::IsItemActivated()) edit.activatedItem = item;
        if (ImGui::IsItemDeactivated()) edit.deactivatedItem = item;
        edit.wasDeactivatedAfterEdit = ImGui::IsItemDeactivatedAfterEdit() || edit.wasDeactivatedAfterEdit;
        showTooltip = ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled) || showTooltip;
        copyToClipboard = (showTooltip && ImGui::IsMouseClicked(0)) || copyToClipboard;
    }

    ImGui::PopItemWidth();
    if (field._readOnly)
    {
        ImGui::EndDisabled();
    }

    if (showTooltip && field._readOnly)
    {
        const char* tooltip = LOCALE_TEXT( "EDITOR_TOOLTIP_CLICK_COPY_CLIPBOARD" );
        string matrixText = "";

        for (size_t i = 0; i < num_rows; ++i)
        {
            auto& row = mat.m[i];
            for (size_t j = 0; j < num_rows; ++j)
            {
                if (row[j] >= 0.f)
                {
                    matrixText.append(" ");
                }

                matrixText.append(FormatFieldValue(data_type, &row[j], parsedFormat));
                if (j < num_rows - 1)
                {
                    matrixText.append("  ");
                }
            }

            if (i < num_rows - 1)
            {
                matrixText.append("\n\n");
            }
        }

        ImGui::SetTooltip("%s", (matrixText + tooltip).c_str());
        if (copyToClipboard)
        {
            SetClipboardText(matrixText.c_str());
            parent.showStatusMessage( LOCALE_TEXT( "EDITOR_STATUS_COPIED_CLIPBOARD" ), Time::SecondsToMilliseconds<F32>(3.f), false);
        }
    }

    if (!field._readOnly && field._onUndoRedo)
    {
        if (ret && mat != previous)
        {
            field.set<>(mat);
        }
        const T current = field.get<T>();
        NO_DESTROY static PropertyEditState<T> editState;
        RecordPropertyEdits(editState, edit.activatedItem, edit.deactivatedItem, edit.wasDeactivatedAfterEdit,
                            false, previous, current, [&](const T& oldValue, const T& newValue)
                            {
                                RegisterFieldUndo(parent, field, label, oldValue, newValue);
                            });
    }
    else if (ret && !field._readOnly && mat != previous)
    {
        auto* tempData = field._data;
        auto tempSetter = field._dataSetter;
        RegisterUndo<T, false>(parent, field._basicType, previous, mat, label, [tempData, tempSetter, userData = field._userData](const T& oldVal)
        {
            if (tempSetter != nullptr)
            {
                tempSetter(&oldVal, userData);
            }
            else
            {
                *static_cast<T*>(tempData) = oldVal;
            }
        }, field._onUndoRedo, field._undoOwnerGUID);
        field.set<>(mat);
    }

    ImGui::TreePop();

    return ret;
}

} //namespace Divide::Util

#endif //DVD_EDITOR_UTILS_INL_

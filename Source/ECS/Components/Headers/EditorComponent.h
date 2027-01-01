/* Copyright (c) 2018-2026 DIVIDE-Studio
Copyright (c) 2009-2026 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the Software
is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_SGN_EDITOR_COMPONENT_H_
#define DVD_SGN_EDITOR_COMPONENT_H_

#include "Core/Headers/PlatformContextComponent.h"

namespace Divide
{
namespace XML
{
    class Node;
}

    class Editor;
    class SGNComponent;
    class ByteBuffer;
    class SceneNode;
    class SceneGraphNode;
    class PropertyWindow;

    namespace Attorney
    {
        class EditorComponentEditor;
        class EditorComponentSceneGraphNode;
        class EditorComponentTestAccess;
    }; //namespace Attorney

    enum class ComponentType : U32
    {
        TRANSFORM = toBit(1),
        ANIMATION = toBit(2),
        INVERSE_KINEMATICS = toBit(3),
        RAGDOLL = toBit(4),
        NAVIGATION = toBit(5),
        BOUNDS = toBit(6),
        RENDERING = toBit(7),
        NETWORKING = toBit(8),
        UNIT = toBit(9),
        RIGID_BODY = toBit(10),
        SELECTION = toBit(11),
        DIRECTIONAL_LIGHT = toBit(12),
        POINT_LIGHT = toBit(13),
        SPOT_LIGHT = toBit(14),
        SCRIPT = toBit(15),
        ENVIRONMENT_PROBE = toBit(16),
        CHARACTER_CONTROLLER = toBit(17),
        DECAL = toBit(18),
        HEAT_HAZE = toBit(19),
        COUNT = 19
    };

    namespace Names {
        static const char* componentType[] = 
        {
            "TRANSFORM",
            "ANIMATION",
            "INVERSE_KINEMATICS",
            "RAGDOLL",
            "NAVIGATION",
            "BOUNDS",
            "RENDERING",
            "NETWORKING",
            "UNIT",
            "RIGID_BODY",
            "SELECTION",
            "DIRECTIONAL_LIGHT",
            "POINT_LIGHT",
            "SPOT_LIGHT",
            "SCRIPT",
            "ENVIRONMENT_PROBE",
            "CHARACTER_CONTROLLER",
            "DECAL",
            "HEAT_HAZE",
            "NONE",
        };
    };

    static_assert(std::size(Names::componentType) == to_base(ComponentType::COUNT) + 1u, "ComponentType name array out of sync!");
    namespace TypeUtil
    {
        [[nodiscard]] const char* ComponentTypeToString(const ComponentType compType) noexcept;
        [[nodiscard]] ComponentType StringToComponentType(const string & name);
    };

    enum class EditorComponentFieldType : U8
    {
        PUSH_TYPE = 0,
        SWITCH_TYPE,
        SLIDER_TYPE,
        SEPARATOR,
        BUTTON,
        DROPDOWN_TYPE,
        BOUNDING_BOX,
        BOUNDING_SPHERE,
        ORIENTED_BOUNDING_BOX,
        TRANSFORM,
        MATERIAL,
        TEXT_TYPE,
        COUNT
    };

    struct EditorComponentField
    {
        using UndoSetter = DELEGATE_STD<void, const void*>;
        using UndoSetterFactory = DELEGATE_STD<UndoSetter, const void*, const void*>;

        void* _userData = nullptr;

        DELEGATE_STD<void, void*, void*> _dataGetter = {};
        DELEGATE_STD<void, const void*, void*> _dataSetter = {};
        UndoSetterFactory _undoDataSetterFactory = {};
        /// Optional numeric edit session. Capture dependent values before previewing the first write.
        bool _captureBeforeEdit = false;
        std::shared_ptr<UndoSetter> _activeNumericEdit{};
        DELEGATE_STD<const char*, U32, void*> _displayNameGetter = {};
        DELEGATE<void, std::string_view> _onUndoRedo = {};
        I64 _undoOwnerGUID = -1;

        Str<128> _tooltip = "";
        void* _data = nullptr;
        float2 _range = { 0.0f, 0.0f }; ///< Used by slider_type as a min / max range or dropdown as selected_index / count
        Str<32>  _name = "";
        U64 _labelKey = 0u; ///< Optional numeric field label. XML, callbacks and widget IDs use _name.
        F32 _step = 0.0f; ///< 0.0f == no +- buttons
        F32 _resetValue = 0.f;
        const char* _format = "";
        const char* const* _labels = nullptr;
        PushConstantType _basicType = PushConstantType::COUNT;
        EditorComponentFieldType _type = EditorComponentFieldType::COUNT;
        // Use this to configure smaller data sizes for integers only (signed or unsigned) like:
        // U8: (PushConstantType::UINT, _basicTypeSize = BYTE)
        // I16: (PushConstantType::INT, _basicTypeSize = WORD)
        // etc
        // _basicTypeSize of 3 is currently NOT supported
        PushConstantSize _basicTypeSize = PushConstantSize::DWORD;

        bool _readOnly         = false;
        bool _serialise        = true;
        bool _clampOnLoad      = true;
        bool _hexadecimal      = false;
        bool _hidden           = false; ///< From the property panel only
        bool _buttonEditsScene = true;  ///< False for action buttons that leave the saved scene data alone

        template<typename T>
        T* getPtr() const;
        template<typename T>
        T get() const;

        template<typename T>
        void get(T& dataOut) const;

        template<typename T>
        void set(const T& dataIn);

        [[nodiscard]] const char* getDisplayName(const U32 index) const;
        [[nodiscard]] bool supportsByteCount() const noexcept;
        [[nodiscard]] bool isMatrix() const noexcept;

        /// Dispatches numeric PushConstantType/PushConstantSize fields to the matching typed visitor.
        /// Returns false for non-numeric types (BOOL, FCOLOUR3, FCOLOUR4, COUNT).
        template<typename ScalarVisitor, typename VectorVisitor, typename MatrixVisitor>
        [[nodiscard]] bool visitNumericType( ScalarVisitor&& onScalar,
                                             VectorVisitor&& onVector,
                                             MatrixVisitor&& onMatrix ) const;
    };

    class EditorComponent final : public PlatformContextComponent, public GUIDWrapper
    {
        friend class Attorney::EditorComponentEditor;
        friend class Attorney::EditorComponentSceneGraphNode;
        friend class Attorney::EditorComponentTestAccess;

      public:

        explicit EditorComponent( PlatformContext& context, ComponentType type, std::string_view name);
        ~EditorComponent() override;

        void addHeader(const Str<32>& name) {
            EditorComponentField field = {};
            field._name = name;
            field._type = EditorComponentFieldType::PUSH_TYPE;
            field._readOnly = true;
            registerField(MOV(field));
        }

        void registerField(EditorComponentField&& field);

        [[nodiscard]] vector<EditorComponentField>& fields() noexcept { return _fields; }
        [[nodiscard]] const vector<EditorComponentField>& fields() const noexcept { return _fields; }

        void onChangedCbk(const DELEGATE<void, std::string_view>& cbk) { _onChangedCbk = cbk; }
        void onChangedCbk(DELEGATE<void, std::string_view>&& cbk) noexcept { _onChangedCbk = MOV(cbk); }


        PROPERTY_RW(Str<128>, name, "");
        PROPERTY_R( ComponentType, componentType, ComponentType::COUNT );
        PROPERTY_R( bool, loading, false ); ///< True while the fields get their values from a scene file

      protected:
        /// Dispatch the callback and report whether the scene needs saving.
        [[nodiscard]] bool onChanged( const EditorComponentField& field ) const;
        void saveToXML(const XML::Node& pt) const;
        void loadFromXML(const XML::Node& pt);

        bool saveCache(ByteBuffer& outputBuffer) const;
        bool loadCache(ByteBuffer& inputBuffer);
        static void SkipSaved(ByteBuffer& inputBuffer);

        void saveFieldToXML(const EditorComponentField& field, const XML::Node& pt) const;
        void loadFieldFromXML(EditorComponentField& field, const XML::Node& pt);

      protected:
        DELEGATE<void, std::string_view> _onChangedCbk;
        vector<EditorComponentField> _fields;
    };

    namespace Attorney {
        class EditorComponentEditor {
            static vector<EditorComponentField>& fields(EditorComponent& comp) noexcept {
                return comp._fields;
            }

            static const vector<EditorComponentField>& fields(const EditorComponent& comp) noexcept {
                return comp._fields;
            }

            [[nodiscard]] static bool OnChanged( const EditorComponent& component, const EditorComponentField& field )
            {
                return component.onChanged( field );
            }

            friend class Divide::PropertyWindow;
        };

        class EditorComponentSceneGraphNode {
            static void saveToXML(const EditorComponent& comp, const XML::Node& pt)
            {
                comp.saveToXML(pt);
            }

            static void loadFromXML(EditorComponent& comp, const XML::Node& pt)
            {
                comp.loadFromXML(pt);
            }

            static bool saveCache( const EditorComponent& comp, ByteBuffer& outputBuffer )
            {
                return comp.saveCache(outputBuffer);
            }

            static bool loadCache( EditorComponent& comp, ByteBuffer& inputBuffer )
            {
                return comp.loadCache(inputBuffer);
            }

            static void SkipSaved( ByteBuffer& inputBuffer )
            {
                EditorComponent::SkipSaved( inputBuffer );
            }

            friend class Divide::SceneNode;
            friend class Divide::SGNComponent;
            friend class Divide::SceneGraphNode;
        };
    };  // namespace Attorney

};  // namespace Divide
#endif //DVD_SGN_EDITOR_COMPONENT_H_

#include "EditorComponent.inl"

// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/EditorComponent.h"

#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingSphere.h"

#include "Editor/Headers/Editor.h"
#include "Geometry/Material/Headers/Material.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Scenes/Headers/Scene.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Utility/Headers/Localization.h"

namespace Divide {
    constexpr U16 BYTE_BUFFER_VERSION = 1u;

    namespace {
        XML::Node FieldNode(const XML::Node& component, const Str<32>& fieldName)
        {
            return component.child(Util::MakeXMLSafe(fieldName));
        }

        XML::Node EnsureFieldNode(const XML::Node& component, const Str<32>& fieldName)
        {
            return component.ensureChild(Util::MakeXMLSafe(fieldName));
        }
    }

    namespace TypeUtil
    {
        const char* ComponentTypeToString(const ComponentType compType) noexcept
        {
            for (U32 i = 1u; i < to_U32(ComponentType::COUNT) + 1; ++i)
            {
                if (1u << i == to_base(compType))
                {
                    return Names::componentType[i - 1u];
                }
            }

            return Names::componentType[to_base(ComponentType::COUNT)];
        }

        ComponentType StringToComponentType(const std::string_view name)
        {
            for (U32 i = 1u; i < to_U32(ComponentType::COUNT) + 1; ++i)
            {
                if (name == Names::componentType[i - 1u] )
                {
                    return static_cast<ComponentType>(1 << i);
                }
            }

            return ComponentType::COUNT;
        }
    }

    EditorComponent::EditorComponent( PlatformContext& context, const ComponentType type, const std::string_view name )
        : PlatformContextComponent(context)
        , GUIDWrapper()
        , _name(name)
        , _componentType(type)
    {
    }

    EditorComponent::~EditorComponent()
    {
        if constexpr(Config::Build::ENABLE_EDITOR)
        {
            if (context().hasEditor())
            {
                Attorney::EditorEditorComponent::onRemoveComponent(context().editor(), *this);
            }
        }
    }

    void EditorComponent::registerField(EditorComponentField&& field)
    {
        dvd_erase_if(_fields, [&field](const EditorComponentField& it) { return it._name.compare(field._name) == 0 && it._type == field._type; });
        DIVIDE_ASSERT(field._basicTypeSize == PushConstantSize::DWORD || field.supportsByteCount());

        field._undoOwnerGUID = getGUID();
        field._onUndoRedo = [this](const std::string_view name)
        {
            if (_onChangedCbk)
            {
                _onChangedCbk(name);
            }
            if constexpr(Config::Build::ENABLE_EDITOR)
            {
                if (context().hasEditor())
                {
                    Attorney::EditorEditorComponent::registerUnsavedSceneChanges(context().editor());
                }
            }
        };
        _fields.push_back(field);
    }

    bool EditorComponent::onChanged( const EditorComponentField& field ) const
    {
        const bool editsScene = field._type != EditorComponentFieldType::BUTTON || field._buttonEditsScene;
        if ( _onChangedCbk )
        {
            _onChangedCbk( field._name.c_str() );
        }
        return editsScene;
    }

    // May be wrong endpoint
    bool EditorComponent::saveCache(ByteBuffer& outputBuffer) const
    {
        outputBuffer << BYTE_BUFFER_VERSION;
        NOP();
        return true;
    }

    void EditorComponent::SkipSaved(ByteBuffer& inputBuffer)
    {
        inputBuffer.readSkip<decltype(BYTE_BUFFER_VERSION)>();
    }

    // May be wrong endpoint
    bool EditorComponent::loadCache(ByteBuffer& inputBuffer)
    {
        auto tempVer = decltype(BYTE_BUFFER_VERSION){0};
        inputBuffer >> tempVer;
        if (tempVer == BYTE_BUFFER_VERSION )
        {
            NOP();
            return true;
        }

        return false;
    }

    void EditorComponent::saveToXML(const XML::Node& pt) const
    {
        const XML::Node component = pt.ensureChild(_name.c_str());

        for (const EditorComponentField& field : _fields)
        {
            if (!field._serialise)
            {
                continue;
            }

            switch(field._type)
            {
                case EditorComponentFieldType::DROPDOWN_TYPE:
                {
                    if (field._basicType == PushConstantType::UINT && field._basicTypeSize == PushConstantSize::DWORD)
                    {
                        saveFieldToXML(field, EnsureFieldNode(component, field._name));
                    }
                } break;
                case EditorComponentFieldType::SLIDER_TYPE:
                case EditorComponentFieldType::PUSH_TYPE:
                {
                    saveFieldToXML(field, EnsureFieldNode(component, field._name));
                } break;
                case EditorComponentFieldType::TRANSFORM:
                {
                    TransformComponent* transform = field.getPtr<TransformComponent>();

                    // Like the cached state: an edit may still wait for the next transform update
                    TransformValues values = Attorney::TransformComponentEditor::pendingLocalValues(*transform);
                    if (const SceneGraphNode* owner = transform->parentSGN(); owner != nullptr && owner->sceneGraph() != nullptr)
                    {
                        const SimulationBaseline& baseline = owner->sceneGraph()->parentScene().simulationBaseline();
                        if (const TransformValues* defaults = baseline.findTransform(owner->getGUID()))
                        {
                            values = *defaults;
                        }
                    }

                    const float3& scale = values._scale;
                    const float3& position = values._translation;
                    const vec3<Angle::DEGREES_F> orientationEuler = Angle::to_DEGREES(values._orientation.getEuler());
                    const XML::Node entry = EnsureFieldNode(component, field._name);

                    entry.ensureChild("position").setAttribute("x", position.x);
                    entry.ensureChild("position").setAttribute("y", position.y);
                    entry.ensureChild("position").setAttribute("z", position.z);

                    entry.ensureChild("orientation").setAttribute("x", orientationEuler.pitch);
                    entry.ensureChild("orientation").setAttribute("y", orientationEuler.yaw);
                    entry.ensureChild("orientation").setAttribute("z", orientationEuler.roll);

                    entry.ensureChild("scale").setAttribute("x", scale.x);
                    entry.ensureChild("scale").setAttribute("y", scale.y);
                    entry.ensureChild("scale").setAttribute("z", scale.z);

                    Attorney::TransformComponentEditor::onFileWriteStart(*transform, values, orientationEuler);
                }break;
                case EditorComponentFieldType::MATERIAL:
                {
                    field.getPtr<Material>()->saveToXML(EnsureFieldNode(component, field._name));
                }break;
                case EditorComponentFieldType::TEXT_TYPE:
                {
                    const Str<256> text = field.get<Str<256>>();
                    EnsureFieldNode(component, field._name).setText(std::string_view{ text.c_str(), text.size() });
                }break;
                default:
                case EditorComponentFieldType::BUTTON:
                {
                    //Skip
                } break;
                case EditorComponentFieldType::BOUNDING_BOX:
                {
                    BoundingBox bb{};
                    field.get<BoundingBox>(bb);
                    const XML::Node entry = EnsureFieldNode(component, field._name);

                    entry.ensureChild("aabb").ensureChild("min").setAttribute("x", bb._min.x);
                    entry.ensureChild("aabb").ensureChild("min").setAttribute("y", bb._min.y);
                    entry.ensureChild("aabb").ensureChild("min").setAttribute("z", bb._min.z);
                    entry.ensureChild("aabb").ensureChild("max").setAttribute("x", bb._max.x);
                    entry.ensureChild("aabb").ensureChild("max").setAttribute("y", bb._max.y);
                    entry.ensureChild("aabb").ensureChild("max").setAttribute("z", bb._max.z);
                } break;
                case EditorComponentFieldType::ORIENTED_BOUNDING_BOX:
                {
                    // We don't save this to XML!
                }break;
                case EditorComponentFieldType::BOUNDING_SPHERE:
                {
                    BoundingSphere bs = {};
                    field.get<BoundingSphere>(bs);
                    const XML::Node entry = EnsureFieldNode(component, field._name);

                    entry.ensureChild("aabb").ensureChild("center").setAttribute("x", bs._sphere.center.x);
                    entry.ensureChild("aabb").ensureChild("center").setAttribute("y", bs._sphere.center.y);
                    entry.ensureChild("aabb").ensureChild("center").setAttribute("z", bs._sphere.center.z);
                    entry.ensureChild("aabb").ensureChild("radius").setValue(bs._sphere.radius);
                }break;
            }
        }
    }

    void EditorComponent::loadFromXML(const XML::Node& pt)
    {
        if (const XML::Node component = pt.child(_name.c_str()); component.firstChild().valid())
        {
            _loading = true;
            SCOPE_EXIT
            {
                _loading = false;
            };
            for (EditorComponentField& field : _fields)
            {
                if (!field._serialise)
                {
                    continue;
                }

                const XML::Node entry = FieldNode(component, field._name);

                switch (field._type)
                {
                    case EditorComponentFieldType::DROPDOWN_TYPE:
                    {
                        if (field._basicType == PushConstantType::UINT && field._basicTypeSize == PushConstantSize::DWORD && entry.valid())
                        {
                            const std::optional<U32> value = entry.tryValue<U32>();
                            if (!value || *value < to_U32(field._range.x) || *value >= to_U32(field._range.y))
                            {
                                Console::errorfn(LOCALE_STR( "ERROR_ECS_INVALID_DROPDOWN_VALUE" ), entry.text(), _name.c_str(), entry.name());
                            }
                            else
                            {
                                field.set<U32>(*value);
                            }
                        }
                    } break;
                    case EditorComponentFieldType::SLIDER_TYPE:
                    case EditorComponentFieldType::PUSH_TYPE:
                    {
                        // Another field may already hold the value, like the direction and the transform of a light
                        if (entry.valid())
                        {
                            loadFieldFromXML(field, entry);
                        }
                    } break;
                    case EditorComponentFieldType::TRANSFORM:
                    {
                        TransformComponent* transform = field.getPtr<TransformComponent>();

                        float3 scale;
                        float3 position;
                        vec3<Angle::DEGREES_F> orientationEuler;

                        position.set(entry.child("position").attribute<F32>("x", 0.0f),
                                     entry.child("position").attribute<F32>("y", 0.0f),
                                     entry.child("position").attribute<F32>("z", 0.0f));

                        orientationEuler.pitch = entry.child("orientation").attribute<F32>("x", 0.0f);
                        orientationEuler.yaw = entry.child("orientation").attribute<F32>("y", 0.0f);
                        orientationEuler.roll = entry.child("orientation").attribute<F32>("z", 0.0f);

                        scale.set(entry.child("scale").attribute<F32>("x", 1.0f),
                                  entry.child("scale").attribute<F32>("y", 1.0f),
                                  entry.child("scale").attribute<F32>("z", 1.0f));

                        quatf rotation;
                        rotation.fromEuler(Angle::to_RADIANS(orientationEuler));
                        transform->setScale(scale);
                        transform->setRotation(rotation);
                        transform->setPosition(position);
                        Attorney::TransformComponentEditor::onFileRead(*transform, position, orientationEuler, scale);
                    } break;
                    case EditorComponentFieldType::MATERIAL:
                    {
                        Material* mat = field.getPtr<Material>();
                        mat->restoreFromXML(entry);
                    } break;
                    case EditorComponentFieldType::TEXT_TYPE:
                    {
                        if (entry.valid())
                        {
                            field.set<Str<256>>(Str<256>{ entry.text() });
                        }
                    } break;
                    default:
                    case EditorComponentFieldType::BUTTON:
                    {
                        // Skip
                    } break;
                    case EditorComponentFieldType::BOUNDING_BOX:
                    {
                        BoundingBox bb
                        {
                            float3
                            {
                                entry.child("aabb").child("min").attribute<F32>("x", -1.0f),
                                entry.child("aabb").child("min").attribute<F32>("y", -1.0f),
                                entry.child("aabb").child("min").attribute<F32>("z", -1.0f)
                            },
                            float3
                            {
                                entry.child("aabb").child("max").attribute<F32>("x", 1.0f),
                                entry.child("aabb").child("max").attribute<F32>("y", 1.0f),
                                entry.child("aabb").child("max").attribute<F32>("z", 1.0f)
                            }
                        };
                        field.set<BoundingBox>(bb);
                    } break;
                    case EditorComponentFieldType::ORIENTED_BOUNDING_BOX:
                    {
                        // We don't load this from XML!
                    }break;
                    case EditorComponentFieldType::BOUNDING_SPHERE:
                    {
                        BoundingSphere bs = {};
                        bs.setCenter(
                        {
                            entry.child("aabb").child("center").attribute<F32>("x", 0.f),
                            entry.child("aabb").child("center").attribute<F32>("y", 0.f),
                            entry.child("aabb").child("center").attribute<F32>("z", 0.f)
                        });
                        bs.setRadius(entry.child("aabb").child("radius").value<F32>(1.0f));
                        field.set<BoundingSphere>(bs);
                    } break;
                }
            }
        }
    }

    namespace
    {
        template<typename T>
        T GetClamped(const EditorComponentField& field, const XML::Node& entry)
        {
            T val = entry.value(field.get<T>());
            if ( field._clampOnLoad && field._range.max - field._range.min > 1.f )
            {
                CLAMP(val, static_cast<T>(field._range.min), static_cast<T>(field._range.max));
            }

            return val;
        }

        template<typename T, size_t num_comp>
        void saveVector(const XML::Node& entry, const EditorComponentField& field)
        {
            T data = {};
            field.get<T>(data);

            entry.setAttribute("x", data.x);
            entry.setAttribute("y", data.y);
            if constexpr (num_comp > 2)
            {
                entry.setAttribute("z", data.z);
                if constexpr(num_comp > 3)
                {
                    entry.setAttribute("w", data.w);
                }
            }
        }

        template<typename T, size_t num_comp>
        void loadVector(const XML::Node& entry, EditorComponentField& field)
        {
            T data = field.get<T>();

            data.x = entry.attribute("x", data.x);
            data.y = entry.attribute("y", data.y);

            if constexpr(num_comp > 2)
            {
                data.z = entry.attribute("z", data.z);
                if constexpr(num_comp > 3)
                {
                    data.w = entry.attribute("w", data.w);
                }
            }

            if (field._range.max - field._range.min > 1.f)
            {
                using U = decltype(data.x);

                CLAMP(data.x, static_cast<U>(field._range.min), static_cast<U>(field._range.max));
                CLAMP(data.y, static_cast<U>(field._range.min), static_cast<U>(field._range.max));
                if constexpr(num_comp > 2)
                {
                    CLAMP(data.z, static_cast<U>(field._range.min), static_cast<U>(field._range.max));
                    if constexpr(num_comp > 3)
                    {
                        CLAMP(data.w, static_cast<U>(field._range.min), static_cast<U>(field._range.max));
                    }
                }
            }

            field.set<T>(data);
        }

        template<typename T, size_t num_rows>
        void saveMatrix(const XML::Node& entry, const EditorComponentField& field)
        {
            T data = {};
            field.get<T>(data);

            entry.setAttribute("m00", data.m[0][0]);
            entry.setAttribute("m01", data.m[0][1]);
            entry.setAttribute("m10", data.m[1][0]);
            entry.setAttribute("m11", data.m[1][1]);

            if constexpr(num_rows > 2)
            {
                entry.setAttribute("m02", data.m[0][2]);
                entry.setAttribute("m12", data.m[1][2]);
                entry.setAttribute("m20", data.m[2][0]);
                entry.setAttribute("m21", data.m[2][1]);
                entry.setAttribute("m22", data.m[2][2]);

                if constexpr(num_rows > 3)
                {
                    entry.setAttribute("m03", data.m[0][3]);
                    entry.setAttribute("m13", data.m[1][3]);
                    entry.setAttribute("m23", data.m[2][3]);
                    entry.setAttribute("m30", data.m[3][0]);
                    entry.setAttribute("m31", data.m[3][1]);
                    entry.setAttribute("m32", data.m[3][2]);
                    entry.setAttribute("m33", data.m[3][3]);
                }
            }
        }

        template<typename T, size_t num_rows>
        void loadMatrix(const XML::Node& entry, EditorComponentField& field)
        {
            T data = field.get<T>();

            data.m[0][0] = entry.attribute("m00", data.m[0][0]);
            data.m[0][1] = entry.attribute("m01", data.m[0][1]);
            data.m[1][0] = entry.attribute("m10", data.m[1][0]);
            data.m[1][1] = entry.attribute("m11", data.m[1][1]);

            if constexpr(num_rows > 2)
            {
                data.m[0][2] = entry.attribute("m02", data.m[0][2]);
                data.m[1][2] = entry.attribute("m12", data.m[1][2]);
                data.m[2][0] = entry.attribute("m20", data.m[2][0]);
                data.m[2][1] = entry.attribute("m21", data.m[2][1]);
                data.m[2][2] = entry.attribute("m22", data.m[2][2]);

                if constexpr(num_rows > 3)
                {
                    data.m[0][3] = entry.attribute("m03", data.m[0][3]);
                    data.m[1][3] = entry.attribute("m13", data.m[1][3]);
                    data.m[2][3] = entry.attribute("m23", data.m[2][3]);
                    data.m[3][0] = entry.attribute("m30", data.m[3][0]);
                    data.m[3][1] = entry.attribute("m31", data.m[3][1]);
                    data.m[3][2] = entry.attribute("m32", data.m[3][2]);
                    data.m[3][3] = entry.attribute("m33", data.m[3][3]);
                }
            }

            if (field._range.max - field._range.min > 1.f)
            {
                using U = std::remove_reference_t<decltype(T::mat[0])>;
                for (U8 i = 0u; i < num_rows * num_rows; ++i)
                {
                    CLAMP(data.mat[i], static_cast<U>(field._range.min), static_cast<U>(field._range.max));
                }
            }

            field.set<T>(data);
        }
    }

    void EditorComponent::saveFieldToXML( const EditorComponentField& field, const XML::Node& entry ) const
    {
        if ( field.visitNumericType(
                [&field, &entry]<typename Scalar>()
                {
                    entry.setValue( field.get<Scalar>() );
                },
                [&field, &entry]<typename VecType, typename Scalar, size_t N>()
                {
                    saveVector<VecType, N>( entry, field );
                },
                [&field, &entry]<typename MatType, typename Scalar, size_t N>()
                {
                    saveMatrix<MatType, N>( entry, field );
                } ) )
        {
            return;
        }

        switch ( field._basicType )
        {
            case PushConstantType::BOOL:
            {
                entry.setValue( field.get<bool>() );
            } break;
            case PushConstantType::FCOLOUR3:
            {
                FColour3 data = {};
                field.get<FColour3>( data );
                entry.setAttribute( "r", data.r );
                entry.setAttribute( "g", data.g );
                entry.setAttribute( "b", data.b );
            } break;
            case PushConstantType::FCOLOUR4:
            {
                FColour4 data = {};
                field.get<FColour4>( data );
                entry.setAttribute( "r", data.r );
                entry.setAttribute( "g", data.g );
                entry.setAttribute( "b", data.b );
                entry.setAttribute( "a", data.a );
            } break;
            default: break;
        }
    }

    void EditorComponent::loadFieldFromXML( EditorComponentField& field, const XML::Node& entry )
    {
        if ( field.visitNumericType(
                [&field, &entry]<typename Scalar>()
                {
                    field.set<Scalar>( GetClamped<Scalar>( field, entry ) );
                },
                [&field, &entry]<typename VecType, typename Scalar, size_t N>()
                {
                    loadVector<VecType, N>( entry, field );
                },
                [&field, &entry]<typename MatType, typename Scalar, size_t N>()
                {
                    loadMatrix<MatType, N>( entry, field );
                } ) )
        {
            return;
        }

        switch ( field._basicType )
        {
            case PushConstantType::BOOL:
            {
                // Setting the current value again could still change child nodes
                if ( const std::optional<bool> val = entry.tryValue<bool>(); val )
                {
                    field.set<bool>( *val );
                }
            } break;
            case PushConstantType::FCOLOUR3:
            {
                FColour3 data = field.get<FColour3>();
                data.set( entry.attribute( "r", data.r ),
                          entry.attribute( "g", data.g ),
                          entry.attribute( "b", data.b ) );
                field.set<FColour3>( data );
            } break;
            case PushConstantType::FCOLOUR4:
            {
                FColour4 data = field.get<FColour4>();
                data.set( entry.attribute( "r", data.r ),
                          entry.attribute( "g", data.g ),
                          entry.attribute( "b", data.b ),
                          entry.attribute( "a", data.a ) );
                field.set<FColour4>( data );
            } break;
            default: break;
        }
    }
} //namespace Divide

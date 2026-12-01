

#include "Headers/NavigationComponent.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide {

namespace
{
    constexpr const char* g_navigationContextNames[] =
    {
        "Obstacle",
        "Ignore"
    };

    template<typename Value, typename Getter>
    vector<std::pair<I64, Value>> CaptureNavigationDescendantValues(SceneGraphNode& parent, Getter&& getter)
    {
        vector<std::pair<I64, Value>> values;
        const auto capture = [&values, &getter](auto&& self, SceneGraphNode& node) -> void
        {
            const SceneGraphNode::ChildContainer& children = node.getChildren();
            SharedLock<SharedMutex> r_lock(children._lock);
            for (U32 i = 0u; i < children._count; ++i)
            {
                SceneGraphNode* child = children._data[i];
                if (NavigationComponent* component = child->get<NavigationComponent>())
                {
                    values.emplace_back(child->getGUID(), getter(*component));
                    self(self, *child);
                }
            }
        };
        capture(capture, parent);
        return values;
    }

    template<typename Value, typename Getter, typename LocalSetter, typename ForwardSetter>
    EditorComponentField::UndoSetter MakeNavigationUndoSetter(NavigationComponent& parentComponent,
                                                               SceneGraph& sceneGraph,
                                                               SceneGraphNode& parentNode,
                                                               const Value oldValue,
                                                               Getter&& getter,
                                                               LocalSetter&& localSetter,
                                                               ForwardSetter&& forwardSetter)
    {
        const vector<std::pair<I64, Value>> previousValues =
            CaptureNavigationDescendantValues<Value>(parentNode, getter);
        NavigationComponent* parent = &parentComponent;
        SceneGraph* graph = &sceneGraph;

        return [parent,
                graph,
                oldValue,
                previousValues,
                localSetter = std::forward<LocalSetter>(localSetter),
                forwardSetter = std::forward<ForwardSetter>(forwardSetter)](const void* value)
        {
            const Value targetValue = *static_cast<const Value*>(value);
            if (targetValue == oldValue)
            {
                localSetter(*parent, oldValue);
                for (const auto& [guid, previousValue] : previousValues)
                {
                    SceneGraphNode* node = graph->findNode(guid);
                    if (node != nullptr)
                    {
                        if (NavigationComponent* component = node->get<NavigationComponent>())
                        {
                            localSetter(*component, previousValue);
                        }
                    }
                }
            }
            else
            {
                forwardSetter(*parent, targetValue);
            }
        };
    }
}

DVD_INSTANTIATE_SGN_COMPONENT_NODE_OPS(NavigationComponent);

void NavigationComponent::RegisterFields(EditorComponent& editorComponent, const FieldBindings& bindings)
{
    EditorComponentField contextField = {};
    contextField._name = NAVIGATION_CONTEXT_FIELD;
    contextField._type = EditorComponentFieldType::DROPDOWN_TYPE;
    contextField._basicType = PushConstantType::UINT;
    contextField._range = { 0.f, to_F32(std::size(g_navigationContextNames)) };
    contextField._dataGetter = [bindings](void* dataOut, [[maybe_unused]] void* user_data)
    {
        *static_cast<U32*>(dataOut) = to_U32(bindings._getContext());
    };
    contextField._dataSetter = [bindings](const void* data, [[maybe_unused]] void* user_data)
    {
        const U32 value = *static_cast<const U32*>(data);
        if (value < std::size(g_navigationContextNames))
        {
            bindings._setContext(static_cast<NavigationContext>(value));
        }
    };
    contextField._undoDataSetterFactory = bindings._makeContextUndoSetter;
    contextField._displayNameGetter = [](const U32 index, [[maybe_unused]] void* user_data) noexcept
    {
        return index < std::size(g_navigationContextNames) ? g_navigationContextNames[index] : "Invalid";
    };
    editorComponent.registerField(MOV(contextField));

    EditorComponentField detailField = {};
    detailField._name = DETAIL_OVERRIDE_FIELD;
    detailField._type = EditorComponentFieldType::PUSH_TYPE;
    detailField._basicType = PushConstantType::BOOL;
    detailField._tooltip = "Use the node's full geometry instead of its bounding box when baking the navmesh";
    detailField._dataGetter = [bindings](void* dataOut, [[maybe_unused]] void* user_data)
    {
        *static_cast<bool*>(dataOut) = bindings._getDetailOverride();
    };
    detailField._dataSetter = [bindings](const void* data, [[maybe_unused]] void* user_data)
    {
        bindings._setDetailOverride(*static_cast<const bool*>(data));
    };
    detailField._undoDataSetterFactory = bindings._makeDetailOverrideUndoSetter;
    editorComponent.registerField(MOV(detailField));
}

NavigationComponent::NavigationComponent(SceneGraphNode* parentSGN, PlatformContext& context)
    : BaseComponentType<NavigationComponent, ComponentType::NAVIGATION>(parentSGN, context),
      _navigationContext(NavigationContext::NODE_IGNORE),
      _overrideNavMeshDetail(false)
{
    RegisterFields(editorComponent(),
    {
        ._getContext = [this]() noexcept { return _navigationContext; },
        ._setContext = [this](const NavigationContext value) { navigationContext(value); },
        ._makeContextUndoSetter = [this](const void* oldValue, const void*)
        {
            const NavigationContext oldContext = static_cast<NavigationContext>(*static_cast<const U32*>(oldValue));
            const EditorComponentField::UndoSetter undoSetter =
                MakeNavigationUndoSetter(*this,
                                         *_parentSGN->sceneGraph(),
                                         *_parentSGN,
                                         oldContext,
                                         [](const NavigationComponent& component) { return component.navigationContext(); },
                                         [](NavigationComponent& component, const NavigationContext value) { component._navigationContext = value; },
                                         [](NavigationComponent& component, const NavigationContext value) { component.navigationContext(value); });
            return [undoSetter](const void* value)
            {
                const NavigationContext context = static_cast<NavigationContext>(*static_cast<const U32*>(value));
                undoSetter(&context);
            };
        },
        ._getDetailOverride = [this]() noexcept { return _overrideNavMeshDetail; },
        ._setDetailOverride = [this](const bool value) { navigationDetailOverride(value); },
        ._makeDetailOverrideUndoSetter = [this](const void* oldValue, const void*)
        {
            return MakeNavigationUndoSetter(*this,
                                            *_parentSGN->sceneGraph(),
                                            *_parentSGN,
                                            *static_cast<const bool*>(oldValue),
                                            [](const NavigationComponent& component) { return component.navMeshDetailOverride(); },
                                            [](NavigationComponent& component, const bool value) { component._overrideNavMeshDetail = value; },
                                            [](NavigationComponent& component, const bool value) { component.navigationDetailOverride(value); });
        }
    });
}

void NavigationComponent::navigationContext(const NavigationContext& newContext)
{
    _navigationContext = newContext;

    const SceneGraphNode::ChildContainer& children = _parentSGN->getChildren();
    SharedLock<SharedMutex> r_lock(children._lock);
    const U32 childCount = children._count;
    for (U32 i = 0u; i < childCount; ++i)
    {
        NavigationComponent* navComp = children._data[i]->get<NavigationComponent>();
        if (navComp != nullptr)
        {
            navComp->navigationContext(newContext);
        }
    }
}

void NavigationComponent::navigationDetailOverride(const bool detailOverride)
{
    _overrideNavMeshDetail = detailOverride;

    const SceneGraphNode::ChildContainer& children = _parentSGN->getChildren();
    SharedLock<SharedMutex> r_lock(children._lock);
    const U32 childCount = children._count;
    for (U32 i = 0u; i < childCount; ++i)
    {
        NavigationComponent* navComp = children._data[i]->get<NavigationComponent>();
        if (navComp != nullptr)
        {
            navComp->navigationDetailOverride(detailOverride);
        }
    }
}
} //namespace Divide

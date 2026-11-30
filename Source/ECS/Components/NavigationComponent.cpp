

#include "Headers/NavigationComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide {

namespace
{
    constexpr const char* g_navigationContextNames[] =
    {
        "Obstacle",
        "Ignore"
    };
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
        ._getDetailOverride = [this]() noexcept { return _overrideNavMeshDetail; },
        ._setDetailOverride = [this](const bool value) { navigationDetailOverride(value); }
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



#include "Headers/SelectionComponent.h"
#include "Headers/RenderingComponent.h"

#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide
{
    DVD_INSTANTIATE_SGN_COMPONENT_NODE_OPS(SelectionComponent);

    namespace
    {
        constexpr const char* HIGHLIGHT_CHANNEL_NAMES[] = { "None", "Team 1", "Team 2", "Team 3", "Team 4", "Team 5" };
        static_assert( std::size( HIGHLIGHT_CHANNEL_NAMES ) == Config::Stencil::TEAM_HIGHLIGHT_CHANNEL_COUNT + 1u );
    }

    std::atomic<U32> SelectionComponent::s_highlightChannelUsers{ 0u };

    SelectionComponent::SelectionComponent(SceneGraphNode* parentSGN, PlatformContext& context)
        : BaseComponentType<SelectionComponent, ComponentType::SELECTION>(parentSGN, context)
    {
        EditorComponentField hoverHighlightField = {};
        hoverHighlightField._name = "Show Hover Highlight";
        hoverHighlightField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data) { *static_cast<bool*>(dataOut) = hoverHighlightEnabled(); };
        hoverHighlightField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data) { hoverHighlightEnabled(*static_cast<const bool*>(data)); };
        hoverHighlightField._type = EditorComponentFieldType::SWITCH_TYPE;
        hoverHighlightField._basicType = PushConstantType::BOOL;
        hoverHighlightField._readOnly = false;

        _editorComponent.registerField(MOV(hoverHighlightField));


        EditorComponentField selectHighlightField = {};
        selectHighlightField._name = "Show Select Highlight";
        selectHighlightField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data) { *static_cast<bool*>(dataOut) = selectionHighlightEnabled(); };
        selectHighlightField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data) { selectionHighlightEnabled(*static_cast<const bool*>(data)); };
        selectHighlightField._type = EditorComponentFieldType::SWITCH_TYPE;
        selectHighlightField._basicType = PushConstantType::BOOL;
        selectHighlightField._readOnly = false;

        _editorComponent.registerField(MOV(selectHighlightField));


        EditorComponentField selectWidgetField = {};
        selectWidgetField._name = "Show Select Widget";
        selectWidgetField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data) { *static_cast<bool*>(dataOut) = selectionWidgetEnabled(); };
        selectWidgetField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data)
        {
            selectionWidgetEnabled(*static_cast<const bool*>(data));
            RefreshSelectionWidget(*_parentSGN);
        };
        selectWidgetField._type = EditorComponentFieldType::SWITCH_TYPE;
        selectWidgetField._basicType = PushConstantType::BOOL;
        selectWidgetField._readOnly = false;

        _editorComponent.registerField(MOV(selectWidgetField));


        EditorComponentField highlightChannelField = {};
        highlightChannelField._name = "Highlight Channel";
        highlightChannelField._tooltip = "Outline colour while the node is neither hovered nor selected";
        highlightChannelField._dataGetter = [this](void* dataOut, [[maybe_unused]] void* user_data) { *static_cast<U32*>(dataOut) = highlightChannel(); };
        highlightChannelField._dataSetter = [this](const void* data, [[maybe_unused]] void* user_data) { highlightChannel(to_U8(*static_cast<const U32*>(data))); };
        highlightChannelField._displayNameGetter = [](const U32 index, [[maybe_unused]] void* user_data) noexcept
        {
            return index < std::size(HIGHLIGHT_CHANNEL_NAMES) ? HIGHLIGHT_CHANNEL_NAMES[index] : "";
        };
        highlightChannelField._type = EditorComponentFieldType::DROPDOWN_TYPE;
        highlightChannelField._basicType = PushConstantType::UINT;
        highlightChannelField._range = { 0.f, to_F32(std::size(HIGHLIGHT_CHANNEL_NAMES)) };
        highlightChannelField._readOnly = false;

        _editorComponent.registerField(MOV(highlightChannelField));
    }

    SelectionComponent::~SelectionComponent()
    {
        highlightChannel(Config::Stencil::NO_HIGHLIGHT_CHANNEL);
    }

    void SelectionComponent::highlightChannel(const U8 channel) noexcept
    {
        if (!DIVIDE_ASSERT(channel <= Config::Stencil::TEAM_HIGHLIGHT_CHANNEL_COUNT, "Highlight channel is reserved for the engine"))
        {
            return;
        }

        const bool wasUsed = _highlightChannel != Config::Stencil::NO_HIGHLIGHT_CHANNEL;
        const bool isUsed  = channel != Config::Stencil::NO_HIGHLIGHT_CHANNEL;
        _highlightChannel  = channel;
        if (isUsed && !wasUsed)
        {
            s_highlightChannelUsers.fetch_add(1u, std::memory_order_relaxed);
        }
        else if (wasUsed && !isUsed)
        {
            s_highlightChannelUsers.fetch_sub(1u, std::memory_order_relaxed);
        }
    }

    void SelectionComponent::RefreshSelectionWidget(const SceneGraphNode& node)
    {
        RenderingComponent* rendering = node.get<RenderingComponent>();
        if (rendering == nullptr)
        {
            return;
        }

        const SelectionComponent* selection = node.get<SelectionComponent>();
        const bool isEnabled = selection == nullptr || selection->selectionWidgetEnabled();
        const bool isShown   = isEnabled && node.hasFlag(SceneGraphNode::Flags::SELECTED);
        rendering->toggleRenderOption(RenderingComponent::RenderOptions::RENDER_SELECTION, isShown, false);
    }

    U8 SelectionComponent::ActiveHighlightChannel(const SceneGraphNode& node)
    {
        bool selected = node.hasFlag(SceneGraphNode::Flags::SELECTED);
        bool hovered  = node.hasFlag(SceneGraphNode::Flags::HOVERED);
        if (selected || hovered)
        {
            const SceneGraphNode* switchOwner = &node;
            while (switchOwner != nullptr && !switchOwner->HasComponents(ComponentType::SELECTION))
            {
                switchOwner = switchOwner->parent();
            }
            if (switchOwner != nullptr)
            {
                const SelectionComponent* comp = switchOwner->get<SelectionComponent>();
                selected = selected && comp->selectionHighlightEnabled();
                hovered  = hovered && comp->hoverHighlightEnabled();
            }
        }

        U8 gameChannel = Config::Stencil::NO_HIGHLIGHT_CHANNEL;
        if (!selected && !hovered && s_highlightChannelUsers.load(std::memory_order_relaxed) != 0u)
        {
            for (const SceneGraphNode* it = &node; it != nullptr && gameChannel == Config::Stencil::NO_HIGHLIGHT_CHANNEL; it = it->parent())
            {
                if (it->HasComponents(ComponentType::SELECTION))
                {
                    gameChannel = it->get<SelectionComponent>()->highlightChannel();
                }
            }
        }

        return PickHighlightChannel(selected, hovered, gameChannel);
    }

} //namespace Divide

// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_EDITOR_COMPONENT_TEST_ACCESS_H_
#define DVD_EDITOR_COMPONENT_TEST_ACCESS_H_

#include "ECS/Components/Headers/EditorComponent.h"

namespace Divide::Attorney
{
    class EditorComponentTestAccess
    {
    public:
        [[nodiscard]] static bool Notify( const EditorComponent& component, const EditorComponentField& field )
        {
            return component.onChanged( field );
        }

        static void Save( const EditorComponent& component, const XML::Node& treeOut )
        {
            component.saveToXML( treeOut );
        }

        static void Load( EditorComponent& componentInOut, const XML::Node& tree )
        {
            componentInOut.loadFromXML( tree );
        }
    };
}

#endif // DVD_EDITOR_COMPONENT_TEST_ACCESS_H_

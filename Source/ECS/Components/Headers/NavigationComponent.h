/*
Copyright (c) 2018 DIVIDE-Studio
Copyright (c) 2009 Ionut Cava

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
#ifndef DVD_NAVIGATION_COMPONENT_H_
#define DVD_NAVIGATION_COMPONENT_H_

#include "SGNComponent.h"

#include <functional>

namespace Divide {

class SceneGraphNode;
BEGIN_COMPONENT(Navigation, ComponentType::NAVIGATION)
public:
    enum class NavigationContext :U32 {
        NODE_OBSTACLE = 0,
        NODE_IGNORE
    };

    // EditorComponentField::_name is Str<32>; keep these under 32 characters.
    // Scene XML tags are the MakeXMLSafe() forms: Navigation__Context (0 = obstacle, 1 = ignore) and Detail__Override (bool).
    static constexpr const char* NAVIGATION_CONTEXT_FIELD = "Navigation Context";
    static constexpr const char* DETAIL_OVERRIDE_FIELD = "Detail Override";

    /// Accessors bound to the component state; lets the serialized fields be exercised without a scene graph node
    struct FieldBindings
    {
        std::function<NavigationContext()> _getContext;
        std::function<void(NavigationContext)> _setContext;
        EditorComponentField::UndoSetterFactory _makeContextUndoSetter;
        std::function<bool()> _getDetailOverride;
        std::function<void(bool)> _setDetailOverride;
        EditorComponentField::UndoSetterFactory _makeDetailOverrideUndoSetter;
    };

    static void RegisterFields(EditorComponent& editorComponent, const FieldBindings& bindings);

    NavigationComponent(SceneGraphNode* parentSGN, PlatformContext& context);

    [[nodiscard]] const NavigationContext& navigationContext() const noexcept {
        return _navigationContext;
    }

    [[nodiscard]] bool navMeshDetailOverride() const noexcept { return _overrideNavMeshDetail; }

    void navigationContext(const NavigationContext& newContext);

    void navigationDetailOverride(bool detailOverride);

   protected:
    NavigationContext _navigationContext;
    bool _overrideNavMeshDetail;
END_COMPONENT(Navigation);

}  // namespace Divide

#endif //DVD_NAVIGATION_COMPONENT_H_

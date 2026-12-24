// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_WORKSPACE_EDITORS_H_
#define DVD_WORKSPACE_EDITORS_H_

#include "Platform/File/Headers/ResourcePath.h"

#include <string>
#include <vector>

namespace Divide::Launcher
{
    struct WorkspaceEditor
    {
        const char* _name;
        std::string _label;
        std::filesystem::path _executable;
        bool _newWindow;
    };

    // In preference order, at most one executable for each editor.
    [[nodiscard]] std::vector<WorkspaceEditor> FindWorkspaceEditors();
}

#endif // DVD_WORKSPACE_EDITORS_H_

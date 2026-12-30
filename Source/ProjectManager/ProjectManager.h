/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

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
#ifndef DVD_PROJECTMANAGER_H
#define DVD_PROJECTMANAGER_H



struct SDL_Texture;
struct SDL_Surface;
struct SDL_Renderer;

constexpr const char* WINDOW_TITLE_FALLBACK = "Divide-Framework project manager";
constexpr const char* ASSETS_FOLDER_NAME = "Assets";
constexpr const char* ICONS_FOLDER_NAME = "Icons";
constexpr const char* CONFIG_FOLDER_NAME = "Config";
constexpr const char* USER_DATA_FOLDER_NAME = "UserData";
constexpr const char* EDITOR_FOLDER_NAME = "Editor";
constexpr const char* PROJECTS_FOLDER_NAME = "Projects";
constexpr const char* PROJECT_CONFIG_FILE_NAME = Divide::Config::PROJECT_CONFIG_FILE_NAME;

enum LaunchMode : uint8_t
{
    EDITOR = 0,
    GAME = 1
};

#if defined(IS_WINDOWS_BUILD)
constexpr const char* ENGINE_EXECUTABLE_NAME = "Divide-Framework.exe";
#else //IS_WINDOWS_BUILD
constexpr const char* ENGINE_EXECUTABLE_NAME = "Divide-Framework";
#endif //IS_WINDOWS_BUILD

constexpr const char* DEFAULT_ICON_NAME = "box-unpacking.png";

#endif //DVD_PROJECTMANAGER_H

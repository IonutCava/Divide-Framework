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
#ifndef DVD_EDITOR_SOLUTION_EXPLORER_H_
#define DVD_EDITOR_SOLUTION_EXPLORER_H_

#include "Editor/Headers/NodeCreator.h"
#include "Editor/Widgets/Headers/DockedWindow.h"
#include "Core/Headers/PlatformContextComponent.h"

namespace Divide {

class Camera;
class ProjectManager;
class Scene;
class SceneGraphNode;
FWD_DECLARE_MANAGED_CLASS(SceneNode);

class SolutionExplorerWindow final : public DockedWindow, public PlatformContextComponent {
  public:
      enum class Content : U8
      {
          Hierarchy,
          Diagnostics,
          DayNight
      };

      struct FrameRateLimitState
      {
          static constexpr I32 MIN_FPS = 10;
          static constexpr I32 MAX_FPS = 320;

          void observe(const I16 configuredLimit) noexcept
          {
              if (configuredLimit > 0)
              {
                  _lastPositiveLimit = configuredLimit;
              }
          }

          [[nodiscard]] I16 lastPositiveLimit() const noexcept { return _lastPositiveLimit; }

          [[nodiscard]] bool setEnabled(const bool enabled, I16& configuredLimit) noexcept
          {
              observe(configuredLimit);
              if (enabled == (configuredLimit > 0))
              {
                  return false;
              }
              configuredLimit = enabled ? _lastPositiveLimit : 0;
              return true;
          }

          [[nodiscard]] bool setValue(const I32 value, I16& configuredLimit) noexcept
          {
              if (configuredLimit <= 0)
              {
                  return false;
              }
              const I16 newLimit = to_I16(std::clamp(value, MIN_FPS, MAX_FPS));
              observe(newLimit);
              return std::exchange(configuredLimit, newLimit) != newLimit;
          }

      private:
          I16 _lastPositiveLimit = 120;
      };

      SolutionExplorerWindow(Editor& parent, PlatformContext& context, const Descriptor& descriptor, Content content = Content::Hierarchy);
      ~SolutionExplorerWindow() override;

      void drawInternal() override;

      [[nodiscard]] bool treeFocused() const noexcept { return visible() && _treeFocused; }
      /// Menu entries for what can be done with all selected nodes
      void drawSelectionActions( bool inHierarchy );
      /// Asks first if Undo can't bring them back. False if nothing is selected
      bool removeSelectedNodes();
      /// False if nothing is selected
      bool duplicateSelectedNodes();
      /// Opens a text field in place of the name. False if nothing is selected
      bool renameSelectedNode();
  protected:
      void backgroundUpdateInternal() override;
      void drawHierarchy(ProjectManager* projectManager, Scene* activeScene, bool sceneValid);
      void drawDiagnostics();
      void drawDayNight(Scene* activeScene);
      void drawFrameRateLimit();
      void sampleFrameTime();
      void releasePerformanceQueries();
      void drawRemoveNodeDialog();
      void drawRenameField( const char* currentName );
      /// Applies the name, also if the text field is no longer drawn because a parent was closed
      void finishRenaming();
      [[nodiscard]] std::span<const I64> selectedNodes() const;
      /// Runs the action, or shows why it's blocked. False if there are no nodes
      bool applyToNodes( const NodeCreator::NodeSet& nodes, const DELEGATE<void>& action ) const;
      void drawReparentNodeDialog();
      void drawChangeParentWindow();
      void drawContextMenu(SceneGraphNode* sgn);

      void printCameraNode(ProjectManager* projectManager, Camera* const camera) const;
      void printSceneGraphNode(ProjectManager* projectManager, SceneGraphNode* sgn, I32 nodeIDX, bool open, bool secondaryView, bool modifierPressed);

      void goToNode(const SceneGraphNode* sgn) const;
      void saveNode(const SceneGraphNode* sgn) const;
      void loadNode(SceneGraphNode* sgn) const;
      [[nodiscard]] bool nodeHasChildrenInView(const SceneGraphNode* sgn) const;
  private:
      struct Renaming
      {
          std::string _newName;
          I64         _nodeGUID = -1;
          bool        _started  = false; ///< The text field was given the keyboard
          bool        _focused  = false;
          bool        _drawn    = false;
      };

      static constexpr I32 FRAME_TIME_HISTORY_SIZE = 32;

      const Content _content;
      FrameRateLimitState _frameRateLimitState;
      std::array<F32, FRAME_TIME_HISTORY_SIZE> _frameTimes{};
      std::array<F32, FRAME_TIME_HISTORY_SIZE> _frameTimeAverages{};
      I32 _frameTimeIndex = 0;
      I32 _frameTimeAverageCount = 0;
      F32 _frameTimeAccum = 0.f;
      F32 _frameTimeAverage = 0.f;
      F32 _maxFrameTime = 0.f;
      bool _panelEnabledPerformanceStats = false;
      bool _panelEnabledPipelineStats = false;
      U32 _maxLocksInFlight = 0u;

      ImGuiTextFilter _filter;
      Renaming _renaming;
      NodeCreator::NodeSet _removalToConfirm;
      Str<64> _lostNodeName; ///< The confirmation names it
      I64 _lastAddedGUID = -1;
      const SceneGraphNode* _nodeToReveal = nullptr; ///< Only while drawing the hierarchy
      const SceneGraphNode* _nodeToSave = nullptr;   ///< Only while drawing the hierarchy
      SceneGraphNode* _nodeToLoad = nullptr;         ///< Only while drawing the hierarchy
      bool _removeSelection = false;                 ///< Only while drawing the hierarchy
      bool _treeFocused = false;
      /// Used when changing parents
      bool _reparentSelectRequested = false;
      bool _reparentConfirmRequested = false;
      I64                           _childNodeGUID            = -1;
      I64                           _tempParentGUID           = -1;
      [[nodiscard]] SceneGraphNode* resolveNode( I64 guid ) const;
};
} //namespace Divide

#endif //DVD_EDITOR_SOLUTION_EXPLORER_H_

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
#ifndef DVD_AI_TEAM_H_
#define DVD_AI_TEAM_H_

#include "AI/Headers/AIEntity.h"

namespace Divide {

class TaskPool;

namespace AI {

class AIManager;

namespace Navigation {
    class DivideDtCrowd;
    class NavigationMesh;
}

namespace Attorney {
    class AITeamTestAccess;
}

class AITeam final : public GUIDWrapper {
    friend class Attorney::AITeamTestAccess;

   public:
    using CrowdPtr = std::unique_ptr<Navigation::DivideDtCrowd>;
    using AITeamCrowd = hashMap<AIEntity::PresetAgentRadius, CrowdPtr>;
    using TeamMap = hashMap<I64, AIEntity*>;

   public:
    AITeam(U32 id, AIManager& parentManager);
    ~AITeam() override;

    inline Navigation::DivideDtCrowd* getCrowd(const AIEntity::PresetAgentRadius radius) const {
        SharedLock<SharedMutex> r_lock(_crowdMutex);
        const AITeamCrowd::const_iterator it = _aiTeamCrowd.find(radius);
        if (it != std::end(_aiTeamCrowd)) {
            return it->second.get();
        }
        return nullptr;
    }

    bool addTeamMember(AIEntity* entity);
    bool removeTeamMember(AIEntity* entity);

    const TeamMap& getTeamMembers() const { return _team; }

    PROPERTY_RW(U32, teamID, U32_MAX);

   protected:
    friend class AIManager;
    /// Update the crowding system
    void resetCrowd();
    [[nodiscard]] bool processInput(TaskPool& parentPool, U64 deltaTimeUS);
    [[nodiscard]] bool processData(TaskPool& parentPool, U64 deltaTimeUS);
    [[nodiscard]] bool update(TaskPool& parentPool, U64 deltaTimeUS);
    /// Serial, on the calling thread. A member may leave the team from its own postUpdate.
    void postUpdate();
    void addCrowd(AIEntity::PresetAgentRadius radius, Navigation::NavigationMesh* navMesh);
    void removeCrowd(AIEntity::PresetAgentRadius radius);

   protected:
    [[nodiscard]] vector<AIEntity*> getEntityList() const;
    /// Per-tick snapshot of the members in the calling thread's frame arena. Valid until that thread's next frame reset
    [[nodiscard]] frame_vector<AIEntity*> getFrameEntityList() const;

   private:
    TeamMap _team;
    AIManager& _parentManager;
    AITeamCrowd _aiTeamCrowd;
    mutable SharedMutex _updateMutex;
    mutable SharedMutex _crowdMutex;
};

}  // namespace AI
}  // namespace Divide

#endif //DVD_AI_TEAM_H_



#include "WorldState.h"

namespace Divide::goap
{

WorldState::WorldState(const string& name)  noexcept 
    : priority_( 0 )
    , name_( name )
{
    //nop
}

void WorldState::setVariable(const I32 var_id, const bool value) 
{
    vars_[var_id] = value;
}

bool WorldState::getVariable(const I32 var_id) const {
    const auto it = vars_.find(var_id);
    if (it == vars_.end()) {
        DIVIDE_UNEXPECTED_CALL_MSG("WorldState::getVariable: unknown variable");
    }
    return it->second;
}


bool WorldState::operator==(const WorldState& other) const {
    return (vars_ == other.vars_);
}

bool WorldState::meetsGoal(const WorldState& goal_state) const
{
    for (const auto& kv : goal_state.vars_) {
        const auto it = vars_.find(kv.first);
        if (it == vars_.end() || it->second != kv.second) {
            return false;
        }
    }
    return true;
}

I32 WorldState::distanceTo(const WorldState& goal_state) const
{
    I32 result = 0;

    for (const auto& kv : goal_state.vars_) {
        auto itr = vars_.find(kv.first);
        if (itr == end(vars_) || itr->second != kv.second) {
            ++result;
        }
    }

    return result;
}

string WorldState::toString() const
{
    string ret = "WorldState { ";
    for ( const auto& kv : vars_ )
    {
        ret.append(kv.second ? "TRUE " : "FALSE ");
    }
    ret.append("}");

    return ret;
}

} //namespace Divide::goap

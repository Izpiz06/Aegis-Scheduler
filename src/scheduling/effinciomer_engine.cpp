#include "aegis/scheduling/effinciomer_engine.h"
#include <algorithm>
#include <sstream>

float NodeContentionState::max_temp() const {
    float m = 0.0f;
    for (float t : temp) {
        if (t > m) m = t;
    }
    return m;
}

EffinciomerEngine::EffinciomerEngine(AegisMetaPolicy policy, EffinciomerConfig cfg)
    : policy_(policy),
      cfg_(cfg) {}

void EffinciomerEngine::set_policy(AegisMetaPolicy policy) {
    policy_ = policy;
}

AegisMetaPolicy EffinciomerEngine::get_policy() const {
    return policy_;
}

std::vector<ContentionEvent> EffinciomerEngine::update_node_telemetry(int node_id,
                                                               const ResourceVec& combined_load,
                                                               bool ipc_drop) {
    std::vector<ContentionEvent> emitted;
    NodeContentionState& st = node_states_[node_id];

    ResourceDomain hottest = ResourceDomain::CPU;
    float max_t = 0.0f;

    for (std::size_t d = 0; d < 5; ++d) {
        if (combined_load[d] >= cfg_.saturation_knee || ipc_drop) {
            st.temp[d] = std::min(2.0f, st.temp[d] + cfg_.heat_step);
        } else {
            st.temp[d] *= cfg_.decay;
        }
        if (st.temp[d] > max_t) {
            max_t = st.temp[d];
            hottest = static_cast<ResourceDomain>(d);
        }
    }

    if (max_t >= cfg_.hot_threshold) {
        ++st.consecutive_hot_ticks;
        if (st.mode != DispatchMode::PESSIMISTIC) {
            st.mode = DispatchMode::PESSIMISTIC;
            ++st.mode_switches;
            ContentionEvent ev{
                node_id, DispatchMode::PESSIMISTIC, false, hottest, max_t,
                "Node switched OPTIMISTIC -> PESSIMISTIC on " + to_string(hottest)};
            emitted.push_back(ev);
            event_history_.push_back(ev);
        }
        if (st.consecutive_hot_ticks >= cfg_.backoff_windows && !st.backoff_active) {
            st.backoff_active = true;
            ContentionEvent ev{
                node_id, st.mode, true, hottest, max_t,
                "Graduated backoff triggered: throttle co-located job and defer new placements"};
            emitted.push_back(ev);
            event_history_.push_back(ev);
        }
    } else if (max_t < cfg_.cool_threshold) {
        st.consecutive_hot_ticks = 0;
        if (st.backoff_active) {
            st.backoff_active = false;
            ContentionEvent ev{
                node_id, st.mode, false, hottest, max_t,
                "Node cooled below threshold; backoff cleared"};
            emitted.push_back(ev);
            event_history_.push_back(ev);
        }
        if (st.mode != DispatchMode::OPTIMISTIC) {
            st.mode = DispatchMode::OPTIMISTIC;
            ++st.mode_switches;
            ContentionEvent ev{
                node_id, DispatchMode::OPTIMISTIC, false, hottest, max_t,
                "Node cooled: switched PESSIMISTIC -> OPTIMISTIC"};
            emitted.push_back(ev);
            event_history_.push_back(ev);
        }
    }

    return emitted;
}

DispatchMode EffinciomerEngine::decide_dispatch_mode(int node_id,
                                              const ResourceVec& combined_load) const {
    switch (policy_) {
        case AegisMetaPolicy::EXCLUSIVE:
            return DispatchMode::PESSIMISTIC;
        case AegisMetaPolicy::NAIVE_CONCURRENT:
            return DispatchMode::OPTIMISTIC;
        case AegisMetaPolicy::OMECS_STATIC:
            return (combined_load.max_component() >= cfg_.saturation_knee)
                       ? DispatchMode::PESSIMISTIC
                       : DispatchMode::OPTIMISTIC;
        case AegisMetaPolicy::EFFINCIOMER: {
            auto it = node_states_.find(node_id);
            if (it != node_states_.end() && it->second.mode == DispatchMode::PESSIMISTIC) {
                return DispatchMode::PESSIMISTIC;
            }
            return (combined_load.max_component() >= cfg_.saturation_knee)
                       ? DispatchMode::PESSIMISTIC
                       : DispatchMode::OPTIMISTIC;
        }
    }
    return DispatchMode::OPTIMISTIC;
}

bool EffinciomerEngine::is_node_backed_off(int node_id) const {
    auto it = node_states_.find(node_id);
    return it != node_states_.end() && it->second.backoff_active;
}

NodeContentionState EffinciomerEngine::get_node_state(int node_id) const {
    auto it = node_states_.find(node_id);
    if (it != node_states_.end()) return it->second;
    return NodeContentionState{};
}

const std::vector<ContentionEvent>& EffinciomerEngine::get_event_history() const {
    return event_history_;
}

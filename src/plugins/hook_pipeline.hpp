#pragma once

#include "overgrid_plugin_sdk.h"
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace overgrid {

/// Zero-overhead fast-path priority hook pipeline with SEH Circuit Breaker (5 faults -> auto-disable).
class HookPipeline {
public:
    static constexpr int MaxFaultsBeforeBreak = 5;

    void set_fault_handler(std::function<void(const std::string& plugin_id, const std::string& reason)> on_fault) {
        on_fault_ = std::move(on_fault);
    }

    void register_hook(const std::string& plugin_id, OvergridHookKind kind, int priority,
                       int plugin_order, OvergridHookFn fn, void* user_data);

    void remove_plugin(const std::string& plugin_id);
    void update_plugin_orders(const std::map<std::string, int>& order_map);
    void clear();

    bool has_subscribers(OvergridHookKind kind) const {
        size_t idx = static_cast<size_t>(kind);
        return idx < hooks_.size() && !hooks_[idx].empty();
    }

    void invoke(OvergridHookKind kind, void* ctx_struct);

private:
    struct Entry {
        std::string plugin_id;
        int priority = 100;
        int plugin_order = 0;
        OvergridHookFn fn = nullptr;
        void* user_data = nullptr;
        int fault_count = 0;
    };

    static bool invoke_seh_safe(OvergridHookFn fn, void* ctx, void* user_data);
    void sort_bucket(size_t idx);

    std::vector<std::vector<Entry>> hooks_{ 7 };
    std::function<void(const std::string&, const std::string&)> on_fault_;
};

} // namespace overgrid

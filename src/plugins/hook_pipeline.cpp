#include "plugins/hook_pipeline.hpp"
#include "core/crash_guard.hpp"
#include <windows.h>
#include <algorithm>

namespace overgrid {

bool HookPipeline::invoke_seh_safe(OvergridHookFn fn, void* ctx, void* user_data) {
    if (!fn) return true;
    __try {
        fn(ctx, user_data);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void HookPipeline::register_hook(const std::string& plugin_id, OvergridHookKind kind, int priority,
                                 int plugin_order, OvergridHookFn fn, void* user_data) {
    size_t idx = static_cast<size_t>(kind);
    if (idx >= hooks_.size() || !fn) return;
    hooks_[idx].push_back({ plugin_id, priority, plugin_order, fn, user_data, 0 });
    sort_bucket(idx);
}

void HookPipeline::remove_plugin(const std::string& plugin_id) {
    for (auto& bucket : hooks_) {
        std::erase_if(bucket, [&](const Entry& e) { return e.plugin_id == plugin_id; });
    }
}

void HookPipeline::update_plugin_orders(const std::map<std::string, int>& order_map) {
    for (size_t i = 0; i < hooks_.size(); ++i) {
        for (auto& e : hooks_[i]) {
            if (auto it = order_map.find(e.plugin_id); it != order_map.end())
                e.plugin_order = it->second;
        }
        sort_bucket(i);
    }
}

void HookPipeline::clear() {
    for (auto& bucket : hooks_) bucket.clear();
}

void HookPipeline::sort_bucket(size_t idx) {
    std::stable_sort(hooks_[idx].begin(), hooks_[idx].end(), [](const Entry& a, const Entry& b) {
        if (a.priority != b.priority) return a.priority < b.priority;
        return a.plugin_order < b.plugin_order;
    });
}

void HookPipeline::invoke(OvergridHookKind kind, void* ctx_struct) {
    size_t idx = static_cast<size_t>(kind);
    if (idx >= hooks_.size() || hooks_[idx].empty()) return;

    // Copy snapshot so a faulted plugin can safely be removed during iteration
    auto snapshot = hooks_[idx];
    std::vector<std::string> tripped;

    for (const auto& entry : snapshot) {
        bool ok = true;
        {
            crash_guard::PluginCallScope scope(entry.plugin_id.c_str());
            ok = invoke_seh_safe(entry.fn, ctx_struct, entry.user_data);
        }
        if (!ok) {
            for (auto& live : hooks_[idx]) {
                if (live.plugin_id == entry.plugin_id && live.fn == entry.fn) {
                    live.fault_count++;
                    if (live.fault_count >= MaxFaultsBeforeBreak) {
                        tripped.push_back(live.plugin_id);
                    }
                    break;
                }
            }
        }
    }

    for (const auto& pid : tripped) {
        remove_plugin(pid);
        if (on_fault_) {
            on_fault_(pid, "Circuit Breaker: плагин отключён после 5 сбоев в хуке");
        }
    }
}

} // namespace overgrid

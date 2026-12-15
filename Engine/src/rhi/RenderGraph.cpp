#include "RenderGraph.h"

#include <algorithm>
#include <chrono>
#include <queue>
#include <unordered_set>

namespace MyCoreEngine {

    RGResourceHandle RGPassBuilder::Read(RGResourceHandle res, ResourceState state) {
        if (passIndex_ < graph_.passes_.size() && res.IsValid() && res.index < graph_.resources_.size()) {
            graph_.passes_[passIndex_].accesses.push_back({ res, state, false });
        }
        return res;
    }

    RGResourceHandle RGPassBuilder::Write(RGResourceHandle res, ResourceState state) {
        if (passIndex_ < graph_.passes_.size() && res.IsValid() && res.index < graph_.resources_.size()) {
            graph_.passes_[passIndex_].accesses.push_back({ res, state, true });
        }
        return res;
    }

    void RGPassBuilder::SetSideEffect(bool hasSideEffect) {
        if (passIndex_ < graph_.passes_.size()) {
            graph_.passes_[passIndex_].hasSideEffect = hasSideEffect;
        }
    }

    void RenderGraph::Reset() {
        resources_.clear();
        passes_.clear();
        compiledOrder_.clear();
        compiledOrderNames_.clear();
        barriersPerExecPass_.clear();
        lifetimes_.clear();
        lastTimings_.clear();
        compiled_ = false;
    }

    RGResourceHandle RenderGraph::CreateTexture(const std::string& name, const RHITextureDesc& desc) {
        ResourceNode node;
        node.name = name;
        node.desc = desc;
        node.imported = false;
        node.initialState = ResourceState::Undefined;
        const uint32_t idx = static_cast<uint32_t>(resources_.size());
        resources_.push_back(std::move(node));
        compiled_ = false;
        return RGResourceHandle{ idx };
    }

    RGResourceHandle RenderGraph::ImportTexture(const std::string& name,
                                                RHITextureHandle externalHandle,
                                                ResourceState initialState) {
        ResourceNode node;
        node.name = name;
        node.imported = true;
        node.externalHandle = externalHandle;
        node.initialState = initialState;
        const uint32_t idx = static_cast<uint32_t>(resources_.size());
        resources_.push_back(std::move(node));
        compiled_ = false;
        return RGResourceHandle{ idx };
    }

    void RenderGraph::AddPass(const std::string& name, SetupFn setup, ExecuteFn execute) {
        const uint32_t idx = static_cast<uint32_t>(passes_.size());
        PassNode p;
        p.name = name;
        p.execute = std::move(execute);
        passes_.push_back(std::move(p));
        if (setup) {
            RGPassBuilder builder(*this, idx);
            setup(builder);
        }
        compiled_ = false;
    }

    void RenderGraph::MarkOutput(RGResourceHandle res) {
        if (res.IsValid() && res.index < resources_.size()) {
            resources_[res.index].isOutput = true;
            compiled_ = false;
        }
    }

    bool RenderGraph::Compile(std::string* errorOut) {
        compiledOrder_.clear();
        compiledOrderNames_.clear();
        barriersPerExecPass_.clear();
        lifetimes_.clear();
        compiled_ = false;

        const std::size_t nPasses = passes_.size();
        const std::size_t nRes = resources_.size();

        // Build producer -> consumer edges: if pass A writes resource R and
        // pass B reads resource R (A != B), then A must precede B.
        std::vector<std::vector<uint32_t>> writersPerRes(nRes);
        for (uint32_t p = 0; p < nPasses; ++p) {
            passes_[p].alive = false;
            for (const auto& a : passes_[p].accesses) {
                if (a.isWrite && a.resource.index < nRes) {
                    writersPerRes[a.resource.index].push_back(p);
                }
            }
        }

        std::vector<std::vector<uint32_t>> adj(nPasses);
        std::vector<std::vector<uint32_t>> revAdj(nPasses);
        std::vector<int> inDegree(nPasses, 0);

        auto addEdge = [&](uint32_t from, uint32_t to) {
            if (from == to) return;
            auto& list = adj[from];
            if (std::find(list.begin(), list.end(), to) != list.end()) return;
            list.push_back(to);
            revAdj[to].push_back(from);
            inDegree[to]++;
        };

        for (uint32_t p = 0; p < nPasses; ++p) {
            for (const auto& a : passes_[p].accesses) {
                if (!a.isWrite && a.resource.index < nRes) {
                    for (uint32_t writer : writersPerRes[a.resource.index]) {
                        addEdge(writer, p);
                    }
                }
            }
        }
        // Preserve declaration order between multiple writers of the same resource.
        for (std::size_t r = 0; r < nRes; ++r) {
            const auto& ws = writersPerRes[r];
            for (std::size_t i = 1; i < ws.size(); ++i) {
                addEdge(ws[i - 1], ws[i]);
            }
        }

        // Kahn's topological sort (min-heap on declaration index for deterministic tie-breaking).
        std::priority_queue<uint32_t, std::vector<uint32_t>, std::greater<uint32_t>> ready;
        for (uint32_t p = 0; p < nPasses; ++p) {
            if (inDegree[p] == 0) ready.push(p);
        }

        std::vector<uint32_t> topo;
        topo.reserve(nPasses);
        while (!ready.empty()) {
            const uint32_t u = ready.top();
            ready.pop();
            topo.push_back(u);
            for (uint32_t v : adj[u]) {
                if (--inDegree[v] == 0) ready.push(v);
            }
        }

        if (topo.size() != nPasses) {
            if (errorOut) *errorOut = "RenderGraph contains a cyclic pass dependency";
            return false;
        }

        // Dead-pass culling: walk backwards from side-effect passes and passes
        // writing any marked output resource.
        std::vector<uint32_t> stack;
        for (uint32_t p = 0; p < nPasses; ++p) {
            bool rootAlive = passes_[p].hasSideEffect;
            if (!rootAlive) {
                for (const auto& a : passes_[p].accesses) {
                    if (a.isWrite && a.resource.index < nRes && resources_[a.resource.index].isOutput) {
                        rootAlive = true;
                        break;
                    }
                }
            }
            if (rootAlive) {
                passes_[p].alive = true;
                stack.push_back(p);
            }
        }

        while (!stack.empty()) {
            const uint32_t cur = stack.back();
            stack.pop_back();
            for (uint32_t dep : revAdj[cur]) {
                if (!passes_[dep].alive) {
                    passes_[dep].alive = true;
                    stack.push_back(dep);
                }
            }
        }

        for (uint32_t p : topo) {
            if (passes_[p].alive) {
                compiledOrder_.push_back(p);
                compiledOrderNames_.push_back(passes_[p].name);
            }
        }

        // Barrier derivation + transient lifetime analysis
        std::vector<ResourceState> currentState(nRes);
        lifetimes_.resize(nRes);
        for (std::size_t r = 0; r < nRes; ++r) {
            currentState[r] = resources_[r].initialState;
            lifetimes_[r].resource = RGResourceHandle{ static_cast<uint32_t>(r) };
            lifetimes_[r].name = resources_[r].name;
            lifetimes_[r].imported = resources_[r].imported;
            lifetimes_[r].firstPass = -1;
            lifetimes_[r].lastPass = -1;
        }

        barriersPerExecPass_.resize(compiledOrder_.size());
        for (std::size_t execIdx = 0; execIdx < compiledOrder_.size(); ++execIdx) {
            const PassNode& pass = passes_[compiledOrder_[execIdx]];
            auto& barriers = barriersPerExecPass_[execIdx];
            for (const auto& a : pass.accesses) {
                const uint32_t r = a.resource.index;
                if (r >= nRes) continue;
                if (lifetimes_[r].firstPass < 0) lifetimes_[r].firstPass = static_cast<int>(execIdx);
                lifetimes_[r].lastPass = static_cast<int>(execIdx);

                if (currentState[r] != a.state) {
                    barriers.push_back(RGBarrier{
                        a.resource,
                        resources_[r].name,
                        currentState[r],
                        a.state
                    });
                    currentState[r] = a.state;
                }
            }
        }

        compiled_ = true;
        return true;
    }

    void RenderGraph::Execute(IRHIBackend& rhi) {
        if (!compiled_) return;
        lastTimings_.clear();
        lastTimings_.reserve(passes_.size());

        for (std::size_t execIdx = 0; execIdx < compiledOrder_.size(); ++execIdx) {
            const uint32_t passIdx = compiledOrder_[execIdx];
            const PassNode& pass = passes_[passIdx];
            const auto t0 = std::chrono::steady_clock::now();
            if (pass.execute) {
                pass.execute(rhi);
            }
            const auto t1 = std::chrono::steady_clock::now();
            const float ms = std::chrono::duration<float, std::milli>(t1 - t0).count();

            RGPassTiming timing;
            timing.passName = pass.name;
            timing.cpuMs = ms;
            timing.culled = false;
            timing.barriers = barriersPerExecPass_[execIdx];
            lastTimings_.push_back(std::move(timing));
        }

        // Also record culled passes so the Profiler panel can show what was pruned.
        for (const auto& pass : passes_) {
            if (!pass.alive) {
                RGPassTiming timing;
                timing.passName = pass.name;
                timing.cpuMs = 0.0f;
                timing.culled = true;
                lastTimings_.push_back(std::move(timing));
            }
        }
    }

    const std::vector<RGBarrier>& RenderGraph::BarriersBeforePass(std::size_t execIndex) const {
        static const std::vector<RGBarrier> kEmpty;
        return (execIndex < barriersPerExecPass_.size()) ? barriersPerExecPass_[execIndex] : kEmpty;
    }

    std::size_t RenderGraph::TotalBarriers() const {
        std::size_t total = 0;
        for (const auto& b : barriersPerExecPass_) total += b.size();
        return total;
    }

} // namespace MyCoreEngine

#pragma once
// Declarative Render Graph for multi-pass raster + ray-tracing pipelines.
//
// Passes declare their virtual resource Reads and Writes with target
// ResourceStates. Compile() computes:
//   1. Topological execution order (refusing cyclic graphs cleanly),
//   2. Dead-pass culling (dropping passes that do not contribute to any
//      exported/side-effect pass),
//   3. Exact per-pass state-transition barriers (consumed by Vulkan/DX12/NVRHI),
//   4. Transient resource lifetime ranges [firstPass, lastPass] for memory aliasing.
//
// Execute() runs compiled passes in order and records per-pass CPU timings for
// the Editor Profiler & Render Graph Inspector panel.

#include "../core/Core.h"
#include "IRHIBackend.h"
#include "RHITypes.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace MyCoreEngine {

    struct RGResourceHandle {
        uint32_t index = 0xFFFFFFFFu;
        constexpr bool IsValid() const { return index != 0xFFFFFFFFu; }
        constexpr bool operator==(const RGResourceHandle& o) const { return index == o.index; }
        constexpr bool operator!=(const RGResourceHandle& o) const { return index != o.index; }
    };

    struct ENGINE_API RGBarrier {
        RGResourceHandle resource;
        std::string      resourceName;
        ResourceState    before = ResourceState::Undefined;
        ResourceState    after  = ResourceState::Undefined;
    };

    struct ENGINE_API RGPassTiming {
        std::string            passName;
        float                  cpuMs = 0.0f;
        bool                   culled = false;
        std::vector<RGBarrier> barriers;
    };

    struct ENGINE_API RGResourceLifetime {
        RGResourceHandle resource;
        std::string      name;
        bool             imported = false;
        int              firstPass = -1; // index into compiled execution order
        int              lastPass  = -1;
    };

    class RenderGraph;

    class ENGINE_API RGPassBuilder {
    public:
        RGPassBuilder(RenderGraph& graph, uint32_t passIndex)
            : graph_(graph), passIndex_(passIndex) {}

        RGResourceHandle Read(RGResourceHandle res, ResourceState state = ResourceState::ShaderRead);
        RGResourceHandle Write(RGResourceHandle res, ResourceState state = ResourceState::RenderTarget);
        void             SetSideEffect(bool hasSideEffect = true);

    private:
        RenderGraph& graph_;
        uint32_t     passIndex_;
    };

    class ENGINE_API RenderGraph {
    public:
        using SetupFn   = std::function<void(RGPassBuilder&)>;
        using ExecuteFn = std::function<void(IRHIBackend&)>;

        void Reset();

        RGResourceHandle CreateTexture(const std::string& name, const RHITextureDesc& desc);
        RGResourceHandle ImportTexture(const std::string& name,
                                       RHITextureHandle externalHandle,
                                       ResourceState initialState = ResourceState::Undefined);

        void AddPass(const std::string& name, SetupFn setup, ExecuteFn execute);

        // Marks a resource as an observable output (e.g. Backbuffer / Swapchain)
        // so any pass contributing to it is retained during dead-pass culling.
        void MarkOutput(RGResourceHandle res);

        // Builds execution order, culls dead passes, derives barriers and
        // transient lifetimes. Returns false on a cycle or invalid reference.
        bool Compile(std::string* errorOut = nullptr);

        void Execute(IRHIBackend& rhi);

        const std::vector<std::string>&        CompiledPassOrder() const { return compiledOrderNames_; }
        const std::vector<RGPassTiming>&       LastTimings() const { return lastTimings_; }
        const std::vector<RGResourceLifetime>& ResourceLifetimes() const { return lifetimes_; }
        const std::vector<RGBarrier>&          BarriersBeforePass(std::size_t execIndex) const;
        std::size_t                            TotalBarriers() const;

    private:
        friend class RGPassBuilder;

        struct ResourceNode {
            std::string      name;
            RHITextureDesc   desc{};
            bool             imported = false;
            RHITextureHandle externalHandle{};
            ResourceState    initialState = ResourceState::Undefined;
            bool             isOutput = false;
        };

        struct Access {
            RGResourceHandle resource;
            ResourceState    state = ResourceState::ShaderRead;
            bool             isWrite = false;
        };

        struct PassNode {
            std::string         name;
            ExecuteFn           execute;
            std::vector<Access> accesses;
            bool                hasSideEffect = false;
            bool                alive = false;
        };

        std::vector<ResourceNode>       resources_;
        std::vector<PassNode>           passes_;
        std::vector<uint32_t>           compiledOrder_;
        std::vector<std::string>        compiledOrderNames_;
        std::vector<std::vector<RGBarrier>> barriersPerExecPass_;
        std::vector<RGResourceLifetime> lifetimes_;
        std::vector<RGPassTiming>       lastTimings_;
        bool                            compiled_ = false;
    };

} // namespace MyCoreEngine

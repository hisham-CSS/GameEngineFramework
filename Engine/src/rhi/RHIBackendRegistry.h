#pragma once
// Pluggable RHI backend registry (mirrors PhysicsBackendRegistry / AudioBackendRegistry).

#include "../core/Core.h"
#include "IRHIBackend.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace MyCoreEngine {

    using RHIBackendFactory = std::function<std::unique_ptr<IRHIBackend>()>;

    ENGINE_API void RegisterRHIBackend(const std::string& name, RHIBackendFactory factory);
    ENGINE_API std::unique_ptr<IRHIBackend> CreateRHIBackend(const std::string& name);
    ENGINE_API std::vector<std::string> RegisteredRHIBackends();
    ENGINE_API std::string DefaultRHIBackendName();
    ENGINE_API void RegisterBuiltinRHIBackends();

} // namespace MyCoreEngine

#include "WasmScriptBackend.h"

#include <wasm.h>
#include <wasmtime.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace MyCoreEngine {

    namespace {

        std::string takeError(wasmtime_error_t* err) {
            if (!err) return {};
            wasm_byte_vec_t msg;
            wasmtime_error_message(err, &msg);
            std::string s(msg.data, msg.size);
            wasm_byte_vec_delete(&msg);
            wasmtime_error_delete(err);
            return s;
        }

        std::string takeTrap(wasm_trap_t* trap) {
            if (!trap) return {};
            wasm_byte_vec_t msg;
            wasm_trap_message(trap, &msg);
            std::string s(msg.data, msg.size);
            wasm_byte_vec_delete(&msg);
            wasm_trap_delete(trap);
            return s;
        }

        bool readGuestString(wasmtime_caller_t* caller, int32_t ptr, int32_t len, std::string& out) {
            if (ptr < 0 || len < 0) return false;
            wasmtime_extern_t item;
            if (!wasmtime_caller_export_get(caller, "memory", 6, &item) ||
                item.kind != WASMTIME_EXTERN_MEMORY) {
                return false;
            }
            wasmtime_context_t* ctx = wasmtime_caller_context(caller);
            const uint8_t* data = wasmtime_memory_data(ctx, &item.of.memory);
            const size_t size = wasmtime_memory_data_size(ctx, &item.of.memory);
            const size_t uptr = static_cast<size_t>(ptr);
            const size_t ulen = static_cast<size_t>(len);
            if (uptr > size || ulen > size - uptr) return false;
            out.assign(reinterpret_cast<const char*>(data + uptr), ulen);
            return true;
        }

        // ---- Host import callbacks bound into Wasmtime linker ("env" module) ----

        wasm_trap_t* hostLogStr(void* env, wasmtime_caller_t* caller,
                                const wasmtime_val_t* args, size_t nargs,
                                wasmtime_val_t* /*results*/, size_t /*nresults*/) {
            auto* host = static_cast<IScriptHost*>(env);
            if (!host || nargs < 3) return nullptr;
            std::string msg;
            if (readGuestString(caller, args[1].of.i32, args[2].of.i32, msg)) {
                host->log(static_cast<ScriptEntity>(args[0].of.i64), "info", msg.c_str());
            }
            return nullptr;
        }

        wasm_trap_t* hostSetPos(void* env, wasmtime_caller_t* /*caller*/,
                                const wasmtime_val_t* args, size_t nargs,
                                wasmtime_val_t* results, size_t nresults) {
            auto* host = static_cast<IScriptHost*>(env);
            int32_t ok = 0;
            if (host && nargs >= 4) {
                ok = host->setPosition(static_cast<ScriptEntity>(args[0].of.i64),
                                       glm::vec3(args[1].of.f32, args[2].of.f32, args[3].of.f32)) ? 1 : 0;
            }
            if (nresults >= 1) { results[0].kind = WASMTIME_I32; results[0].of.i32 = ok; }
            return nullptr;
        }

        wasm_trap_t* hostGetPosX(void* env, wasmtime_caller_t* /*caller*/,
                                 const wasmtime_val_t* args, size_t nargs,
                                 wasmtime_val_t* results, size_t nresults) {
            auto* host = static_cast<IScriptHost*>(env);
            glm::vec3 p(0.f);
            if (host && nargs >= 1) host->getPosition(static_cast<ScriptEntity>(args[0].of.i64), p);
            if (nresults >= 1) { results[0].kind = WASMTIME_F32; results[0].of.f32 = p.x; }
            return nullptr;
        }

        wasm_trap_t* hostSetRot(void* env, wasmtime_caller_t* /*caller*/,
                                const wasmtime_val_t* args, size_t nargs,
                                wasmtime_val_t* results, size_t nresults) {
            auto* host = static_cast<IScriptHost*>(env);
            int32_t ok = 0;
            if (host && nargs >= 4) {
                ok = host->setEulerDegrees(static_cast<ScriptEntity>(args[0].of.i64),
                                           glm::vec3(args[1].of.f32, args[2].of.f32, args[3].of.f32)) ? 1 : 0;
            }
            if (nresults >= 1) { results[0].kind = WASMTIME_I32; results[0].of.i32 = ok; }
            return nullptr;
        }

        wasm_trap_t* hostGetRotY(void* env, wasmtime_caller_t* /*caller*/,
                                 const wasmtime_val_t* args, size_t nargs,
                                 wasmtime_val_t* results, size_t nresults) {
            auto* host = static_cast<IScriptHost*>(env);
            glm::vec3 r(0.f);
            if (host && nargs >= 1) host->getEulerDegrees(static_cast<ScriptEntity>(args[0].of.i64), r);
            if (nresults >= 1) { results[0].kind = WASMTIME_F32; results[0].of.f32 = r.y; }
            return nullptr;
        }

        wasm_trap_t* hostAddComponent(void* env, wasmtime_caller_t* caller,
                                      const wasmtime_val_t* args, size_t nargs,
                                      wasmtime_val_t* results, size_t nresults) {
            auto* host = static_cast<IScriptHost*>(env);
            int32_t ok = 0;
            std::string comp;
            if (host && nargs >= 3 && readGuestString(caller, args[1].of.i32, args[2].of.i32, comp)) {
                ok = host->addComponent(static_cast<ScriptEntity>(args[0].of.i64), comp.c_str()) ? 1 : 0;
            }
            if (nresults >= 1) { results[0].kind = WASMTIME_I32; results[0].of.i32 = ok; }
            return nullptr;
        }

        wasm_trap_t* hostSetFloatProp(void* env, wasmtime_caller_t* caller,
                                      const wasmtime_val_t* args, size_t nargs,
                                      wasmtime_val_t* results, size_t nresults) {
            auto* host = static_cast<IScriptHost*>(env);
            int32_t ok = 0;
            std::string comp, field;
            if (host && nargs >= 6 &&
                readGuestString(caller, args[1].of.i32, args[2].of.i32, comp) &&
                readGuestString(caller, args[3].of.i32, args[4].of.i32, field)) {
                ok = host->setFloatProperty(static_cast<ScriptEntity>(args[0].of.i64),
                                            comp.c_str(), field.c_str(), args[5].of.f32) ? 1 : 0;
            }
            if (nresults >= 1) { results[0].kind = WASMTIME_I32; results[0].of.i32 = ok; }
            return nullptr;
        }

        wasm_trap_t* hostTimeSeconds(void* env, wasmtime_caller_t* /*caller*/,
                                     const wasmtime_val_t* /*args*/, size_t /*nargs*/,
                                     wasmtime_val_t* results, size_t nresults) {
            auto* host = static_cast<IScriptHost*>(env);
            const float t = host ? host->timeSeconds() : 0.f;
            if (nresults >= 1) { results[0].kind = WASMTIME_F32; results[0].of.f32 = t; }
            return nullptr;
        }

        wasm_functype_t* makeFuncType(const std::vector<wasm_valkind_t>& params,
                                      const std::vector<wasm_valkind_t>& results) {
            wasm_valtype_vec_t p, r;
            wasm_valtype_vec_new_uninitialized(&p, params.size());
            for (size_t i = 0; i < params.size(); ++i) p.data[i] = wasm_valtype_new(params[i]);
            wasm_valtype_vec_new_uninitialized(&r, results.size());
            for (size_t i = 0; i < results.size(); ++i) r.data[i] = wasm_valtype_new(results[i]);
            return wasm_functype_new(&p, &r);
        }

        struct WasmInstance {
            wasmtime_module_t*   module   = nullptr;
            wasmtime_store_t*    store    = nullptr;
            wasmtime_instance_t  instance{};

            bool hasStart       = false;
            bool hasUpdate      = false;
            bool hasFixedUpdate = false;
            bool hasDestroy     = false;
            wasmtime_func_t fnStart{};
            wasmtime_func_t fnUpdate{};
            wasmtime_func_t fnFixedUpdate{};
            wasmtime_func_t fnDestroy{};

            void release() {
                if (store)  { wasmtime_store_delete(store);   store = nullptr; }
                if (module) { wasmtime_module_delete(module); module = nullptr; }
            }
        };

    } // namespace

    struct WasmScriptBackend::Impl {
        IScriptHost* host = nullptr;
        ScriptSettings settings{};
        wasm_engine_t* engine = nullptr;
        wasmtime_linker_t* linker = nullptr;
        uint64_t nextId = 1;
        std::unordered_map<uint64_t, WasmInstance> instances;

        bool defineHostFn(const char* name,
                          const std::vector<wasm_valkind_t>& params,
                          const std::vector<wasm_valkind_t>& results,
                          wasmtime_func_callback_t cb) {
            wasm_functype_t* ft = makeFuncType(params, results);
            wasmtime_error_t* err = wasmtime_linker_define_func(
                linker, "env", 3, name, std::strlen(name), ft, cb, host, nullptr);
            wasm_functype_delete(ft);
            if (err) {
                takeError(err);
                return false;
            }
            return true;
        }

        uint64_t fuelBudget() const {
            if (settings.instructionLimit == 0) return UINT64_MAX / 4;
            return static_cast<uint64_t>(settings.instructionLimit);
        }
    };

    WasmScriptBackend::WasmScriptBackend() : impl_(std::make_unique<Impl>()) {}
    WasmScriptBackend::~WasmScriptBackend() { shutdown(); }

    bool WasmScriptBackend::initialize(const ScriptSettings& settings, IScriptHost* host) {
        if (!host) return false;
        shutdown();
        impl_->host = host;
        impl_->settings = settings;

        wasm_config_t* cfg = wasm_config_new();
        wasmtime_config_consume_fuel_set(cfg, true);
        impl_->engine = wasm_engine_new_with_config(cfg);
        if (!impl_->engine) return false;

        impl_->linker = wasmtime_linker_new(impl_->engine);
        if (!impl_->linker) {
            shutdown();
            return false;
        }

        const bool ok =
            impl_->defineHostFn("cse_log_str",
                { WASM_I64, WASM_I32, WASM_I32 }, {}, hostLogStr) &&
            impl_->defineHostFn("cse_set_pos",
                { WASM_I64, WASM_F32, WASM_F32, WASM_F32 }, { WASM_I32 }, hostSetPos) &&
            impl_->defineHostFn("cse_get_pos_x",
                { WASM_I64 }, { WASM_F32 }, hostGetPosX) &&
            impl_->defineHostFn("cse_set_rot",
                { WASM_I64, WASM_F32, WASM_F32, WASM_F32 }, { WASM_I32 }, hostSetRot) &&
            impl_->defineHostFn("cse_get_rot_y",
                { WASM_I64 }, { WASM_F32 }, hostGetRotY) &&
            impl_->defineHostFn("cse_add_component",
                { WASM_I64, WASM_I32, WASM_I32 }, { WASM_I32 }, hostAddComponent) &&
            impl_->defineHostFn("cse_set_float_prop",
                { WASM_I64, WASM_I32, WASM_I32, WASM_I32, WASM_I32, WASM_F32 }, { WASM_I32 }, hostSetFloatProp) &&
            impl_->defineHostFn("cse_time_seconds",
                {}, { WASM_F32 }, hostTimeSeconds);

        if (!ok) {
            shutdown();
            return false;
        }
        return true;
    }

    void WasmScriptBackend::shutdown() {
        destroyAllScripts();
        if (impl_->linker) { wasmtime_linker_delete(impl_->linker); impl_->linker = nullptr; }
        if (impl_->engine) { wasm_engine_delete(impl_->engine); impl_->engine = nullptr; }
        impl_->host = nullptr;
    }

    ScriptId WasmScriptBackend::loadScript(const std::string& debugName,
                                           const std::string& source,
                                           ScriptError& err) {
        err = {};
        if (!impl_->engine || !impl_->linker) {
            err.message = "WasmScriptBackend not initialized";
            return ScriptId::Invalid;
        }
        if (source.empty()) {
            err.message = debugName + ": empty WASM/WAT source";
            return ScriptId::Invalid;
        }

        const bool isBinaryWasm =
            source.size() >= 4 &&
            static_cast<uint8_t>(source[0]) == 0x00 &&
            source[1] == 'a' && source[2] == 's' && source[3] == 'm';

        wasm_byte_vec_t wasmOwned{};
        const uint8_t* wasmBytes = nullptr;
        size_t wasmLen = 0;

        if (isBinaryWasm) {
            wasmBytes = reinterpret_cast<const uint8_t*>(source.data());
            wasmLen = source.size();
        } else {
            wasmtime_error_t* watErr = wasmtime_wat2wasm(source.data(), source.size(), &wasmOwned);
            if (watErr) {
                err.message = debugName + ": WAT compile failed: " + takeError(watErr);
                return ScriptId::Invalid;
            }
            wasmBytes = reinterpret_cast<const uint8_t*>(wasmOwned.data);
            wasmLen = wasmOwned.size;
        }

        WasmInstance wi{};
        wasmtime_error_t* modErr = wasmtime_module_new(impl_->engine, wasmBytes, wasmLen, &wi.module);
        if (!isBinaryWasm) wasm_byte_vec_delete(&wasmOwned);
        if (modErr) {
            err.message = debugName + ": WASM module compile failed: " + takeError(modErr);
            wi.release();
            return ScriptId::Invalid;
        }

        wi.store = wasmtime_store_new(impl_->engine, impl_->host, nullptr);
        wasmtime_context_t* ctx = wasmtime_store_context(wi.store);
        if (wasmtime_error_t* fErr = wasmtime_context_set_fuel(ctx, impl_->fuelBudget())) {
            err.message = debugName + ": set_fuel failed: " + takeError(fErr);
            wi.release();
            return ScriptId::Invalid;
        }

        wasm_trap_t* trap = nullptr;
        wasmtime_error_t* instErr = wasmtime_linker_instantiate(
            impl_->linker, ctx, wi.module, &wi.instance, &trap);
        if (instErr || trap) {
            err.message = debugName + ": WASM instantiate failed: " +
                          (instErr ? takeError(instErr) : takeTrap(trap));
            wi.release();
            return ScriptId::Invalid;
        }

        auto findExport = [&](const char* name, wasmtime_func_t& outFn) -> bool {
            wasmtime_extern_t item;
            if (wasmtime_instance_export_get(ctx, &wi.instance, name, std::strlen(name), &item) &&
                item.kind == WASMTIME_EXTERN_FUNC) {
                outFn = item.of.func;
                return true;
            }
            return false;
        };

        wi.hasStart       = findExport("on_start",       wi.fnStart);
        wi.hasUpdate      = findExport("on_update",      wi.fnUpdate);
        wi.hasFixedUpdate = findExport("on_fixed_update", wi.fnFixedUpdate);
        wi.hasDestroy     = findExport("on_destroy",     wi.fnDestroy);

        const uint64_t key = impl_->nextId++;
        impl_->instances.emplace(key, wi);
        return static_cast<ScriptId>(key);
    }

    void WasmScriptBackend::destroyScript(ScriptId id) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end()) return;
        it->second.release();
        impl_->instances.erase(it);
    }

    void WasmScriptBackend::destroyAllScripts() {
        for (auto& [k, wi] : impl_->instances) wi.release();
        impl_->instances.clear();
    }

    size_t WasmScriptBackend::scriptCount() const {
        return impl_->instances.size();
    }

    bool WasmScriptBackend::hasCallback(ScriptId id, ScriptCallback cb) const {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end()) return false;
        switch (cb) {
            case ScriptCallback::Start:       return it->second.hasStart;
            case ScriptCallback::Update:      return it->second.hasUpdate;
            case ScriptCallback::FixedUpdate: return it->second.hasFixedUpdate;
            case ScriptCallback::Destroy:     return it->second.hasDestroy;
            case ScriptCallback::Collision:   return false;
        }
        return false;
    }

    namespace {
        bool invokeWasm(WasmInstance& wi,
                        wasmtime_func_t& fn,
                        uint64_t fuelBudget,
                        const wasmtime_val_t* args,
                        size_t nargs,
                        ScriptError& err) {
            err = {};
            wasmtime_context_t* ctx = wasmtime_store_context(wi.store);
            if (wasmtime_error_t* fErr = wasmtime_context_set_fuel(ctx, fuelBudget)) {
                err.message = "WASM set_fuel failed: " + takeError(fErr);
                return false;
            }
            wasm_trap_t* trap = nullptr;
            wasmtime_error_t* callErr = wasmtime_func_call(ctx, &fn, args, nargs, nullptr, 0, &trap);
            if (callErr) {
                err.message = "WASM call error: " + takeError(callErr);
                return false;
            }
            if (trap) {
                err.message = "WASM trap: " + takeTrap(trap);
                return false;
            }
            return true;
        }
    } // namespace

    bool WasmScriptBackend::callStart(ScriptId id, ScriptEntity self, ScriptError& err) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end() || !it->second.hasStart) return true;
        wasmtime_val_t arg{};
        arg.kind = WASMTIME_I64;
        arg.of.i64 = static_cast<int64_t>(self);
        return invokeWasm(it->second, it->second.fnStart, impl_->fuelBudget(), &arg, 1, err);
    }

    bool WasmScriptBackend::callUpdate(ScriptId id, ScriptEntity self, float dt, ScriptError& err) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end() || !it->second.hasUpdate) return true;
        wasmtime_val_t args[2]{};
        args[0].kind = WASMTIME_I64; args[0].of.i64 = static_cast<int64_t>(self);
        args[1].kind = WASMTIME_F32; args[1].of.f32 = dt;
        return invokeWasm(it->second, it->second.fnUpdate, impl_->fuelBudget(), args, 2, err);
    }

    bool WasmScriptBackend::callFixedUpdate(ScriptId id, ScriptEntity self, float fixedDt, ScriptError& err) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end() || !it->second.hasFixedUpdate) return true;
        wasmtime_val_t args[2]{};
        args[0].kind = WASMTIME_I64; args[0].of.i64 = static_cast<int64_t>(self);
        args[1].kind = WASMTIME_F32; args[1].of.f32 = fixedDt;
        return invokeWasm(it->second, it->second.fnFixedUpdate, impl_->fuelBudget(), args, 2, err);
    }

    bool WasmScriptBackend::callDestroy(ScriptId id, ScriptEntity self, ScriptError& err) {
        auto it = impl_->instances.find(static_cast<uint64_t>(id));
        if (it == impl_->instances.end() || !it->second.hasDestroy) return true;
        wasmtime_val_t arg{};
        arg.kind = WASMTIME_I64;
        arg.of.i64 = static_cast<int64_t>(self);
        return invokeWasm(it->second, it->second.fnDestroy, impl_->fuelBudget(), &arg, 1, err);
    }

    bool WasmScriptBackend::callCollision(ScriptId /*id*/, ScriptEntity /*self*/,
                                          const ScriptCollision& /*hit*/, ScriptError& /*err*/) {
        return true;
    }

} // namespace MyCoreEngine

#pragma once
// ECS-facing scripting component. PURE DATA, like PhysicsComponents.h, and
// for the same reason: the editor snapshots components wholesale for undo/redo
// and play-stop, resurrecting entities via reg.clear() + create(hint). A
// ScriptId stored here would survive that restore as a DANGLING handle to an
// instance the backend already destroyed. The entity -> instance map lives
// only in ScriptWorld, which is rebuilt after every bulk restore.

#include <array>
#include <map>
#include <string>

namespace MyCoreEngine {

    // Attaches one script file to an entity. Each entity gets its OWN
    // instance of the file, with isolated globals — two crates running
    // crate.lua do not share state.
    struct ScriptComponent {
        // Path relative to the project's script directory, e.g. "spinner.lua",
        // or a C# script / behaviour name like "NewBehaviour.cs".
        std::string path;

        // Authoring toggle. A disabled script is still loaded (so errors show
        // up in the editor immediately) but no callback runs.
        bool enabled = true;

        // Authored [SerializeField] overrides persisted in Edit mode,
        // Undo/Redo snapshots, Play/Stop transitions, and scene.json.
        // Applied automatically whenever ScriptWorld::Build instantiates the script.
        std::map<std::string, float>                floatProps;
        std::map<std::string, bool>                 boolProps;
        std::map<std::string, int>                  intProps;
        std::map<std::string, std::array<float, 3>> vec3Props;
        std::map<std::string, std::array<float, 4>> colorProps;
        std::map<std::string, std::string>          stringProps;
    };

} // namespace MyCoreEngine

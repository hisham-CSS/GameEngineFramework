# Stages prebuilt C# SDK + XML docs + Roslyn Source Generator assemblies into
# `<DST>/Scripting/` beside Editor / Player / Engine binaries so standalone
# Engine installs compile and provide full Roslyn LSP IntelliSense with zero
# engine source tree.
#
# Quiet no-op if the .NET SDK projects have not been built yet (C++-only builds
# remain unaffected).
#
# Usage:
#   cmake -DSRC=<repo>/Scripting -DDST=<build>/build/bin/<Config>/Scripting \
#         -P cmake/stage_csharp_sdk.cmake

if (NOT DEFINED SRC OR NOT DEFINED DST)
    message(FATAL_ERROR "stage_csharp_sdk.cmake requires -DSRC and -DDST")
endif()

set(_sdk_candidates
    "${SRC}/CatSplat.SDK/bin/Release/net10.0"
    "${SRC}/CatSplat.SDK/bin/x64/Release/net10.0"
    "${SRC}/CatSplat.SDK/bin/Debug/net10.0"
    "${SRC}/CatSplat.SDK/bin/x64/Debug/net10.0"
)
set(_gen_candidates
    "${SRC}/CatSplat.Generators/bin/Release/netstandard2.0"
    "${SRC}/CatSplat.Generators/bin/x64/Release/netstandard2.0"
    "${SRC}/CatSplat.Generators/bin/Debug/netstandard2.0"
    "${SRC}/CatSplat.Generators/bin/x64/Debug/netstandard2.0"
)

set(_sdk_dir "")
foreach(_d IN LISTS _sdk_candidates)
    if (EXISTS "${_d}/CatSplat.SDK.dll")
        set(_sdk_dir "${_d}")
        break()
    endif()
endforeach()

set(_gen_dir "")
foreach(_d IN LISTS _gen_candidates)
    if (EXISTS "${_d}/CatSplat.Generators.dll")
        set(_gen_dir "${_d}")
        break()
    endif()
endforeach()

if (NOT _sdk_dir OR NOT _gen_dir)
    return()
endif()

file(MAKE_DIRECTORY "${DST}")

foreach(_f IN ITEMS
    CatSplat.SDK.dll
    CatSplat.SDK.xml
    CatSplat.SDK.runtimeconfig.json
    CatSplat.SDK.deps.json)
    if (EXISTS "${_sdk_dir}/${_f}")
        execute_process(
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${_sdk_dir}/${_f}" "${DST}/${_f}")
    endif()
endforeach()

execute_process(
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${_gen_dir}/CatSplat.Generators.dll" "${DST}/CatSplat.Generators.dll")

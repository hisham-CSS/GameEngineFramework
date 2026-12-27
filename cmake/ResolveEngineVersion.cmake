# Pure CMake helper for resolving Cat Splat Engine's semantic version.
#
# Rules:
#   1. An explicit non-empty override (e.g. -DCSE_ENGINE_VERSION=2.0.3 from
#      release.yml) wins verbatim (stripping any optional leading 'v').
#   2. Otherwise, parse `git describe --tags --long --match "v*"`:
#      - Exact tag (`v2.0.2-0-gdbb277d`):               "2.0.2"
#      - N commits ahead of stable (`v2.0.2-3-gabc`):   "2.0.3-dev.3"
#        (bumps patch + 1 so SemVer 2.0.0 ranks dev builds AFTER v2.0.2 and
#        BEFORE the upcoming v2.0.3 release, preventing false downgrade banners
#        in Cat Splat Hub).
#      - Exact prerelease (`v2.1.0-rc.1-0-gabc`):       "2.1.0-rc.1"
#      - N commits ahead of prerelease (`v2.1.0-rc.1-2-gabc`): "2.1.0-rc.1.dev.2"
#   3. Fallback when git or tags are unavailable (e.g. source tarball or
#      shallow CI clone without tags): "2.0.0-dev".

function(cse_resolve_engine_version OVERRIDE_VER GIT_DESCRIBE OUT_VAR)
    string(STRIP "${OVERRIDE_VER}" _ov)
    if (NOT _ov STREQUAL "")
        string(REGEX REPLACE "^[vV]" "" _ov "${_ov}")
        set(${OUT_VAR} "${_ov}" PARENT_SCOPE)
        return()
    endif()

    string(STRIP "${GIT_DESCRIBE}" _desc)
    # Match: v<major>.<minor>.<patch>[-<prerelease>]-<commits>-g<sha>
    if (_desc MATCHES "^[vV]([0-9]+)\\.([0-9]+)\\.([0-9]+)(-([^-]+))?-([0-9]+)-g[0-9a-fA-F]+$")
        set(_maj "${CMAKE_MATCH_1}")
        set(_min "${CMAKE_MATCH_2}")
        set(_pat "${CMAKE_MATCH_3}")
        set(_pre "${CMAKE_MATCH_5}")
        set(_cnt "${CMAKE_MATCH_6}")

        if (_cnt EQUAL 0)
            if (NOT _pre STREQUAL "")
                set(${OUT_VAR} "${_maj}.${_min}.${_pat}-${_pre}" PARENT_SCOPE)
            else()
                set(${OUT_VAR} "${_maj}.${_min}.${_pat}" PARENT_SCOPE)
            endif()
            return()
        else()
            if (NOT _pre STREQUAL "")
                set(${OUT_VAR} "${_maj}.${_min}.${_pat}-${_pre}.dev.${_cnt}" PARENT_SCOPE)
            else()
                math(EXPR _next_pat "${_pat} + 1")
                set(${OUT_VAR} "${_maj}.${_min}.${_next_pat}-dev.${_cnt}" PARENT_SCOPE)
            endif()
            return()
        endif()
    endif()

    set(${OUT_VAR} "2.0.0-dev" PARENT_SCOPE)
endfunction()

# Self-test mode: `cmake -DCSE_TEST_RESOLVE_VERSION=ON -P cmake/ResolveEngineVersion.cmake`
if (CSE_TEST_RESOLVE_VERSION)
    macro(_assert_ver OVERRIDE_ARG DESCRIBE_ARG EXPECTED)
        cse_resolve_engine_version("${OVERRIDE_ARG}" "${DESCRIBE_ARG}" _got)
        if (NOT _got STREQUAL "${EXPECTED}")
            message(FATAL_ERROR
                "cse_resolve_engine_version('${OVERRIDE_ARG}', '${DESCRIBE_ARG}') "
                "returned '${_got}', expected '${EXPECTED}'")
        endif()
    endmacro()

    _assert_ver("2.0.3"  "v2.0.2-5-gdeadbee"       "2.0.3")
    _assert_ver("v2.1.0" ""                        "2.1.0")
    _assert_ver(""       "v2.0.2-0-gdbb277d"       "2.0.2")
    _assert_ver(""       "v2.0.2-1-g3fef348"       "2.0.3-dev.1")
    _assert_ver(""       "v2.0.2-12-gabcdef0"      "2.0.3-dev.12")
    _assert_ver(""       "v2.1.0-rc.1-0-g1234567"  "2.1.0-rc.1")
    _assert_ver(""       "v2.1.0-rc.1-4-g1234567"  "2.1.0-rc.1.dev.4")
    _assert_ver(""       ""                        "2.0.0-dev")
    _assert_ver(""       "fatal: no names found"   "2.0.0-dev")
    message(STATUS "ResolveEngineVersion self-test OK (9/9 cases)")
endif()

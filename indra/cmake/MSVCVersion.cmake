# -*- cmake -*-
#
# The oldest MSVC the tree builds with: the toolset Visual Studio 2026 first
# shipped, 14.50, whose compiler is 19.50 (_MSC_VER 1950). Visual Studio
# 2022's last is 14.44, and Visual Studio 2026 installs it beside its own as
# the v143 toolset. llpreprocessor.h refuses a compile below the floor too.
#
# Checked before project() from what names the toolset there -- the Visual
# Studio generator and its toolset (-T), or a Developer Command Prompt's
# environment -- since vcpkg builds the ports inside project(), and
# al_check_msvc_version() checks the compiler project() found. clang-cl is
# held to the toolset whose headers and libraries it compiles against, which
# its _MSC_VER names.

include_guard(GLOBAL)

set(AL_MSVC_MINIMUM_VERSION 1950)
set(al_msvc_minimum_text "Visual Studio 2026's MSVC toolset (14.50, cl 19.50) or newer")
set(
  al_msvc_preset_text
  "Configure with a vs2026 preset, or Ninja from a Visual Studio 2026 Developer Command Prompt."
)

if(CMAKE_GENERATOR MATCHES "^Visual Studio ([0-9]+) " AND CMAKE_MATCH_1 LESS 18)
  message(
    FATAL_ERROR
    "The ${CMAKE_GENERATOR} generator is not supported: Alchemy builds with "
    "${al_msvc_minimum_text}. ${al_msvc_preset_text}"
  )
endif()

if(CMAKE_GENERATOR MATCHES "^Visual Studio" AND CMAKE_GENERATOR_TOOLSET)
  set(al_msvc_old_toolset OFF)
  if(CMAKE_GENERATOR_TOOLSET MATCHES "(^|,)v([0-9]+)(,|$)" AND CMAKE_MATCH_2 LESS 145)
    set(al_msvc_old_toolset ON)
  endif()
  if(
    CMAKE_GENERATOR_TOOLSET MATCHES "(^|,)version=([0-9]+\\.[0-9]+)"
    AND CMAKE_MATCH_2 VERSION_LESS 14.50
  )
    set(al_msvc_old_toolset ON)
  endif()
  if(al_msvc_old_toolset)
    message(
      FATAL_ERROR
      "The toolset ${CMAKE_GENERATOR_TOOLSET} is not supported: Alchemy builds with "
      "${al_msvc_minimum_text}. Leave the toolset unset, or name v145 at 14.50 or newer."
    )
  endif()
endif()

if(
  NOT CMAKE_GENERATOR MATCHES "^Visual Studio"
  AND NOT "$ENV{VCToolsVersion}" STREQUAL ""
  AND "$ENV{VCToolsVersion}" VERSION_LESS 14.50
)
  message(
    FATAL_ERROR
    "This Developer Command Prompt's MSVC toolset, $ENV{VCToolsVersion}, is not supported: "
    "Alchemy builds with ${al_msvc_minimum_text}. ${al_msvc_preset_text}"
  )
endif()

# al_check_msvc_version()
#   Fails the configure where the compiler project() found is MSVC, or
#   simulates it, below the floor.
function(al_check_msvc_version)
  if(NOT MSVC_VERSION OR NOT MSVC_VERSION LESS AL_MSVC_MINIMUM_VERSION)
    return()
  endif()
  message(
    FATAL_ERROR
    "${CMAKE_CXX_COMPILER} reports _MSC_VER ${MSVC_VERSION}, which is not supported: "
    "Alchemy builds with ${al_msvc_minimum_text}. ${al_msvc_preset_text}"
  )
endfunction()

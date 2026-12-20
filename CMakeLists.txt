cmake_minimum_required(VERSION 3.25)

project(TexSolve VERSION 0.1.0 LANGUAGES C CXX)

include(GNUInstallDirs)
include(CMakePackageConfigHelpers)
find_package(Gettext REQUIRED)
find_package(Intl REQUIRED)

option(TEXSOLVE_BUILD_TESTS "Build TexSolve tests" ${PROJECT_IS_TOP_LEVEL})
option(TEXSOLVE_BUILD_CLI "Build the TexSolve command-line program" ON)
option(TEXSOLVE_BUILD_MCP "Build the TexSolve MCP stdio server" ON)
option(TEXSOLVE_ENABLE_INSTALL "Generate TexSolve install rules" ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(cmake/TexSolveDependencies.cmake)

function(texsolve_enable_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endfunction()

set(TEXSOLVE_TRANSLATIONS)
foreach(_locale IN ITEMS en_US zh_CN)
  set(_translation "${PROJECT_BINARY_DIR}/locale/${_locale}/LC_MESSAGES/texsolve.mo")
  add_custom_command(OUTPUT "${_translation}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PROJECT_BINARY_DIR}/locale/${_locale}/LC_MESSAGES"
    COMMAND ${GETTEXT_MSGFMT_EXECUTABLE} -c -o "${_translation}"
            "${PROJECT_SOURCE_DIR}/po/${_locale}.po"
    DEPENDS "${PROJECT_SOURCE_DIR}/po/${_locale}.po"
    VERBATIM)
  list(APPEND TEXSOLVE_TRANSLATIONS "${_translation}")
endforeach()
add_custom_target(texsolve_translations ALL DEPENDS ${TEXSOLVE_TRANSLATIONS})

add_library(texsolve_objects OBJECT
  src/texsolve.cpp
  src/parser.cpp
  src/evaluator.cpp
  src/solver.cpp
  src/i18n.cpp)
add_dependencies(texsolve_objects texsolve_translations)
set_target_properties(texsolve_objects PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(texsolve_objects PRIVATE "${PROJECT_SOURCE_DIR}/include")
target_link_libraries(texsolve_objects PRIVATE TexSolveThirdParty::all Intl::Intl)
texsolve_enable_warnings(texsolve_objects)
target_compile_definitions(texsolve_objects PRIVATE TEXSOLVE_BUILDING_DLL)

add_library(texsolve_shared SHARED $<TARGET_OBJECTS:texsolve_objects>)
add_library(texsolve_static STATIC $<TARGET_OBJECTS:texsolve_objects>)
add_library(TexSolve::shared ALIAS texsolve_shared)
add_library(TexSolve::static ALIAS texsolve_static)
set_target_properties(texsolve_shared PROPERTIES OUTPUT_NAME texsolve PREFIX "" EXPORT_NAME shared)
set_target_properties(texsolve_static PROPERTIES OUTPUT_NAME texsolve_static EXPORT_NAME static)
target_include_directories(texsolve_shared PUBLIC
  "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_include_directories(texsolve_static PUBLIC
  "$<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_compile_definitions(texsolve_static INTERFACE TEXSOLVE_STATIC)
target_link_libraries(texsolve_shared PRIVATE TexSolveThirdParty::all Intl::Intl)
# Use the plain library name for the static target so a consumer that requests a
# fully static runtime (-static) resolves libintl.a instead of libintl.dll.a.
# The imported Intl::Intl target pins an absolute import library path, which
# would keep a static-linked MCP server dependent on libintl-8.dll.
target_link_libraries(texsolve_static PUBLIC
  "$<BUILD_INTERFACE:TexSolveThirdParty::all>"
  "$<INSTALL_INTERFACE:TexSolveThirdParty::all>"
  intl)

if(TEXSOLVE_BUILD_CLI)
  # REQ-014 keeps the CLI dynamically linked to texsolve.dll. The install rules
  # below copy the matching UCRT64 runtime DLLs next to the binaries so an
  # installed tree runs without a system-wide MSYS2 installation.
  add_executable(texsolve_cli src/cli.cpp src/parser.cpp src/i18n.cpp)
  add_dependencies(texsolve_cli texsolve_translations)
  set_target_properties(texsolve_cli PROPERTIES OUTPUT_NAME texsolve)
  target_link_libraries(texsolve_cli PRIVATE TexSolve::shared TexSolveThirdParty::all Intl::Intl)
  target_include_directories(texsolve_cli PRIVATE "${PROJECT_SOURCE_DIR}/include")
  texsolve_enable_warnings(texsolve_cli)
endif()

if(TEXSOLVE_BUILD_MCP)
  add_library(texsolve_mcp_core STATIC
    src/mcp/json.cpp
    src/mcp/context_store.cpp
    src/mcp/tools.cpp
    src/mcp/server.cpp)
  target_include_directories(texsolve_mcp_core PUBLIC "${PROJECT_SOURCE_DIR}/include")
  target_link_libraries(texsolve_mcp_core PUBLIC TexSolve::static)
  texsolve_enable_warnings(texsolve_mcp_core)
  # Static runtime is an interface requirement: the MCP server must start on a
  # machine without the UCRT64 GCC runtime DLLs. Tests consume the same core and
  # are linked the same way so they validate the shipped binary.
  if(MINGW)
    target_link_libraries(texsolve_mcp_core PUBLIC iconv)
    target_link_options(texsolve_mcp_core INTERFACE -static -static-libgcc -static-libstdc++)
  endif()

  add_executable(texsolve_mcp src/mcp/main.cpp)
  set_target_properties(texsolve_mcp PROPERTIES OUTPUT_NAME texsolve-mcp)
  target_link_libraries(texsolve_mcp PRIVATE texsolve_mcp_core)
  texsolve_enable_warnings(texsolve_mcp)
endif()

if(TEXSOLVE_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(TEXSOLVE_ENABLE_INSTALL)
  foreach(_locale IN ITEMS en_US zh_CN)
    install(FILES "${PROJECT_BINARY_DIR}/locale/${_locale}/LC_MESSAGES/texsolve.mo"
      DESTINATION "${CMAKE_INSTALL_LOCALEDIR}/${_locale}/LC_MESSAGES")
  endforeach()
  install(TARGETS texsolve_shared texsolve_static
    EXPORT TexSolveTargets
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
  if(TEXSOLVE_BUILD_CLI)
    install(TARGETS texsolve_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  endif()
  if(TEXSOLVE_BUILD_MCP)
    install(TARGETS texsolve_mcp RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  endif()
  if(MINGW)
    # The CLI is dynamically linked by design (REQ-014); its recursive UCRT64
    # runtime dependencies must travel with the installation. DLLs are copied
    # from the compiler's bin directory, which is the supported runtime.
    get_filename_component(_texsolve_mingw_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    foreach(_runtime_dll IN ITEMS
        libgcc_s_seh-1.dll
        libwinpthread-1.dll
        libstdc++-6.dll
        libintl-8.dll
        libiconv-2.dll
        libgfortran-5.dll
        libquadmath-0.dll)
      if(NOT EXISTS "${_texsolve_mingw_bin}/${_runtime_dll}")
        message(FATAL_ERROR "Required UCRT64 runtime DLL is missing: ${_texsolve_mingw_bin}/${_runtime_dll}")
      endif()
      install(FILES "${_texsolve_mingw_bin}/${_runtime_dll}"
        DESTINATION ${CMAKE_INSTALL_BINDIR})
    endforeach()
  endif()
  # Only include/common/ is part of the public header set. It is installed
  # under include/texsolve/ so consumers include <texsolve/texsolve.h>.
  install(DIRECTORY "${PROJECT_SOURCE_DIR}/include/common/"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/texsolve"
    FILES_MATCHING
    PATTERN "*.h"
    PATTERN "*.hpp"
    PATTERN "*.hxx")
  set(TEXSOLVE_ARCHIVE_FILENAMES)
  foreach(_archive IN LISTS TEXSOLVE_THIRD_PARTY_ARCHIVES)
    list(APPEND _texsolve_archive_sources "${TEXSOLVE_THIRD_PARTY_ROOT}/${_archive}")
    get_filename_component(_archive_name "${_archive}" NAME)
    list(APPEND TEXSOLVE_ARCHIVE_FILENAMES "${_archive_name}")
  endforeach()
  install(FILES ${_texsolve_archive_sources} DESTINATION ${CMAKE_INSTALL_LIBDIR}/texsolve)
  install(EXPORT TexSolveTargets NAMESPACE TexSolve:: DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/TexSolve)
  configure_package_config_file(cmake/TexSolveConfig.cmake.in
    "${PROJECT_BINARY_DIR}/TexSolveConfig.cmake"
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/TexSolve)
  write_basic_package_version_file("${PROJECT_BINARY_DIR}/TexSolveConfigVersion.cmake"
    VERSION ${PROJECT_VERSION} COMPATIBILITY SameMajorVersion)
  install(FILES "${PROJECT_BINARY_DIR}/TexSolveConfig.cmake" "${PROJECT_BINARY_DIR}/TexSolveConfigVersion.cmake"
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/TexSolve)
endif()

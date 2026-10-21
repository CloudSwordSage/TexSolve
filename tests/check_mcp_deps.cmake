if(NOT EXISTS "${EXE}")
  message(FATAL_ERROR "MCP executable not found: ${EXE}")
endif()

if(NOT OBJDUMP OR NOT EXISTS "${OBJDUMP}")
  message(FATAL_ERROR "objdump is required to inspect the MCP executable dependencies")
endif()

execute_process(
  COMMAND "${OBJDUMP}" -p "${EXE}"
  OUTPUT_VARIABLE dump
  ERROR_VARIABLE dump_error
  RESULT_VARIABLE dump_status)
if(NOT dump_status EQUAL 0)
  message(FATAL_ERROR "objdump failed for ${EXE}: ${dump_error}")
endif()

string(REGEX MATCHALL "DLL Name: [^\r\n]+" entries "${dump}")
set(non_system)
set(observed)
foreach(entry IN LISTS entries)
  string(REGEX REPLACE "^DLL Name: " "" name "${entry}")
  string(STRIP "${name}" name)
  list(APPEND observed "${name}")
  string(TOLOWER "${name}" lower)
  # GCC runtime, libintl, libiconv, the TexSolve DLL, and MSYS runtimes must not
  # appear: the MCP server has to start from a plain Windows installation.
  if(lower MATCHES "^(lib|msys|mingw|texsolve)")
    list(APPEND non_system "${name}")
  endif()
endforeach()

list(REMOVE_DUPLICATES observed)
list(SORT observed)
message(STATUS "MCP executable dependencies: ${observed}")
if(non_system)
  list(REMOVE_DUPLICATES non_system)
  message(FATAL_ERROR "MCP executable has non-system DLL dependencies: ${non_system}")
endif()

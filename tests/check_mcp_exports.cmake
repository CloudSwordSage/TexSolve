if(NOT EXISTS "${EXE}")
  message(FATAL_ERROR "MCP executable not found: ${EXE}")
endif()

if(NOT OBJDUMP OR NOT EXISTS "${OBJDUMP}")
  message(FATAL_ERROR "objdump is required to inspect the MCP executable exports")
endif()

execute_process(
  COMMAND "${OBJDUMP}" -p "${EXE}"
  OUTPUT_VARIABLE dump
  ERROR_VARIABLE dump_error
  RESULT_VARIABLE dump_status)
if(NOT dump_status EQUAL 0)
  message(FATAL_ERROR "objdump failed for ${EXE}: ${dump_error}")
endif()

string(REGEX MATCHALL "texsolve_[A-Za-z0-9_]+" leaked "${dump}")
list(REMOVE_DUPLICATES leaked)
if(leaked)
  message(FATAL_ERROR
    "Static MCP executable exports TexSolve symbols: ${leaked}")
endif()

if(NOT DEFINED BUILD_DIR OR NOT DEFINED SOURCE_DIR OR NOT DEFINED WORK_DIR)
  message(FATAL_ERROR "BUILD_DIR, SOURCE_DIR, and WORK_DIR are required")
endif()
if(NOT DEFINED CTEST_COMMAND OR CTEST_COMMAND STREQUAL "")
  set(CTEST_COMMAND ctest)
endif()

file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

set(INSTALL_DIR "${WORK_DIR}/install")
execute_process(
  COMMAND "${CMAKE_COMMAND}" --install "${BUILD_DIR}" --prefix "${INSTALL_DIR}"
  RESULT_VARIABLE install_status
  OUTPUT_VARIABLE install_output
  ERROR_VARIABLE install_error)
if(NOT install_status EQUAL 0)
  message(FATAL_ERROR
    "install failed (${install_status}): ${install_output}${install_error}")
endif()

set(consumer_build "${WORK_DIR}/consumer-build")
set(configure_command
  "${CMAKE_COMMAND}"
  -G "${CMAKE_GENERATOR}"
  -S "${SOURCE_DIR}/tests/consumer"
  -B "${consumer_build}"
  "-DCMAKE_PREFIX_PATH=${INSTALL_DIR}")
if(DEFINED CMAKE_C_COMPILER AND NOT CMAKE_C_COMPILER STREQUAL "")
  list(APPEND configure_command "-DCMAKE_C_COMPILER=${CMAKE_C_COMPILER}")
endif()
execute_process(
  COMMAND ${configure_command}
  RESULT_VARIABLE configure_status
  OUTPUT_VARIABLE configure_output
  ERROR_VARIABLE configure_error)
if(NOT configure_status EQUAL 0)
  message(FATAL_ERROR
    "consumer configure failed (${configure_status}): ${configure_output}${configure_error}")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" --build "${consumer_build}" --parallel
  RESULT_VARIABLE build_status
  OUTPUT_VARIABLE build_output
  ERROR_VARIABLE build_error)
if(NOT build_status EQUAL 0)
  message(FATAL_ERROR
    "consumer build failed (${build_status}): ${build_output}${build_error}")
endif()

execute_process(
  COMMAND "${CTEST_COMMAND}" --test-dir "${consumer_build}" --output-on-failure
  RESULT_VARIABLE test_status
  OUTPUT_VARIABLE test_output
  ERROR_VARIABLE test_error)
if(NOT test_status EQUAL 0)
  message(FATAL_ERROR
    "consumer tests failed (${test_status}): ${test_output}${test_error}")
endif()

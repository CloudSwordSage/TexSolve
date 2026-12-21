file(WRITE "${WORK_DIR}/cli-input.tex" "1+1")
file(WRITE "${WORK_DIR}/repl-input.txt"
  ":help\n:h backend\nx:=2\nx+1\n:definitions\n:precision 30\n\\sqrt{2}\n:precision 10001\n:max-iterations 2\n3!\n:backend symbolic ginac\n\\int_{0}^{1} e^{x^2}\\,dx\n:backend linear armadillo\n:backend integration boost\n:backend optimization nlopt\n:quit\n")
file(WRITE "${WORK_DIR}/repl-short-help.txt" ":h\n:quit\n")

function(run_cli expected_status expected_stdout expected_stderr)
  execute_process(
    COMMAND "${CMAKE_COMMAND}" -E env "LANG=en_US.UTF-8" "LC_ALL=en_US.UTF-8"
            "${CLI}" ${ARGN}
    RESULT_VARIABLE status
    OUTPUT_VARIABLE stdout
    ERROR_VARIABLE stderr)
  if(NOT status EQUAL expected_status OR NOT stdout MATCHES "${expected_stdout}" OR NOT stderr MATCHES "${expected_stderr}")
    message(FATAL_ERROR "CLI check failed: status=${status}, stdout=${stdout}, stderr=${stderr}")
  endif()
endfunction()

run_cli(0 "2" "^$" "1+1")
run_cli(0 "Usage: texsolve" "^$" --help)
run_cli(0 "Usage: texsolve" "^$" -h)
run_cli(0 "symbolic: auto, symengine, ginac" "^$" --help)
run_cli(0 "linear: auto, eigen, armadillo" "^$" --help)
run_cli(0 "integration: auto, gsl, boost" "^$" --help)
run_cli(0 "optimization: auto, ceres, nlopt" "^$" --help)
run_cli(0 "-m, --max-iterations COUNT" "^$" --help)
run_cli(0 "texsolve 1\\.1\\.0" "^$" --version)
run_cli(0 "texsolve 1\\.1\\.0" "^$" -v)
run_cli(0 "1\\.41421356237309504880168872421" "^$" --precision 30 "\\sqrt{2}")
run_cli(0 "1\\.414213562373095048801689" "^$" -p 25 "\\sqrt{2}")
run_cli(0 "2" "^$" --precision 10000 "1+1")
run_cli(0 "6" "^$" --max-iterations 3 "3!")
run_cli(0 "6" "^$" -m 3 "3!")
run_cli(6 "^$" "factorial iteration limit exceeded" --max-iterations 2 "3!")
run_cli(0 "2" "^$" --max-iterations 10000000 "1+1")
run_cli(0 "2" "^$" --backend symbolic ginac "1+1")
run_cli(0 "2" "^$" --backend linear armadillo "1+1")
run_cli(0 "backend: boost_math" "^$" --backend integration boost "\\int_{0}^{1} e^{x^2}\\,dx")
run_cli(0 "backend: boost_math" "^$" -b integration boost "\\int_{0}^{1} e^{x^2}\\,dx")
run_cli(0 "2" "^$" --backend optimization nlopt "1+1")
run_cli(0 "2" "^$" --file "${WORK_DIR}/cli-input.tex")
run_cli(0 "2" "^$" -f "${WORK_DIR}/cli-input.tex")
run_cli(0 "2" "Binary" --debug --file "${WORK_DIR}/cli-input.tex")
run_cli(0 "2" "Binary" -d -f "${WORK_DIR}/cli-input.tex")
run_cli(0 "2" "^$" differentiate "x^2")
run_cli(0 ".+" "^$" -- "-sin(x)")
run_cli(0 "-x" "^$" -- -x)
run_cli(0 "roots" "^$" solve "x^2=4")
run_cli(0 "domain: n" "^$" solve "\\sin{x}=0")
run_cli(0 "domain: x" "^$" solve "\\prod_{i=1}^{x}i=6")
run_cli(0 "backend: gsl" "^$" "\\int_{0}^{1} e^{x^2}\\,dx")
run_cli(0 "precision_digits: 12" "^$" "\\int_{0}^{1} e^{x^2}\\,dx")
run_cli(0 "matrix" "^$" linear [[\begin{pmatrix}1&2\\3&4\end{pmatrix}]])
run_cli(3 "^$" ".+" "\\unknown{x}")
run_cli(2 "^$" ".+" --unknown)
run_cli(2 "^$" ".+" -x)
run_cli(2 "^$" ".+" --repl solve)
run_cli(2 "^$" ".+" --debug --repl)
run_cli(2 "^$" ".+" --precision 0 "1+1")
run_cli(2 "^$" ".+" --precision 10001 "1+1")
run_cli(2 "^$" ".+" --precision)
run_cli(2 "^$" ".+" --max-iterations 0 "1+1")
run_cli(2 "^$" ".+" --max-iterations 10000001 "1+1")
run_cli(2 "^$" ".+" --max-iterations)
run_cli(2 "^$" ".+" --backend symbolic missing "1+1")
run_cli(2 "^$" ".+" --backend symbolic)

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env "LANG=zh_CN.UTF-8" "LC_ALL=zh_CN.UTF-8" "${CLI}" --help
  RESULT_VARIABLE zh_help_status
  OUTPUT_VARIABLE zh_help_stdout
  ERROR_VARIABLE zh_help_stderr)
if(NOT zh_help_status EQUAL 0 OR NOT zh_help_stdout MATCHES "用法：texsolve" OR
   NOT zh_help_stdout MATCHES "设置最大迭代次数" OR NOT zh_help_stderr STREQUAL "")
  message(FATAL_ERROR "Chinese help check failed: status=${zh_help_status}, stdout=${zh_help_stdout}, stderr=${zh_help_stderr}")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env "LANG=zh_CN.UTF-8" "LC_ALL=en_US.UTF-8" "${CLI}" --help
  RESULT_VARIABLE locale_precedence_status
  OUTPUT_VARIABLE locale_precedence_stdout
  ERROR_VARIABLE locale_precedence_stderr)
if(NOT locale_precedence_status EQUAL 0 OR
   NOT locale_precedence_stdout MATCHES "Usage: texsolve" OR
   NOT locale_precedence_stderr STREQUAL "")
  message(FATAL_ERROR "Locale precedence check failed: status=${locale_precedence_status}, stdout=${locale_precedence_stdout}, stderr=${locale_precedence_stderr}")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env "LANG=zh_CN.UTF-8" "LC_ALL=zh_CN.UTF-8" "${CLI}" "\\unknown{x}"
  RESULT_VARIABLE zh_diagnostic_status
  OUTPUT_VARIABLE zh_diagnostic_stdout
  ERROR_VARIABLE zh_diagnostic_stderr)
if(NOT zh_diagnostic_status EQUAL 3 OR NOT zh_diagnostic_stdout STREQUAL "" OR
   NOT zh_diagnostic_stderr MATCHES "未知命令")
  message(FATAL_ERROR "Chinese diagnostic check failed: status=${zh_diagnostic_status}, stdout=${zh_diagnostic_stdout}, stderr=${zh_diagnostic_stderr}")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env "LANG=en_US.UTF-8" "LC_ALL=en_US.UTF-8"
          "${CLI}" --repl
  INPUT_FILE "${WORK_DIR}/repl-input.txt"
  RESULT_VARIABLE repl_status
  OUTPUT_VARIABLE repl_stdout
  ERROR_VARIABLE repl_stderr)
if(NOT repl_status EQUAL 0 OR NOT repl_stdout MATCHES "REPL commands:" OR
   NOT repl_stdout MATCHES ":max-iterations COUNT" OR
   NOT repl_stdout MATCHES "Backend choices:" OR
   NOT repl_stdout MATCHES "optimization: auto, ceres, nlopt" OR
   NOT repl_stdout MATCHES "1\\.41421356237309504880168872421" OR
   NOT repl_stdout MATCHES "3" OR NOT repl_stdout MATCHES "1 variables" OR
   NOT repl_stderr MATCHES "factorial iteration limit exceeded" OR
   NOT repl_stderr MATCHES "GiNaC backend does not support" OR
   NOT repl_stderr MATCHES "context configuration rejected")
  message(FATAL_ERROR "REPL check failed: status=${repl_status}, stdout=${repl_stdout}, stderr=${repl_stderr}")
endif()
if(repl_stdout MATCHES "(^|\n)> ")
  message(FATAL_ERROR "Piped REPL must not print prompts: ${repl_stdout}")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env "LANG=en_US.UTF-8" "LC_ALL=en_US.UTF-8"
          "${CLI}" -r
  INPUT_FILE "${WORK_DIR}/repl-short-help.txt"
  RESULT_VARIABLE short_repl_status
  OUTPUT_VARIABLE short_repl_stdout
  ERROR_VARIABLE short_repl_stderr)
if(NOT short_repl_status EQUAL 0 OR NOT short_repl_stdout MATCHES "REPL commands:")
  message(FATAL_ERROR "short REPL check failed: status=${short_repl_status}, stdout=${short_repl_stdout}, stderr=${short_repl_stderr}")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env "LANG=en_US.UTF-8" "LC_ALL=en_US.UTF-8"
          "${CLI}"
  INPUT_FILE "${WORK_DIR}/cli-input.tex"
  RESULT_VARIABLE stdin_status
  OUTPUT_VARIABLE stdin_stdout
  ERROR_VARIABLE stdin_stderr)
if(NOT stdin_status EQUAL 0 OR NOT stdin_stdout MATCHES "2" OR NOT stdin_stderr STREQUAL "")
  message(FATAL_ERROR "stdin check failed: status=${stdin_status}, stdout=${stdin_stdout}, stderr=${stdin_stderr}")
endif()

execute_process(
  COMMAND "${CMAKE_COMMAND}" -E env "LANG=en_US.UTF-8" "LC_ALL=en_US.UTF-8"
          "${CLI}" --file "${WORK_DIR}/cli-input.tex"
  INPUT_FILE "${WORK_DIR}/cli-input.tex"
  RESULT_VARIABLE conflict_status)
if(NOT conflict_status EQUAL 2)
  message(FATAL_ERROR "file/stdin conflict returned ${conflict_status}, expected 2")
endif()

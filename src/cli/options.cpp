#include "texsolve/cli/options.hpp"

#include <cctype>
#include <charconv>
#include <cstdint>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <string_view>

#include "texsolve/cli/render.hpp"
#include "texsolve/cli/options.hpp"

namespace texsolve::cli {

    namespace {
        bool parse_uint_in_range(
            std::string_view value,
            uint32_t minimum,
            uint32_t maximum,
            uint32_t & out
        ) {
            uint32_t parsed = 0;
            const auto [end, error] = std::from_chars(
                value.data(),
                value.data() + value.size(),
                parsed
            );
            if (error != std::errc{} || end != value.data() + value.size() ||
                parsed < minimum || parsed > maximum) {
                return false;
            }
            out = parsed;
            return true;
        }

        /**
         * Parse and store one decimal precision value.
         *
         * Args:
         *     options: Context options to update.
         *     value: Decimal precision text in the supported range.
         * Returns:
         *     bool: True when value is valid and stored.
         */
        bool set_precision(
            texsolve_context_options & options,
            std::string_view value
        ) {
            return parse_uint_in_range(
                value,
                1,
                std::numeric_limits<uint32_t>::max(),
                options.precision_digits
            );
        }

        /**
         * Parse and store one maximum iteration count.
         *
         * Args:
         *     options: Context options to update.
         *     value: Iteration count text in the supported range.
         * Returns:
         *     bool: True when value is valid and stored.
         */
        bool set_max_iterations(
            texsolve_context_options & options,
            std::string_view value
        ) {
            return parse_uint_in_range(
                value,
                1,
                std::numeric_limits<uint32_t>::max(),
                options.max_iterations
            );
        }

        /**
         * Parse and store one category-specific backend selection.
         *
         * Args:
         *     options: Context options to update.
         *     category: Backend category name.
         *     name: Backend name within category.
         * Returns:
         *     bool: True when category and name form a valid selection.
         */
        bool set_backend(
            texsolve_context_options & options,
            std::string_view category,
            std::string_view name
        ) {
            const auto parse = [&](std::string_view automatic,
                                   std::string_view first,
                                   std::string_view second) {
                if (name == automatic)
                    return 0;
                if (name == first)
                    return 1;
                if (name == second)
                    return 2;
                return -1;
            };
            int selected = -1;
            int32_t * target = nullptr;
            if (category == "symbolic") {
                selected = parse("auto", "symengine", "ginac");
                target = &options.symbolic_backend;
            } else if (category == "linear") {
                selected = parse("auto", "eigen", "armadillo");
                target = &options.linear_algebra_backend;
            } else if (category == "integration") {
                selected = parse("auto", "gsl", "boost");
                target = &options.integration_backend;
            } else if (category == "optimization") {
                selected = parse("auto", "ceres", "nlopt");
                target = &options.optimization_backend;
            }
            if (target == nullptr || selected < 0)
                return false;
            *target = selected;
            return true;
        }
    } // namespace

    bool configure_repl(
        texsolve_context * context,
        texsolve_context_options & options,
        std::string_view line,
        std::string & error
    ) {
        const auto previous = options;
        bool valid = false;
        if (line.starts_with(":precision ")) {
            valid = set_precision(options, line.substr(11));
            if (!valid)
                error = translate_message("invalid precision value\n");
        } else if (line.starts_with(":max-iterations ")) {
            valid = set_max_iterations(options, line.substr(16));
            if (!valid)
                error = translate_message("invalid maximum iteration count\n");
        } else if (line.starts_with(":backend ")) {
            std::istringstream input(std::string(line.substr(9)));
            std::string category;
            std::string name;
            std::string trailing;
            valid = (input >> category >> name) && !(input >> trailing) &&
                    set_backend(options, category, name);
            if (!valid)
                error = translate_message("invalid backend selection\n");
        } else {
            error = translate_message("invalid REPL setting\n");
        }
        if (!valid) {
            options = previous;
            return false;
        }
        const auto status = texsolve_context_configure(context, &options);
        if (status != TEXSOLVE_STATUS_OK) {
            options = previous;
            error = translate_format_message(
                "context configuration rejected (status {0})\n",
                {std::to_string(status)}
            );
            return false;
        }
        return true;
    }

    namespace {
        int operation_for(std::string_view name) {
            if (name == "evaluate")
                return TEXSOLVE_OPERATION_EVALUATE;
            if (name == "simplify")
                return TEXSOLVE_OPERATION_SIMPLIFY;
            if (name == "expand")
                return TEXSOLVE_OPERATION_EXPAND;
            if (name == "factor")
                return TEXSOLVE_OPERATION_FACTOR;
            if (name == "differentiate")
                return TEXSOLVE_OPERATION_DIFFERENTIATE;
            if (name == "integrate")
                return TEXSOLVE_OPERATION_INTEGRATE;
            if (name == "limit")
                return TEXSOLVE_OPERATION_LIMIT;
            if (name == "sum")
                return TEXSOLVE_OPERATION_SUM;
            if (name == "product")
                return TEXSOLVE_OPERATION_PRODUCT;
            if (name == "solve")
                return TEXSOLVE_OPERATION_SOLVE;
            if (name == "linear" || name == "linear-algebra")
                return TEXSOLVE_OPERATION_LINEAR_ALGEBRA;
            if (name == "optimize")
                return TEXSOLVE_OPERATION_OPTIMIZE;
            if (name == "ode")
                return TEXSOLVE_OPERATION_ODE_IVP;
            if (name == "define")
                return TEXSOLVE_OPERATION_DEFINE;
            return -1;
        }

        int parse_precision_option(
            CommandLine & command,
            int argc,
            char ** argv,
            int & index
        ) {
            if (++index >= argc ||
                !set_precision(command.options, argv[index])) {
                std::cerr << translate_message("invalid precision value\n");
                return 2;
            }
            command.configure_context = true;
            return -1;
        }

        int parse_iterations_option(
            CommandLine & command,
            int argc,
            char ** argv,
            int & index
        ) {
            if (++index >= argc ||
                !set_max_iterations(command.options, argv[index])) {
                std::cerr << translate_message(
                    "invalid maximum iteration count\n"
                );
                return 2;
            }
            command.configure_context = true;
            return -1;
        }

        int parse_backend_option(
            CommandLine & command,
            int argc,
            char ** argv,
            int & index
        ) {
            if (index + 2 >= argc || !set_backend(
                                         command.options,
                                         argv[index + 1],
                                         argv[index + 2]
                                     )) {
                std::cerr << translate_message("invalid backend selection\n");
                return 2;
            }
            index += 2;
            command.configure_context = true;
            return -1;
        }

        int parse_file_option(
            CommandLine & command,
            int argc,
            char ** argv,
            int & index
        ) {
            if (++index >= argc) {
                std::cerr << translate_format_message(
                    "missing path after {0}\n",
                    {argv[index - 1]}
                );
                return 2;
            }
            command.file = argv[index];
            return -1;
        }

        int handle_value_option(
            int argc,
            char ** argv,
            int & index,
            CommandLine & command
        ) {
            const std::string_view argument(argv[index]);
            if (argument == "-p" || argument == "--precision")
                return parse_precision_option(command, argc, argv, index);
            if (argument == "-m" || argument == "--max-iterations")
                return parse_iterations_option(command, argc, argv, index);
            if (argument == "-b" || argument == "--backend")
                return parse_backend_option(command, argc, argv, index);
            if (argument == "-f" || argument == "--file")
                return parse_file_option(command, argc, argv, index);
            return -2;
        }

        int handle_flag_option(
            CommandLine & command,
            std::string_view argument,
            bool & options_ended
        ) {
            if (argument == "--") {
                options_ended = true;
                return -1;
            }
            if (argument == "-h" || argument == "--help") {
                print_help();
                return 0;
            }
            if (argument == "-v" || argument == "--version") {
                std::cout << "texsolve " << TEXSOLVE_VERSION_MAJOR << '.'
                          << TEXSOLVE_VERSION_MINOR << '.'
                          << TEXSOLVE_VERSION_PATCH << '\n';
                return 0;
            }
            if (argument == "-d" || argument == "--debug") {
                command.debug = true;
                return -1;
            }
            if (argument == "-r" || argument == "--repl") {
                command.force_repl = true;
                return -1;
            }
            return -2;
        }

        bool is_unknown_option(std::string_view argument) {
            return argument.starts_with("--") ||
                   (argument.size() > 1 && argument.front() == '-' &&
                    std::isalpha(static_cast<unsigned char>(argument[1])));
        }
    } // namespace

    int parse_command_line(int argc, char ** argv, CommandLine & command) {
        command.options.struct_size = sizeof(command.options);
        command.options.abi_version = TEXSOLVE_ABI_VERSION;
        bool options_ended = false;
        for (int index = 1; index < argc; ++index) {
            const std::string_view argument(argv[index]);
            if (options_ended) {
                command.expressions.emplace_back(argument);
                continue;
            }
            const int flag_status =
                handle_flag_option(command, argument, options_ended);
            if (flag_status != -2) {
                if (flag_status >= 0)
                    return flag_status;
                continue;
            }
            const int value_status =
                handle_value_option(argc, argv, index, command);
            if (value_status != -2) {
                if (value_status >= 0)
                    return value_status;
                continue;
            }
            if (const int selected = operation_for(argument);
                selected >= 0 && command.expressions.empty()) {
                command.operation = selected;
                continue;
            }
            if (is_unknown_option(argument)) {
                std::cerr << translate_format_message(
                    "unknown option: {0}\n",
                    {std::string(argument)}
                );
                return 2;
            }
            command.expressions.emplace_back(argument);
        }
        return -1;
    }

} // namespace texsolve::cli

#pragma once

#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>

namespace texsolve::i18n {

    /**
     * Initialize only the read-only GetText domain for this library. Does not
     * change the process locale or environment variables.
     */
    void initialize();

    /**
     * Apply locale environment selection to the host process. Executables call
     * this at startup; libraries must not call it implicitly.
     */
    void initialize_process_locale();

    /**
     * Translate one user-facing message.
     *
     * Args:
     *     message: English GetText message id.
     * Returns:
     *     std::string: UTF-8 translation selected by the configured locale.
     */
    std::string translate(std::string_view message);

    /**
     * Translate a whole sentence template and replace {0}, {1}, ... markers
     * with string arguments.
     */
    std::string translate_format(
        std::string_view message,
        std::initializer_list<std::string> args
    );

} // namespace texsolve::i18n

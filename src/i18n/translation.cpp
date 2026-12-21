#include "texsolve/i18n/translation.hpp"

#include <algorithm>
#include <cctype>
#include <clocale>
#include <cstdlib>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <string>

#include <libintl.h>
#include <windows.h>

namespace texsolve::i18n {
    namespace {

        int module_anchor;
        constexpr std::size_t kMaxModulePathChars = 32768;

        std::filesystem::path module_directory() {
            HMODULE module = nullptr;
            if (!GetModuleHandleExW(
                    GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                        GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                    reinterpret_cast<LPCWSTR>(&module_anchor),
                    &module
                )) {
                return {};
            }
            wchar_t path[kMaxModulePathChars];
            const DWORD length = GetModuleFileNameW(
                module,
                path,
                static_cast<DWORD>(std::size(path))
            );
            return length == 0 || length == std::size(path)
                       ? std::filesystem::path{}
                       : std::filesystem::path(path, path + length)
                             .parent_path();
        }

        std::string utf8_path(const std::filesystem::path & path) {
            const auto value = path.u8string();
            return {reinterpret_cast<const char *>(value.data()), value.size()};
        }

        const char * environment_value(const char * name) {
            const char * value = std::getenv(name);
            return value != nullptr && *value != '\0' ? value : nullptr;
        }

        void set_language_environment(const std::string & language) {
#ifdef _WIN32
            _putenv_s("LANGUAGE", language.c_str());
#else
            if (language.empty()) {
                unsetenv("LANGUAGE");
            } else {
                setenv("LANGUAGE", language.c_str(), 1);
            }
#endif
        }

        const char * selected_locale_override() {
            const char * value = environment_value("LC_ALL");
            if (value == nullptr)
                value = environment_value("LC_MESSAGES");
            if (value == nullptr)
                value = environment_value("LANG");
            return value;
        }

        // LC_ALL overrides LC_MESSAGES, which overrides LANG. An explicit
        // locale must also override an inherited LANGUAGE list so diagnostics
        // follow the selected locale.
        void apply_locale(const char * locale_override) {
            std::string lang =
                locale_override == nullptr ? "" : locale_override;
            std::ranges::transform(lang, lang.begin(), [](unsigned char ch) {
                return static_cast<char>(std::tolower(ch));
            });
            const bool is_c_locale = lang == "c" || lang.starts_with("c.") ||
                                     lang == "posix" ||
                                     lang.starts_with("posix.");
            const char * locale = lang.starts_with("zh_cn")   ? "zh_CN.UTF-8"
                                  : lang.starts_with("en_us") ? "en_US.UTF-8"
                                  : is_c_locale               ? "C"
                                  : locale_override == nullptr
                                      ? ""
                                      : locale_override;
            if (libintl_setlocale(LC_ALL, locale) == nullptr) {
                libintl_setlocale(LC_ALL, ".UTF-8");
            }
            if (locale_override != nullptr) {
                std::string language =
                    is_c_locale ? std::string{} : std::string(locale_override);
                const auto suffix = language.find_first_of(".@");
                if (suffix != std::string::npos)
                    language.erase(suffix);
                set_language_environment(language);
            }
        }

        std::filesystem::path locale_directory() {
            if (const char * override_dir = std::getenv("TEXSOLVE_LOCALE_DIR");
                override_dir != nullptr && *override_dir != '\0') {
                return override_dir;
            }
            const auto directory = module_directory();
            const auto build_tree = directory / "locale";
            return std::filesystem::exists(build_tree)
                       ? build_tree
                       : directory.parent_path() / "share" / "locale";
        }

    } // namespace

    void initialize_process_locale() {
        static std::once_flag once;
        std::call_once(once, [] { apply_locale(selected_locale_override()); });
    }

    void initialize() {
        static std::once_flag once;
        std::call_once(once, [] {
            const auto path = utf8_path(locale_directory());
            bindtextdomain("texsolve", path.c_str());
            bind_textdomain_codeset("texsolve", "UTF-8");
            textdomain("texsolve");
        });
    }

    std::string translate(std::string_view message) {
        initialize();
        const std::string id(message);
        return dgettext("texsolve", id.c_str());
    }

    std::string translate_format(
        std::string_view message,
        std::initializer_list<std::string> args
    ) {
        std::string result = translate(message);
        std::size_t index = 0;
        for (const auto & argument : args) {
            const std::string marker = "{" + std::to_string(index++) + "}";
            for (std::size_t position = result.find(marker);
                 position != std::string::npos;
                 position = result.find(marker, position + argument.size())) {
                result.replace(position, marker.size(), argument);
            }
        }
        return result;
    }

} // namespace texsolve::i18n

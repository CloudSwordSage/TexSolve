#include "common/texsolve.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>

#include "texsolve/core/execution.hpp"
#include "texsolve/core/result.hpp"
#include "texsolve/core/types.hpp"
#include "texsolve/core/validation.hpp"
#include "texsolve/i18n/translation.hpp"

using texsolve::core::Config;
using texsolve::core::config_from_options;
using texsolve::core::execute_request;
using texsolve::core::in_enum_range;
using texsolve::core::make_snapshot;
using texsolve::core::valid_config;
using texsolve::core::view_of;

extern "C" {

uint32_t TEXSOLVE_CALL texsolve_abi_version(void) {
    return TEXSOLVE_ABI_VERSION;
}

texsolve_status TEXSOLVE_CALL texsolve_context_create(texsolve_context ** out) {
    if (out == nullptr)
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    *out = nullptr;
    try {
        texsolve::i18n::initialize();
        *out = new texsolve_context();
        return TEXSOLVE_STATUS_OK;
    } catch (const std::bad_alloc &) {
        return TEXSOLVE_STATUS_INTERNAL_ERROR;
    } catch (...) {
        return TEXSOLVE_STATUS_INTERNAL_ERROR;
    }
}

void TEXSOLVE_CALL texsolve_context_destroy(texsolve_context * ctx) {
    delete ctx;
}

texsolve_status TEXSOLVE_CALL texsolve_context_configure(
    texsolve_context * ctx,
    const texsolve_context_options * options
) {
    if (ctx == nullptr || options == nullptr) {
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    }
    if (options->struct_size < TEXSOLVE_CONTEXT_OPTIONS_V1_SIZE ||
        options->abi_version != TEXSOLVE_ABI_VERSION) {
        return TEXSOLVE_STATUS_ABI_MISMATCH;
    }
    if (!in_enum_range(options->symbolic_backend, TEXSOLVE_SYMBOLIC_GINAC) ||
        !in_enum_range(
            options->linear_algebra_backend,
            TEXSOLVE_LINEAR_ALGEBRA_ARMADILLO
        ) ||
        !in_enum_range(
            options->integration_backend,
            TEXSOLVE_INTEGRATION_BOOST_MATH
        ) ||
        !in_enum_range(
            options->optimization_backend,
            TEXSOLVE_OPTIMIZATION_NLOPT
        )) {
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    }
    const Config next = config_from_options(*options);
    if (!valid_config(next))
        return TEXSOLVE_STATUS_RESOURCE_LIMIT;
    ctx->config = next;
    return TEXSOLVE_STATUS_OK;
}

texsolve_status TEXSOLVE_CALL texsolve_context_snapshot(
    const texsolve_context * ctx,
    texsolve_result ** out
) {
    if (out == nullptr)
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    *out = nullptr;
    if (ctx == nullptr)
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    try {
        *out = make_snapshot(*ctx).release();
        return TEXSOLVE_STATUS_OK;
    } catch (...) {
        return TEXSOLVE_STATUS_INTERNAL_ERROR;
    }
}

texsolve_status TEXSOLVE_CALL texsolve_context_reset(texsolve_context * ctx) {
    if (ctx == nullptr)
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    ctx->variables.clear();
    ctx->functions.clear();
    return TEXSOLVE_STATUS_OK;
}

texsolve_status TEXSOLVE_CALL texsolve_execute(
    texsolve_context * ctx,
    const texsolve_request * request,
    texsolve_result ** out
) {
    if (out == nullptr)
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    *out = nullptr;
    if (ctx == nullptr || request == nullptr) {
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    }
    if (request->struct_size < TEXSOLVE_REQUEST_V1_SIZE ||
        request->abi_version != TEXSOLVE_ABI_VERSION) {
        return TEXSOLVE_STATUS_ABI_MISMATCH;
    }
    try {
        const auto status = execute_request(*ctx, *request, out);
        if (*out != nullptr)
            texsolve::core::clamp_diagnostic_spans(**out, request->latex.size);
        return status;
    } catch (...) {
        if (*out != nullptr) {
            texsolve_result_destroy(*out);
            *out = nullptr;
        }
        texsolve::core::fail_result(
            out,
            TEXSOLVE_STATUS_INTERNAL_ERROR,
            TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
            "internal exception"
        );
        return TEXSOLVE_STATUS_INTERNAL_ERROR;
    }
}

void TEXSOLVE_CALL texsolve_result_destroy(texsolve_result * result) {
    delete result;
}

texsolve_status TEXSOLVE_CALL
texsolve_result_status(const texsolve_result * result) {
    return result == nullptr ? TEXSOLVE_STATUS_INVALID_ARGUMENT
                             : result->status;
}

int32_t TEXSOLVE_CALL texsolve_result_kind(const texsolve_result * result) {
    return result == nullptr ? TEXSOLVE_RESULT_NONE : result->kind;
}

texsolve_string_view TEXSOLVE_CALL
texsolve_result_name(const texsolve_result * result) {
    return result == nullptr ? texsolve_string_view{nullptr, 0}
                             : view_of(result->name);
}

texsolve_string_view TEXSOLVE_CALL
texsolve_result_exact_latex(const texsolve_result * result) {
    return result == nullptr ? texsolve_string_view{nullptr, 0}
                             : view_of(result->exact);
}

texsolve_string_view TEXSOLVE_CALL
texsolve_result_approximation(const texsolve_result * result) {
    return result == nullptr ? texsolve_string_view{nullptr, 0}
                             : view_of(result->approximation);
}

texsolve_string_view TEXSOLVE_CALL
texsolve_result_backend(const texsolve_result * result) {
    if (result == nullptr)
        return {nullptr, 0};
    const texsolve_result * node = result;
    while (node != nullptr && node->backend.empty())
        node = node->parent;
    return node == nullptr ? texsolve_string_view{nullptr, 0}
                           : view_of(node->backend);
}

size_t TEXSOLVE_CALL
texsolve_result_child_count(const texsolve_result * result) {
    return result == nullptr ? 0 : result->children.size();
}

const texsolve_result * TEXSOLVE_CALL
texsolve_result_child(const texsolve_result * result, size_t index) {
    return result == nullptr || index >= result->children.size()
               ? nullptr
               : result->children[index].get();
}

size_t TEXSOLVE_CALL
texsolve_result_diagnostic_count(const texsolve_result * result) {
    return result == nullptr ? 0 : result->diagnostics.size();
}

texsolve_status TEXSOLVE_CALL texsolve_result_diagnostic(
    const texsolve_result * result,
    size_t index,
    texsolve_diagnostic * out
) {
    if (result == nullptr || out == nullptr ||
        index >= result->diagnostics.size()) {
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    }
    if (out->struct_size < TEXSOLVE_DIAGNOSTIC_V1_MIN_SIZE) {
        return TEXSOLVE_STATUS_ABI_MISMATCH;
    }
    const uint32_t caller_size = out->struct_size;
    const auto & source = result->diagnostics[index];
    texsolve_diagnostic value{
        sizeof(texsolve_diagnostic),
        source.severity,
        source.code,
        source.begin_byte,
        source.end_byte,
        view_of(source.message)
    };
    std::memcpy(out, &value, std::min<size_t>(caller_size, sizeof(value)));
    return TEXSOLVE_STATUS_OK;
}

const texsolve_result * TEXSOLVE_CALL
texsolve_result_metadata(const texsolve_result * result) {
    while (result != nullptr && !result->metadata)
        result = result->parent;
    return result == nullptr ? nullptr : result->metadata.get();
}

void TEXSOLVE_CALL texsolve_initialize_process_locale(void) {
    texsolve::i18n::initialize_process_locale();
}

texsolve_status TEXSOLVE_CALL texsolve_translate_message(
    texsolve_string_view message_id,
    char * buffer,
    size_t buffer_capacity,
    size_t * required_size
) {
    if (required_size == nullptr || !texsolve::core::valid_view(message_id) ||
        (buffer == nullptr && buffer_capacity != 0)) {
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    }
    try {
        const std::string_view id(
            message_id.data == nullptr ? "" : message_id.data,
            message_id.size
        );
        const std::string translated = texsolve::i18n::translate(id);
        *required_size = translated.size();
        if (buffer_capacity < translated.size() + 1)
            return TEXSOLVE_STATUS_RESOURCE_LIMIT;
        if (buffer != nullptr) {
            std::memcpy(buffer, translated.data(), translated.size());
            buffer[translated.size()] = '\0';
        }
        return TEXSOLVE_STATUS_OK;
    } catch (...) {
        return TEXSOLVE_STATUS_INTERNAL_ERROR;
    }
}

texsolve_status TEXSOLVE_CALL texsolve_debug_ast(
    texsolve_context * ctx,
    const texsolve_request * request,
    texsolve_result ** out
) {
    if (out == nullptr)
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    *out = nullptr;
    if (ctx == nullptr || request == nullptr)
        return TEXSOLVE_STATUS_INVALID_ARGUMENT;
    if (request->struct_size < TEXSOLVE_REQUEST_V1_SIZE ||
        request->abi_version != TEXSOLVE_ABI_VERSION) {
        return TEXSOLVE_STATUS_ABI_MISMATCH;
    }
    try {
        return texsolve::core::debug_ast(*ctx, *request, out);
    } catch (...) {
        if (*out != nullptr) {
            texsolve_result_destroy(*out);
            *out = nullptr;
        }
        texsolve::core::fail_result(
            out,
            TEXSOLVE_STATUS_INTERNAL_ERROR,
            TEXSOLVE_DIAGNOSTIC_INTERNAL_EXCEPTION,
            "internal exception"
        );
        return TEXSOLVE_STATUS_INTERNAL_ERROR;
    }
}

} // extern "C"

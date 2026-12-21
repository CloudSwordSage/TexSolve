#include "texsolve/core/bindings.hpp"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "texsolve/core/result.hpp"
#include "texsolve/core/validation.hpp"
#include "texsolve/parser/api.hpp"

namespace texsolve::core {

    namespace {
        bool valid_binding_utf8(texsolve_string_view view) {
            return texsolve::is_valid_utf8(
                std::string_view(
                    view.data == nullptr ? "" : view.data,
                    view.size
                )
            );
        }

        texsolve_status validate_binding_inputs(
            const texsolve_binding & binding,
            std::size_t & input_bytes,
            uint32_t input_limit,
            texsolve_result ** out
        ) {
            if (binding.struct_size < TEXSOLVE_BINDING_V1_SIZE ||
                !valid_view(binding.name) || !valid_view(binding.value_latex) ||
                !valid_view(binding.lower_latex) ||
                !valid_view(binding.upper_latex)) {
                return TEXSOLVE_STATUS_INVALID_ARGUMENT;
            }
            if (!checked_add(binding.name.size, input_bytes) ||
                !checked_add(binding.value_latex.size, input_bytes) ||
                !checked_add(binding.lower_latex.size, input_bytes) ||
                !checked_add(binding.upper_latex.size, input_bytes)) {
                return TEXSOLVE_STATUS_INVALID_ARGUMENT;
            }
            if (input_bytes > input_limit) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_RESOURCE_LIMIT,
                    TEXSOLVE_DIAGNOSTIC_INPUT_LIMIT,
                    "aggregate input byte limit exceeded"
                );
            }
            const std::string_view name_view(
                binding.name.data,
                binding.name.size
            );
            if (!texsolve::is_valid_utf8(name_view)) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_INVALID_UTF8,
                    TEXSOLVE_DIAGNOSTIC_INVALID_UTF8,
                    "binding name is not valid UTF-8"
                );
            }
            if (!valid_binding_utf8(binding.value_latex) ||
                !valid_binding_utf8(binding.lower_latex) ||
                !valid_binding_utf8(binding.upper_latex)) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_INVALID_UTF8,
                    TEXSOLVE_DIAGNOSTIC_INVALID_UTF8,
                    "binding expression is not valid UTF-8"
                );
            }
            return TEXSOLVE_STATUS_OK;
        }

        texsolve_status parse_binding_name(
            const texsolve_binding & binding,
            const Config & effective,
            std::string & name,
            texsolve_result ** out
        ) {
            const std::string_view name_view(
                binding.name.data,
                binding.name.size
            );
            const auto name_ast = texsolve::parse(
                name_view,
                effective.max_nesting_depth,
                effective.max_ast_nodes
            );
            const bool plain_symbol =
                name_view.size() == 1 &&
                std::isalpha(static_cast<unsigned char>(name_view.front()));
            const bool command_symbol =
                name_view.starts_with("\\") && name_ast.ok &&
                name_ast.root.text == name_view && name_view != "\\pi" &&
                name_view != "\\infty";
            if (!name_ast.ok ||
                name_ast.root.kind != texsolve::NodeKind::Symbol ||
                (!plain_symbol && !command_symbol)) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DUPLICATE_NAME,
                    "binding name must be one scalar symbol"
                );
            }
            name.assign(name_view);
            return TEXSOLVE_STATUS_OK;
        }

        texsolve_status parse_binding_bounds(
            RequestExecution & exec,
            const texsolve_binding & binding,
            const std::string & name,
            texsolve_result ** out
        ) {
            const auto add_bound = [&](texsolve_string_view view,
                                       auto & bounds) {
                if (view.size == 0)
                    return true;
                auto parsed_bound = texsolve::parse(
                    std::string_view(view.data, view.size),
                    exec.effective.max_nesting_depth,
                    exec.effective.max_ast_nodes
                );
                return parsed_bound.ok &&
                       bounds.emplace(name, std::move(parsed_bound.root))
                           .second;
            };
            if (!add_bound(binding.lower_latex, exec.bindings.lower_bounds) ||
                !add_bound(binding.upper_latex, exec.bindings.upper_bounds)) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_SEMANTIC_ERROR,
                    TEXSOLVE_DIAGNOSTIC_DOMAIN_ERROR,
                    "binding bounds must be valid scalar expressions"
                );
            }
            return TEXSOLVE_STATUS_OK;
        }

        texsolve_status parse_binding_value(
            RequestExecution & exec,
            const texsolve_binding & binding,
            const std::string & name,
            texsolve_result ** out
        ) {
            const std::string_view value(
                binding.value_latex.data,
                binding.value_latex.size
            );
            auto value_ast = texsolve::parse(
                value,
                exec.effective.max_nesting_depth,
                exec.effective.max_ast_nodes
            );
            if (!value_ast.ok ||
                value_ast.root.kind == texsolve::NodeKind::Definition ||
                !exec.bindings.bindings.emplace(name, std::move(value_ast.root))
                     .second) {
                texsolve::ParseOutput error;
                error.message = "binding names must be unique scalar symbols";
                error.diagnostic_code = TEXSOLVE_DIAGNOSTIC_DUPLICATE_NAME;
                *out =
                    make_error(TEXSOLVE_STATUS_SEMANTIC_ERROR, error).release();
                return TEXSOLVE_STATUS_SEMANTIC_ERROR;
            }
            return parse_binding_bounds(exec, binding, name, out);
        }
    } // namespace

    texsolve_status parse_bindings(
        RequestExecution & exec,
        texsolve_result ** out
    ) {
        if (!exec.definition) {
            for (const auto & [name, value] : exec.context.variables) {
                auto binding = texsolve::parse(
                    value,
                    exec.effective.max_nesting_depth,
                    exec.effective.max_ast_nodes
                );
                if (!binding.ok) {
                    const auto status =
                        status_from_parse_error(binding.diagnostic_code);
                    binding.message = "stored context variable '" + name +
                                      "' is invalid: " + binding.message;
                    binding.error_begin = 0;
                    binding.error_end = exec.latex.size();
                    *out = make_error(status, binding).release();
                    return status;
                }
                exec.bindings.bindings.emplace(name, std::move(binding.root));
            }
        }
        const auto * binding_bytes =
            reinterpret_cast<const unsigned char *>(exec.request.bindings);
        for (std::size_t index = 0; index < exec.request.binding_count;
             ++index) {
            const auto * binding = reinterpret_cast<const texsolve_binding *>(
                binding_bytes + index * exec.request.binding_stride
            );
            if (const auto status = validate_binding_inputs(
                    *binding,
                    exec.input_bytes,
                    exec.effective.max_input_bytes,
                    out
                );
                status != TEXSOLVE_STATUS_OK) {
                return status;
            }
            std::string name;
            if (const auto status =
                    parse_binding_name(*binding, exec.effective, name, out);
                status != TEXSOLVE_STATUS_OK) {
                return status;
            }
            if (const auto status =
                    parse_binding_value(exec, *binding, name, out);
                status != TEXSOLVE_STATUS_OK) {
                return status;
            }
            if (exec.deadline.exceeded()) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                    TEXSOLVE_DIAGNOSTIC_DEADLINE,
                    "request deadline exceeded"
                );
            }
        }
        return TEXSOLVE_STATUS_OK;
    }

    namespace {
        texsolve_status parse_residual_entry(
            RequestExecution & exec,
            std::size_t index,
            texsolve_result ** out
        ) {
            const auto residual = exec.request.residuals[index];
            if (!valid_view(residual) ||
                !checked_add(residual.size, exec.input_bytes)) {
                return TEXSOLVE_STATUS_INVALID_ARGUMENT;
            }
            if (exec.input_bytes > exec.effective.max_input_bytes) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_RESOURCE_LIMIT,
                    TEXSOLVE_DIAGNOSTIC_INPUT_LIMIT,
                    "aggregate input byte limit exceeded"
                );
            }
            const auto parsed_residual = texsolve::parse(
                std::string_view(residual.data, residual.size),
                exec.effective.max_nesting_depth,
                exec.effective.max_ast_nodes
            );
            if (!parsed_residual.ok) {
                const auto status = parsed_residual.diagnostic_code ==
                                            TEXSOLVE_DIAGNOSTIC_INVALID_UTF8
                                        ? TEXSOLVE_STATUS_INVALID_UTF8
                                        : TEXSOLVE_STATUS_PARSE_ERROR;
                *out = make_error(status, parsed_residual).release();
                return status;
            }
            exec.residuals.push_back(parsed_residual.root);
            if (exec.deadline.exceeded()) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                    TEXSOLVE_DIAGNOSTIC_DEADLINE,
                    "request deadline exceeded"
                );
            }
            return TEXSOLVE_STATUS_OK;
        }
    } // namespace

    texsolve_status parse_residuals(
        RequestExecution & exec,
        texsolve_result ** out
    ) {
        for (std::size_t index = 0; index < exec.request.residual_count;
             ++index) {
            if (const auto status = parse_residual_entry(exec, index, out);
                status != TEXSOLVE_STATUS_OK) {
                return status;
            }
        }
        return TEXSOLVE_STATUS_OK;
    }

    int32_t resolve_optimization_kind(
        const texsolve_request & request,
        const std::vector<texsolve::Node> & residuals,
        texsolve_result ** out,
        texsolve_status & status
    ) {
        const int32_t kind =
            request.optimization_kind == TEXSOLVE_OPTIMIZATION_KIND_AUTO
                ? (residuals.empty() ? TEXSOLVE_OPTIMIZATION_KIND_GENERAL
                                     : TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES)
                : request.optimization_kind;
        if ((kind == TEXSOLVE_OPTIMIZATION_KIND_GENERAL &&
             !residuals.empty()) ||
            (kind == TEXSOLVE_OPTIMIZATION_KIND_LEAST_SQUARES &&
             residuals.empty())) {
            status = fail_result(
                out,
                TEXSOLVE_STATUS_INVALID_ARGUMENT,
                TEXSOLVE_DIAGNOSTIC_INCOMPLETE_PROBLEM,
                "optimization kind and residual array disagree"
            );
            return 0;
        }
        return kind;
    }

    void append_residual_only_variables(
        texsolve::Node & root,
        const BindingCollection & collection
    ) {
        for (const auto & [name, value] : collection.bindings) {
            (void)value;
            texsolve::Node variable;
            variable.kind = texsolve::NodeKind::Symbol;
            variable.text = name;
            root.children.push_back(std::move(variable));
        }
        texsolve::Node objective;
        objective.kind = texsolve::NodeKind::Integer;
        objective.text = "0";
        root.children.push_back(std::move(objective));
    }

    namespace {
        texsolve_status commit_variable_definition(
            RequestExecution & exec,
            std::unique_ptr<texsolve_result> & result,
            texsolve_result ** out
        ) {
            const auto & target = exec.parsed.root.children[0];
            const auto & body = exec.parsed.root.children[1];
            result->name = target.text;
            std::map<std::string, std::string> pending_variable;
            pending_variable.emplace(target.text, source_of(exec.latex, body));
            if (exec.deadline.exceeded()) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                    TEXSOLVE_DIAGNOSTIC_DEADLINE,
                    "request deadline exceeded"
                );
            }
            exec.context.variables.erase(target.text);
            exec.context.functions.erase(target.text);
            exec.context.variables.insert(
                pending_variable.extract(target.text)
            );
            *out = result.release();
            return TEXSOLVE_STATUS_OK;
        }

        texsolve_status commit_function_definition(
            RequestExecution & exec,
            std::unique_ptr<texsolve_result> & result,
            texsolve_result ** out
        ) {
            const auto & target = exec.parsed.root.children[0];
            const auto & body = exec.parsed.root.children[1];
            result->name = target.text;
            if (contains_call(body, target.text)) {
                texsolve::ParseOutput error = exec.parsed;
                error.message = "recursive user functions are unsupported";
                error.diagnostic_code = TEXSOLVE_DIAGNOSTIC_ARITY_MISMATCH;
                error.error_begin = body.begin;
                error.error_end = body.end;
                *out =
                    make_error(TEXSOLVE_STATUS_SEMANTIC_ERROR, error).release();
                return TEXSOLVE_STATUS_SEMANTIC_ERROR;
            }
            Definition value;
            for (const auto & parameter : target.children) {
                value.parameters.push_back(parameter.text);
            }
            value.body = source_of(exec.latex, body);
            std::map<std::string, Definition> pending_function;
            pending_function.emplace(target.text, std::move(value));
            if (exec.deadline.exceeded()) {
                return fail_result(
                    out,
                    TEXSOLVE_STATUS_DEADLINE_EXCEEDED,
                    TEXSOLVE_DIAGNOSTIC_DEADLINE,
                    "request deadline exceeded"
                );
            }
            exec.context.variables.erase(target.text);
            exec.context.functions.erase(target.text);
            exec.context.functions.insert(
                pending_function.extract(target.text)
            );
            *out = result.release();
            return TEXSOLVE_STATUS_OK;
        }
    } // namespace

    texsolve_status commit_definition(
        RequestExecution & exec,
        std::unique_ptr<texsolve_result> & result,
        texsolve_result ** out
    ) {
        if (exec.parsed.root.children[0].kind == texsolve::NodeKind::Symbol) {
            return commit_variable_definition(exec, result, out);
        }
        return commit_function_definition(exec, result, out);
    }

} // namespace texsolve::core

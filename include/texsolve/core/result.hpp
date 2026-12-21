#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "texsolve/core/types.hpp"
#include "texsolve/core/ast.hpp"
#include "texsolve/solver/api.hpp"

namespace texsolve::core {

    std::unique_ptr<texsolve_result> make_node(
        int32_t kind,
        std::string name = {},
        std::string exact = {}
    );
    void append_real(
        texsolve_result & parent,
        const char * name,
        std::string value
    );
    std::unique_ptr<texsolve_result> make_snapshot(
        const texsolve_context & context
    );
    std::unique_ptr<texsolve_result> make_error(
        texsolve_status status,
        const texsolve::ParseOutput & parsed
    );
    texsolve_status fail_result(
        texsolve_result ** out,
        texsolve_status status,
        int32_t code,
        std::string message
    ) noexcept;
    bool valid_view(texsolve_string_view view);
    bool checked_add(std::size_t value, std::size_t & total);
    void attach_metadata(texsolve_result & result, uint32_t precision);
    std::unique_ptr<texsolve_result> from_solver(
        const texsolve::SolverNode & source
    );
    void link_tree(
        texsolve_result & node,
        const texsolve_result * parent = nullptr
    );
    std::string source_of(std::string_view input, const texsolve::Node & node);
    bool contains_call(const texsolve::Node & node, std::string_view name);

} // namespace texsolve::core

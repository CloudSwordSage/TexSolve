#include "texsolve/parser/api.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "texsolve/parser/parser.hpp"

namespace texsolve {

    bool is_valid_utf8(std::string_view input) {
        std::size_t index = 0;
        while (index < input.size()) {
            const auto lead = static_cast<unsigned char>(input[index]);
            if (lead < 0x80) {
                ++index;
                continue;
            }
            std::size_t count = 0;
            uint32_t codepoint = 0;
            if ((lead & 0xE0) == 0xC0) {
                count = 2;
                codepoint = lead & 0x1F;
            } else if ((lead & 0xF0) == 0xE0) {
                count = 3;
                codepoint = lead & 0x0F;
            } else if ((lead & 0xF8) == 0xF0) {
                count = 4;
                codepoint = lead & 0x07;
            } else
                return false;
            if (index + count > input.size())
                return false;
            for (std::size_t offset = 1; offset < count; ++offset) {
                const auto byte =
                    static_cast<unsigned char>(input[index + offset]);
                if ((byte & 0xC0) != 0x80)
                    return false;
                codepoint = (codepoint << 6) | (byte & 0x3F);
            }
            if ((count == 2 && codepoint < 0x80) ||
                (count == 3 && codepoint < 0x800) ||
                (count == 4 && codepoint < 0x10000) || codepoint > 0x10FFFF ||
                (codepoint >= 0xD800 && codepoint <= 0xDFFF))
                return false;
            index += count;
        }
        return true;
    }

    ParseOutput parse(
        std::string_view input,
        uint32_t max_depth,
        uint32_t max_nodes
    ) {
        return parser::Parser(
                   parser::ParserOptions{input, max_depth, max_nodes}
        )
            .run();
    }

    ParseOutput parse_for_debug(
        std::string_view input,
        uint32_t max_depth,
        uint32_t max_nodes
    ) {
        auto output = parse(input, max_depth, max_nodes);
        if (output.ok) {
            output.ast.clear();
            parser::render_node(output.root, 0, output.ast);
        }
        return output;
    }

} // namespace texsolve

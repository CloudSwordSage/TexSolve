#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "common/texsolve.h"

namespace texsolve::mcp {

    /** Return true when a context id has the shape accepted by the server. */
    bool valid_context_id(std::string_view id);

    /**
     * Owns the persistent TexSolve contexts exposed through the MCP server.
     *
     * Contexts are independent by construction: each entry is a separate
     * texsolve_context allocation, and a lookup never falls back to another
     * context. The server processes messages on one thread, so the store does
     * not synchronize access. All remaining contexts are destroyed with the
     * store.
     */
    class ContextStore {
        public:
            static constexpr std::size_t kDefaultLimit = 16;

            explicit ContextStore(std::size_t limit = kDefaultLimit);
            ~ContextStore();

            ContextStore(const ContextStore &) = delete;
            ContextStore & operator=(const ContextStore &) = delete;

            struct CreateResult {
                    std::string id;
                    std::string error;
            };

            struct Lookup {
                    texsolve_context * context = nullptr;
                    std::string error;
            };

            /** Create an independent context, optionally with a client-chosen
             * id. */
            CreateResult create(std::string_view requested_id = {});

            /** Resolve an id to its context; the context stays owned by the
             * store. */
            Lookup find(std::string_view id) const;

            /** Clear definitions while keeping configuration. */
            bool reset(std::string_view id, std::string & error);

            /** Destroy one context and release its memory. */
            bool destroy(std::string_view id, std::string & error);

            /** Return live ids in creation order. */
            std::vector<std::string> ids() const;

            std::size_t size() const {
                return entries_.size();
            }
            std::size_t limit() const {
                return limit_;
            }

        private:
            struct Entry {
                    std::string id;
                    texsolve_context * context = nullptr;
            };

            Entry * find_entry(std::string_view id);

            std::vector<Entry> entries_;
            std::size_t limit_;
            std::uint64_t next_id_ = 1;
    };

    /** Own one throwaway context so stateless tool calls cannot leak state. */
    class ScopedContext {
        public:
            ScopedContext();
            ~ScopedContext();

            ScopedContext(const ScopedContext &) = delete;
            ScopedContext & operator=(const ScopedContext &) = delete;

            texsolve_context * get() const {
                return context_;
            }
            const std::string & error() const {
                return error_;
            }

        private:
            texsolve_context * context_ = nullptr;
            std::string error_;
    };

} // namespace texsolve::mcp

#include "texsolve/mcp/context/store.hpp"

#include <cctype>
#include <memory>
#include <utility>

namespace texsolve::mcp {

    namespace {

        constexpr std::size_t kMaxContextIdLength = 64;
        constexpr std::string_view kInvalidContextIdMessage =
            "invalid context_id; expected 1-64 characters from [A-Za-z0-9_-]";

        bool valid_context_id(std::string_view id) {
            if (id.empty() || id.size() > kMaxContextIdLength)
                return false;
            for (const char character : id) {
                const auto byte = static_cast<unsigned char>(character);
                if (std::isalnum(byte) == 0 && character != '-' &&
                    character != '_')
                    return false;
            }
            return true;
        }

    } // namespace

    ContextStore::ContextStore(std::size_t limit) : limit_(limit) {
    }

    ContextStore::~ContextStore() {
        for (auto & entry : entries_)
            texsolve_context_destroy(entry.context);
    }

    ContextStore::CreateResult ContextStore::create(
        std::string_view requested_id
    ) {
        if (entries_.size() >= limit_) {
            return {
                {},
                "context limit reached (" + std::to_string(limit_) +
                    " live contexts); destroy an unused context first"
            };
        }
        std::string id;
        if (!requested_id.empty()) {
            if (!valid_context_id(requested_id)) {
                return {{}, std::string(kInvalidContextIdMessage)};
            }
            if (find_entry(requested_id) != nullptr) {
                return {
                    {},
                    "context already exists: " + std::string(requested_id)
                };
            }
            id = requested_id;
        } else {
            do {
                id = "ctx-" + std::to_string(next_id_++);
            } while (find_entry(id) != nullptr);
        }
        texsolve_context * context = nullptr;
        if (texsolve_context_create(&context) != TEXSOLVE_STATUS_OK ||
            context == nullptr) {
            return {{}, "failed to allocate a TexSolve context"};
        }
        std::unique_ptr<texsolve_context, decltype(&texsolve_context_destroy)>
            guard(context, &texsolve_context_destroy);
        Entry entry;
        entry.id = std::move(id);
        entry.context = context;
        entries_.push_back(std::move(entry));
        guard.release();
        return {entries_.back().id, {}};
    }

    ContextStore::Entry * ContextStore::find_entry(std::string_view id) {
        for (auto & entry : entries_) {
            if (entry.id == id)
                return &entry;
        }
        return nullptr;
    }

    ContextStore::Lookup ContextStore::find(std::string_view id) const {
        Lookup result;
        if (!valid_context_id(id)) {
            result.error.assign(kInvalidContextIdMessage);
            return result;
        }
        for (const auto & entry : entries_) {
            if (entry.id == id) {
                result.context = entry.context;
                return result;
            }
        }
        result.error = "context not found: " + std::string(id);
        return result;
    }

    bool ContextStore::reset(std::string_view id, std::string & error) {
        if (!valid_context_id(id)) {
            error.assign(kInvalidContextIdMessage);
            return false;
        }
        Entry * entry = find_entry(id);
        if (entry == nullptr) {
            error = "context not found: " + std::string(id);
            return false;
        }
        if (texsolve_context_reset(entry->context) != TEXSOLVE_STATUS_OK) {
            error = "failed to reset context: " + std::string(id);
            return false;
        }
        return true;
    }

    bool ContextStore::destroy(std::string_view id, std::string & error) {
        if (!valid_context_id(id)) {
            error.assign(kInvalidContextIdMessage);
            return false;
        }
        for (auto entry = entries_.begin(); entry != entries_.end(); ++entry) {
            if (entry->id != id)
                continue;
            texsolve_context_destroy(entry->context);
            entries_.erase(entry);
            return true;
        }
        error = "context not found: " + std::string(id);
        return false;
    }

    std::vector<std::string> ContextStore::ids() const {
        std::vector<std::string> result;
        result.reserve(entries_.size());
        for (const auto & entry : entries_)
            result.push_back(entry.id);
        return result;
    }

    ScopedContext::ScopedContext() {
        if (texsolve_context_create(&context_) != TEXSOLVE_STATUS_OK ||
            context_ == nullptr) {
            context_ = nullptr;
            error_ = "failed to allocate a TexSolve context";
        }
    }

    ScopedContext::~ScopedContext() {
        texsolve_context_destroy(context_);
    }

} // namespace texsolve::mcp

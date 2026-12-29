#pragma once

#include "catalog/catalog_repository.hpp"

#include <cstddef>
#include <string>
#include <vector>

namespace afterimage {
    struct HistoryChange final {
        Variant before;
        EditRecipe after;
    };

    struct HistoryEntry final {
        std::string label;
        std::vector<HistoryChange> changes;
        std::size_t bytes = 0;
    };

    // The session prepares storage before writing the catalog. Publication and
    // cursor movement after the transaction succeeds require no allocations.
    class EditHistory final {
    public:
        static constexpr std::size_t maximumEntries = 100;
        static constexpr std::size_t maximumBytes = 32 * 1024 * 1024;

        EditHistory();
        [[nodiscard]] HistoryEntry prepare(std::string label,
            const std::vector<VariantRecipeChange>& changes) const;
        void record(HistoryEntry entry) noexcept;
        [[nodiscard]] const HistoryEntry* nextUndo() const noexcept;
        [[nodiscard]] const HistoryEntry* nextRedo() const noexcept;
        void didUndo() noexcept { --cursor_; }
        void didRedo() noexcept { ++cursor_; }
        [[nodiscard]] std::size_t retainedBytes() const noexcept { return bytes_; }
        [[nodiscard]] std::size_t size() const noexcept { return entries_.size(); }

    private:
        std::vector<HistoryEntry> entries_;
        std::size_t cursor_ = 0;
        std::size_t bytes_ = 0;
    };
}

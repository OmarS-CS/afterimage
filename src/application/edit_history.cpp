#include "application/edit_history.hpp"

#include <algorithm>
#include <stdexcept>

namespace afterimage {
    namespace {
        // Include dynamic backing storage and a conservative allowance per allocation.
        std::size_t recipeBytes(const EditRecipe& recipe)
        {
            return recipe.masterCurve.points().capacity() * sizeof(ToneCurvePoint) + 64
                + (recipe.negative ? recipe.negative->profileIdentity().capacity() + 1 + 64 : 0);
        }

        void charge(std::size_t& total, std::size_t bytes)
        {
            if (bytes > EditHistory::maximumBytes - total)
                throw std::runtime_error("This edit exceeds the session undo history budget. Select fewer targets.");
            total += bytes;
        }
    }

    EditHistory::EditHistory()
    {
        entries_.reserve(maximumEntries);
        bytes_ = entries_.capacity() * sizeof(HistoryEntry) + 64;
    }

    HistoryEntry EditHistory::prepare(std::string label, const std::vector<VariantRecipeChange>& changes) const
    {
        HistoryEntry entry { std::move(label), {}, 0 };
        const auto count = std::count_if(changes.begin(), changes.end(), [](const auto& change) {
            return change.expected.recipe != change.replacement;
        });
        if (!count) return entry;
        const auto overhead = entries_.capacity() * sizeof(HistoryEntry) + 64;
        auto total = overhead;
        if (std::size_t(count) > (maximumBytes - total) / sizeof(HistoryChange))
            throw std::runtime_error("This edit exceeds the session undo history budget. Select fewer targets.");
        entry.changes.reserve(std::size_t(count));
        charge(total, entry.changes.capacity() * sizeof(HistoryChange));
        charge(total, entry.label.capacity() + 1 + 128);
        for (const auto& change : changes) {
            if (change.expected.recipe == change.replacement) continue;
            // Check before allocating each snapshot and account its actual retained capacity.
            auto projected = total;
            charge(projected, recipeBytes(change.expected.recipe));
            charge(projected, recipeBytes(change.replacement));
            entry.changes.push_back({ change.expected, change.replacement });
            charge(total, recipeBytes(entry.changes.back().before.recipe));
            charge(total, recipeBytes(entry.changes.back().after));
        }
        entry.bytes = total - overhead;
        return entry;
    }

    void EditHistory::record(HistoryEntry entry) noexcept
    {
        if (entry.changes.empty()) return;
        while (entries_.size() > cursor_) {
            bytes_ -= entries_.back().bytes;
            entries_.pop_back();
        }
        while (entries_.size() == maximumEntries || entry.bytes > maximumBytes - bytes_) {
            bytes_ -= entries_.front().bytes;
            entries_.erase(entries_.begin());
        }
        bytes_ += entry.bytes;
        entries_.push_back(std::move(entry));
        cursor_ = entries_.size();
    }

    const HistoryEntry* EditHistory::nextUndo() const noexcept
    {
        return cursor_ ? &entries_[cursor_ - 1] : nullptr;
    }

    const HistoryEntry* EditHistory::nextRedo() const noexcept
    {
        return cursor_ < entries_.size() ? &entries_[cursor_] : nullptr;
    }
}

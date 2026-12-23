#pragma once

#include <stdexcept>

namespace afterimage {
    // Independent v1 component. Neutral values keep previous recipe semantics.
    class HighlightsShadows final {
    public:
        static constexpr int maximum = 100;

        explicit HighlightsShadows(int highlights = 0, int shadows = 0)
            : highlights_(highlights), shadows_(shadows)
        {
            if (highlights < -maximum || highlights > maximum || shadows < -maximum
                || shadows > maximum)
                throw std::invalid_argument(
                    "Highlights and shadows must be between -100 and +100.");
        }

        [[nodiscard]] int highlights() const noexcept { return highlights_; }
        [[nodiscard]] int shadows() const noexcept { return shadows_; }
        [[nodiscard]] bool neutral() const noexcept { return highlights_ == 0 && shadows_ == 0; }

        friend bool operator==(HighlightsShadows a, HighlightsShadows b) noexcept
        {
            return a.highlights_ == b.highlights_ && a.shadows_ == b.shadows_;
        }
        friend bool operator!=(HighlightsShadows a, HighlightsShadows b) noexcept
        {
            return !(a == b);
        }

    private:
        int highlights_, shadows_;
    };
}

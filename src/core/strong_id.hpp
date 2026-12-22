#pragma once

#include "uuid.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace afterimage {

    template <typename Tag> class StrongId final {
    public:
        static StrongId generate() { return StrongId { Uuid::generate() }; }

        static std::optional<StrongId> parse(std::string_view text)
        {
            auto uuid = Uuid::parse(text);

            if (!uuid) {
                return std::nullopt;
            }

            return StrongId { std::move(*uuid) };
        }

        [[nodiscard]] const Uuid& value() const noexcept { return value_; }

        [[nodiscard]] std::string toString() const { return value_.toString(); }

        friend bool operator==(const StrongId& lhs, const StrongId& rhs) noexcept
        {
            return lhs.value_ == rhs.value_;
        }

        friend bool operator!=(const StrongId& lhs, const StrongId& rhs) noexcept
        {
            return !(lhs == rhs);
        }

    private:
        explicit StrongId(Uuid value) : value_(std::move(value)) { }

        Uuid value_;
    };

    // Domain IDs

    struct PhotoIdTag;
    struct AssetIdTag;
    struct RollIdTag;
    struct VariantIdTag;
    struct CollectionIdTag;

    using PhotoId = StrongId<PhotoIdTag>;
    using AssetId = StrongId<AssetIdTag>;
    using RollId = StrongId<RollIdTag>;
    using VariantId = StrongId<VariantIdTag>;
    using CollectionId = StrongId<CollectionIdTag>;

} // namespace afterimage

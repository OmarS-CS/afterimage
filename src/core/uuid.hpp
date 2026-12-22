#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace afterimage {

    class Uuid final {
    public:
        using Bytes = std::array<std::uint8_t, 16>;

        static Uuid generate();
        static std::optional<Uuid> parse(std::string_view text);

        [[nodiscard]] std::string toString() const;
        [[nodiscard]] const Bytes& bytes() const noexcept;

        friend bool operator==(const Uuid& lhs, const Uuid& rhs) noexcept
        {
            return lhs.bytes_ == rhs.bytes_;
        }

        friend bool operator!=(const Uuid& lhs, const Uuid& rhs) noexcept { return !(lhs == rhs); }

    private:
        explicit Uuid(Bytes bytes) noexcept;

        Bytes bytes_ { };
    };

} // namespace afterimage
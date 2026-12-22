#include "collection.hpp"
#include "metadata_filter.hpp"

#include <utf8proc.h>

#include <stdexcept>
#include <utility>

namespace afterimage {
    CollectionName collectionNameV1(std::string_view input)
    {
        if (input.size() > maxCollectionNameBytes)
            throw std::invalid_argument("Collection names may contain at most 256 UTF-8 bytes.");

        auto first = input.size();
        std::size_t last = 0;
        for (std::size_t offset = 0; offset < input.size();) {
            utf8proc_int32_t codepoint;
            const auto length
                = utf8proc_iterate(reinterpret_cast<const utf8proc_uint8_t*>(input.data() + offset),
                    static_cast<utf8proc_ssize_t>(input.size() - offset), &codepoint);
            if (length < 0 || codepoint == 0)
                throw std::invalid_argument("Collection names must be valid UTF-8 without NUL.");
            const auto category = utf8proc_category(codepoint);
            const bool space
                = (category >= UTF8PROC_CATEGORY_ZS && category <= UTF8PROC_CATEGORY_ZP)
                || (codepoint >= 0x09 && codepoint <= 0x0D) || codepoint == 0x85;
            const auto end = offset + static_cast<std::size_t>(length);
            if (!space) {
                if (first == input.size())
                    first = offset;
                last = end;
            }
            offset = end;
        }
        if (last == 0)
            throw std::invalid_argument("Enter a collection name.");
        const auto display = input.substr(first, last - first);
        auto key = metadataTextKeyV1(display);
        if (!key || key->empty())
            throw std::invalid_argument("Collection names must contain text.");
        if (*key == "all photos")
            throw std::invalid_argument("All Photos is reserved for the Library scope.");
        return { std::string(display), std::move(*key) };
    }
}

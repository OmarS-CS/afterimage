#pragma once

#include "photo_preview.hpp"

namespace afterimage::frontend {
    std::optional<EditRecipe> editFilmNegative(QWidget* parent, const PhotoPreviewResult& source,
        const EditRecipe& committed);
}

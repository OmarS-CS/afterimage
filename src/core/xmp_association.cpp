#include "xmp_association.hpp"
#include "photo_file_type.hpp"

#include <algorithm>

namespace afterimage {
    namespace {
        namespace fs = std::filesystem;

        bool xmpExtension(const fs::path& path)
        {
            const auto extension = path.extension().native();
            return extension.size() == 4 && extension[0] == '.'
                && (extension[1] == 'x' || extension[1] == 'X')
                && (extension[2] == 'm' || extension[2] == 'M')
                && (extension[3] == 'p' || extension[3] == 'P');
        }

    }

    XmpAssociation inspectXmpAssociation(
        const fs::path& image, const fs::path& previous, const std::function<bool()>& cancelled)
    {
        const auto type = classifyPhotoFile(image);
        const bool raw = type == PhotoFileType::Raw;
        if (!raw && type != PhotoFileType::Jpeg)
            return { };
        std::error_code error;
        const auto parent
            = fs::canonical(image.has_parent_path() ? image.parent_path() : fs::path("."), error);
        auto expected = image;
        expected += ".xmp";
        if (error)
            return { SidecarStatus::Unavailable, expected };
        expected = parent / expected.filename();
        std::vector<fs::path> exact, stem, owners;
        bool currentRaw = false, stemQualifiedElsewhere = false;
        for (fs::directory_iterator it(parent, error), end; !error && it != end;
            it.increment(error)) {
            if (cancelled && cancelled())
                return { SidecarStatus::Unavailable, expected };
            const auto& path = it->path();
            const bool exactName = path.stem() == image.filename();
            const bool stemName = raw && path.stem() == image.stem();
            if ((exactName || stemName) && xmpExtension(path)) {
                if (exactName) {
                    exact.push_back(path);
                }
                else {
                    stem.push_back(path);
                }
                continue;
            }
            if (!raw || (!stemName && path.filename() != image.stem()))
                continue;
            const auto type = classifyPhotoFile(path);
            if (type != PhotoFileType::Raw && type != PhotoFileType::Jpeg)
                continue;
            const auto state = it->symlink_status(error);
            if (error)
                break;
            if (!fs::is_regular_file(state))
                continue;
            if (path.filename() == image.stem())
                stemQualifiedElsewhere = true;
            if (stemName && type == PhotoFileType::Raw) {
                owners.push_back(path);
                currentRaw |= path.filename() == image.filename();
            }
        }
        if (error)
            return { SidecarStatus::Unavailable, expected };
        std::sort(exact.begin(), exact.end());
        std::sort(stem.begin(), stem.end());
        std::sort(owners.begin(), owners.end());
        auto candidates = exact;
        candidates.insert(candidates.end(), stem.begin(), stem.end());
        if (exact.size() > 1 || (exact.empty() && stem.size() > 1))
            return { SidecarStatus::Ambiguous, expected, false, candidates, owners };
        if (exact.size() == 1)
            return { SidecarStatus::Ready, exact.front(), true, candidates, owners };
        if (!stem.empty() && !stemQualifiedElsewhere) {
            if (owners.size() > 1 || (owners.size() == 1 && !currentRaw))
                return { SidecarStatus::Ambiguous, stem.front(), false, candidates, owners };
            if (currentRaw || previous == stem.front())
                return { SidecarStatus::Ready, stem.front(), false, candidates, owners };
        }
        return { SidecarStatus::Missing, previous.empty() ? expected : previous, false, candidates,
            owners };
    }
}

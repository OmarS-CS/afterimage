#include "import_batch_planner.hpp"

#include "core/photo_file_type.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace afterimage {

    namespace {

        struct CandidateGroup final {
            std::vector<std::filesystem::path> rawPaths;
            std::vector<std::filesystem::path> jpegPaths;
            std::vector<std::filesystem::path> thumbnailPaths;
        };

        std::filesystem::path groupKey(const std::filesystem::path& path)
        {
            return path.parent_path() / path.stem();
        }

        void sortPaths(std::vector<std::filesystem::path>& paths)
        {
            std::sort(paths.begin(), paths.end(),
                [](const std::filesystem::path& left, const std::filesystem::path& right) {
                    return left.generic_u8string() < right.generic_u8string();
                });
        }

        void appendAll(std::vector<std::filesystem::path>& destination,
            const std::vector<std::filesystem::path>& source)
        {
            destination.insert(destination.end(), source.begin(), source.end());
        }

    } // namespace

    ImportBatchPlan ImportBatchPlanner::plan(const std::vector<std::filesystem::path>& paths) const
    {
        ImportBatchPlan result;

        std::map<std::filesystem::path, CandidateGroup> groups;

        // Avoid processing an identical supplied path more
        // than once.
        std::set<std::filesystem::path> seenPaths;

        for (const auto& inputPath : paths) {

            if (inputPath.empty()) {
                continue;
            }

            const std::filesystem::path path = inputPath.lexically_normal();

            if (!seenPaths.insert(path).second) {
                continue;
            }

            const PhotoFileType type = classifyPhotoFile(path);

            if (type == PhotoFileType::Other) {

                result.ignoredPaths.push_back(path);

                continue;
            }

            CandidateGroup& group = groups[groupKey(path)];

            switch (type) {

            case PhotoFileType::Raw:
                group.rawPaths.push_back(path);
                break;

            case PhotoFileType::Jpeg:
                group.jpegPaths.push_back(path);
                break;

            case PhotoFileType::Thumbnail:
                group.thumbnailPaths.push_back(path);
                break;

            case PhotoFileType::Other:
                // Handled above.
                break;
            }
        }

        for (auto& entry : groups) {

            CandidateGroup& group = entry.second;

            sortPaths(group.rawPaths);

            sortPaths(group.jpegPaths);

            sortPaths(group.thumbnailPaths);

            // A single RAW owns the JPEGs and camera thumbnails in its filename group.
            if (group.rawPaths.size() == 1u) {

                PlannedImport planned { group.rawPaths.front(), { } };

                appendAll(planned.companionPaths, group.jpegPaths);

                appendAll(planned.companionPaths, group.thumbnailPaths);

                result.imports.push_back(std::move(planned));

                continue;
            }

            // JPEGs can stand alone. THM files need a matching RAW to be useful here.
            if (group.rawPaths.empty()) {

                for (const auto& jpegPath : group.jpegPaths) {
                    result.imports.push_back(PlannedImport { jpegPath, { } });
                }

                appendAll(result.ignoredPaths, group.thumbnailPaths);

                continue;
            }

            // More than one RAW makes companion ownership ambiguous for the whole group.
            appendAll(result.ambiguousPaths, group.rawPaths);

            appendAll(result.ambiguousPaths, group.jpegPaths);

            appendAll(result.ambiguousPaths, group.thumbnailPaths);
        }

        sortPaths(result.ignoredPaths);

        sortPaths(result.ambiguousPaths);

        return result;
    }

} // namespace afterimage

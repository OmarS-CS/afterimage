#include "import_file_placer.hpp"
#include "move_source_cleanup.hpp"

#include "catalog/catalog_repository.hpp"
#include "core/file_publication.hpp"

#include <algorithm>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace darkroom {

    namespace {

        std::filesystem::path normalizePath(const std::filesystem::path& path)
        {
            return std::filesystem::absolute(path).lexically_normal();
        }

    } // namespace

    struct PreparedImportFiles::PublishedFile final {
        PublishedFile(const ManagedImportRecoveryFile& file, const std::filesystem::path& staged)
            : path { file.destination }, recovery { file.destinationRecovery }, pin { staged }
        {
        }

        std::filesystem::path path;
        std::filesystem::path recovery;
        ImportFilePin pin;
    };

    PreparedImportFiles::PreparedImportFiles(
        std::filesystem::path primaryPath, std::vector<std::filesystem::path> companionPaths)
        : primaryPath_ { std::move(primaryPath) }, companionPaths_ { std::move(companionPaths) }
    {
    }

    PreparedImportFiles::~PreparedImportFiles() noexcept { cleanup(); }

    PreparedImportFiles::PreparedImportFiles(PreparedImportFiles&& other) noexcept
        : primaryPath_ { std::move(other.primaryPath_) },
          companionPaths_ { std::move(other.companionPaths_) },
          publishedFiles_ { std::move(other.publishedFiles_) },
          committed_ { std::exchange(other.committed_, true) }
    {
    }

    PreparedImportFiles& PreparedImportFiles::operator=(PreparedImportFiles&& other) noexcept
    {
        if (this == &other) {
            return *this;
        }

        cleanup();
        primaryPath_ = std::move(other.primaryPath_);
        companionPaths_ = std::move(other.companionPaths_);
        publishedFiles_ = std::move(other.publishedFiles_);
        committed_ = std::exchange(other.committed_, true);
        return *this;
    }

    const std::filesystem::path& PreparedImportFiles::primaryPath() const noexcept
    {
        return primaryPath_;
    }

    const std::vector<std::filesystem::path>& PreparedImportFiles::companionPaths() const noexcept
    {
        return companionPaths_;
    }

    bool PreparedImportFiles::destinationsIntact() const noexcept
    {
        return std::all_of(publishedFiles_.begin(), publishedFiles_.end(),
            [](const auto& file) { return file.pin.matchesPublication(file.path); });
    }

    void PreparedImportFiles::commit() noexcept { committed_ = true; }

    void PreparedImportFiles::cleanup() noexcept
    {
        if (committed_) {
            return;
        }

        for (auto entry = publishedFiles_.rbegin(); entry != publishedFiles_.rend(); ++entry) {
            entry->pin.rollbackPublication(entry->path, entry->recovery);
        }
        committed_ = true;
    }

    PreparedImportFiles ImportFilePlacer::prepare(const std::filesystem::path& primaryPath,
        const std::vector<std::filesystem::path>& companionPaths,
        const ImportStorageOptions& options, const ManagedImportRecoveryRecord* journal) const
    {
        auto primary = normalizePath(primaryPath);
        std::vector<std::filesystem::path> companions;
        companions.reserve(companionPaths.size());
        for (const auto& path : companionPaths) {
            companions.push_back(normalizePath(path));
        }

        if (options.mode == ImportStorageMode::LeaveInPlace) {
            return PreparedImportFiles { std::move(primary), std::move(companions) };
        }

        if (options.mode != ImportStorageMode::CopyIntoLibrary
            && options.mode != ImportStorageMode::MoveIntoLibrary) {
            throw std::invalid_argument("Unsupported import storage mode.");
        }

        if (!journal || journal->files.size() != companions.size() + 1u) {
            throw std::logic_error("Managed placement requires a matching recovery record.");
        }

        std::filesystem::create_directories(journal->stagingFile.parent_path().parent_path());

        std::vector<std::filesystem::path> destinationCompanions;
        destinationCompanions.reserve(companions.size());
        for (std::size_t index = 1; index < journal->files.size(); ++index) {
            destinationCompanions.push_back(journal->files[index].destination);
        }
        const ScopedStagedFile staging { journal->stagingFile };
        PreparedImportFiles prepared { journal->files.front().destination,
            std::move(destinationCompanions) };
        prepared.publishedFiles_.reserve(1u + companions.size());

        for (const auto& entry : journal->files) {
            if (!std::filesystem::copy_file(entry.source, staging.file())) {
                throw std::runtime_error("Failed to stage managed import file.");
            }
            // Reserve bookkeeping and pin the staged identity before exposing
            // the final name. A collision never records ownership of that name.
            auto& file = prepared.publishedFiles_.emplace_back(entry, staging.file());
            try {
                publishFileNoReplace(staging.file(), file.path);
            }
            catch (const std::filesystem::filesystem_error& error) {
                throw std::filesystem::filesystem_error { "Cannot publish managed import file",
                    staging.file(), file.path, error.code() };
            }
            file.pin.recordPublication();
        }
        return prepared;
    }

} // namespace darkroom

#include "application/library_session.hpp"
#include "core/file_publication.hpp"
#include "core/uuid.hpp"
#include "persistence/catalog_schema.hpp"
#include "persistence/sqlite_catalog_repository.hpp"

#include <stdexcept>
#include <system_error>
#include <utility>

namespace afterimage {

    namespace {

        std::filesystem::path catalogFilePath(const std::filesystem::path& path)
        {
            if (path.empty() || path.filename().empty()) {
                throw std::invalid_argument("A catalog file path is required.");
            }
            return std::filesystem::absolute(path).lexically_normal();
        }

    } // namespace

    std::unique_ptr<LibrarySession> LibrarySession::open(
        const std::filesystem::path& path, bool verifySearchIndex)
    {
        auto catalogPath = catalogFilePath(path);
        auto repository = std::make_unique<SqliteCatalogRepository>(catalogPath, verifySearchIndex);
        return std::unique_ptr<LibrarySession> { new LibrarySession {
            std::move(catalogPath), std::move(repository) } };
    }

    std::unique_ptr<LibrarySession> LibrarySession::create(const std::filesystem::path& path)
    {
        const auto catalogPath = catalogFilePath(path);
        const ScopedStagedFile staging { catalogPath.parent_path()
            / (".afterimage-catalog-" + Uuid::generate().toString()) / "catalog.db" };
        // Finish schema creation and close SQLite before publishing the catalog filename.
        {
            SqliteDatabase database { staging.file() };
            initializeCatalogSchema(database);
        }
        publishFileNoReplace(staging.file(), catalogPath);
        return open(catalogPath);
    }

} // namespace afterimage

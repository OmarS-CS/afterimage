#include "import_worker.hpp"
#include "application/library_session.hpp"

#include <exception>
#include <utility>

namespace afterimage::frontend {

    ImportWorker::ImportWorker(const LibrarySession& session, ImportBatchPlan plan,
        ImportStorageOptions storage, QObject* parent)
        : QThread { parent }, session_ { session }, plan_ { std::move(plan) },
          storage_ { std::move(storage) }
    {
    }

    std::size_t ImportWorker::completed() const noexcept
    {
        return completed_.load(std::memory_order_relaxed);
    }

    std::size_t ImportWorker::total() const noexcept { return plan_.imports.size(); }

    BatchImportResult ImportWorker::takeResult() noexcept { return std::move(result_); }

    const QString& ImportWorker::error() const noexcept { return error_; }

    void ImportWorker::run()
    {
        try {
            const BatchImportControl control { [this] { return isInterruptionRequested(); },
                [this](std::size_t count) { completed_.store(count, std::memory_order_relaxed); } };
            result_ = session_.importPlan(plan_, storage_, control);
        }
        catch (const std::exception& error) {
            error_ = QString::fromUtf8(error.what());
        }
    }

} // namespace afterimage::frontend

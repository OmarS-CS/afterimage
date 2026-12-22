#pragma once

#include "application/batch_import_service.hpp"

#include <QString>
#include <QThread>

#include <atomic>

namespace afterimage {
    class LibrarySession;
}

namespace afterimage::frontend {

    class ImportWorker final : public QThread {
    public:
        ImportWorker(const LibrarySession& session, ImportBatchPlan plan,
            ImportStorageOptions storage, QObject* parent);
        [[nodiscard]] std::size_t completed() const noexcept;
        [[nodiscard]] std::size_t total() const noexcept;
        // Read the outcome after the thread has finished.
        [[nodiscard]] BatchImportResult takeResult() noexcept;
        [[nodiscard]] const QString& error() const noexcept;

    private:
        void run() override;

        // The window keeps this session alive and pauses catalog access until the worker joins.
        const LibrarySession& session_;
        const ImportBatchPlan plan_;
        const ImportStorageOptions storage_;
        std::atomic<std::size_t> completed_ { 0 };
        BatchImportResult result_;
        QString error_;
    };

} // namespace afterimage::frontend

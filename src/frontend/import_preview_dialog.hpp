#pragma once

#include "application/import_file_placer.hpp"

#include <optional>

class QWidget;

namespace darkroom {

    struct ImportBatchPlan;
    struct BatchImportResult;

    namespace frontend {

        enum class ImportReview { Keep, Execute };
        [[nodiscard]] std::optional<ImportStorageOptions> reviewImportPlan(
            const ImportBatchPlan& plan, ImportReview review, QWidget* parent,
            const ImportStorageOptions& initialStorage = { });
        void showImportResults(const BatchImportResult& result, QWidget* parent);

    } // namespace frontend
} // namespace darkroom

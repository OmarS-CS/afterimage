#pragma once

#include "application/import_file_placer.hpp"

#include <optional>

class QWidget;

namespace darkroom {

    struct ImportBatchPlan;
    struct BatchImportResult;

    namespace frontend {

        struct ImportPlanDecision final {
            ImportStorageOptions storage;
            bool importNow;
        };

        [[nodiscard]] std::optional<ImportPlanDecision> reviewImportPlan(const ImportBatchPlan& plan,
            const ImportStorageOptions& initialStorage, bool allowKeep, QWidget* parent);
        void showImportResults(const BatchImportResult& result, QWidget* parent);

    } // namespace frontend
} // namespace darkroom

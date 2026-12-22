#include "import_preview_dialog.hpp"
#include "application/batch_import_service.hpp"
#include "qt_path.hpp"

#include <QCheckBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <map>

namespace afterimage::frontend {

    namespace {
        constexpr int keepPlanResult = QDialog::Accepted + 1;

        QTreeWidgetItem* addPath(
            QTreeWidgetItem* parent, const QString& role, const std::filesystem::path& path)
        {
            const auto text = displayPath(path);
            auto* item = new QTreeWidgetItem { parent, { role, text } };
            item->setToolTip(1, text);
            return item;
        }
    } // namespace

    std::optional<ImportPlanDecision> reviewImportPlan(const ImportBatchPlan& plan,
        const ImportStorageOptions& initialStorage, bool allowKeep, QWidget* parent)
    {
        const auto tr = [](const char* text) {
            return QCoreApplication::translate("ImportPreviewDialog", text);
        };
        QDialog dialog { parent };
        dialog.setObjectName(QStringLiteral("importPreviewDialog"));
        dialog.setWindowTitle(allowKeep ? tr("Import Preview") : tr("Review Import Plan"));
        dialog.resize(760, 420);
        auto* layout = new QVBoxLayout { &dialog };
        auto* message = new QLabel { plan.imports.empty()
                ? tr("No photos can be imported from this selection.")
                : tr("Review the file groups and choose Import to add them to the catalog. "
                     "Your originals stay where they are."),
            &dialog };
        message->setWordWrap(true);
        layout->addWidget(message);

        auto* tree = new QTreeWidget { &dialog };
        tree->setObjectName(QStringLiteral("importPreviewFiles"));
        tree->setAccessibleName(tr("Import plan files"));
        tree->setHeaderLabels({ tr("Role"), tr("Path"), tr("XMP association") });
        tree->setTextElideMode(Qt::ElideMiddle);
        tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        layout->addWidget(tree);
        const auto populate = [&](const ImportBatchPlan& displayed, ImportStorageMode mode) {
            tree->clear();
            if (!displayed.imports.empty()) {
                auto* planned = new QTreeWidgetItem { tree,
                    { tr("Planned photos (%1)").arg(displayed.imports.size()) } };
                for (const auto& photo : displayed.imports) {
                    auto* primary = addPath(planned, tr("Primary"), photo.primaryPath);
                    std::vector<QTreeWidgetItem*> images { primary };
                    for (const auto& path : photo.companionPaths)
                        images.push_back(addPath(primary, tr("Companion"), path));
                    auto sidecarIndex = images.size();
                    for (std::size_t i = 0; i < images.size(); ++i) {
                        auto* image = images[i];
                        if (photo.placement)
                            addPath(image, tr("Destination"), photo.placement->destinations[i]);
                        if (i >= photo.reviewedSources.size())
                            continue;
                        const auto& source = photo.reviewedSources[i];
                        const auto& sidecar = source.sidecar;
                        if (sidecar.status == SidecarStatus::Ready) {
                            auto* entry = addPath(image, source.sidecarRevision
                                    ? tr("Confirmed XMP sidecar") : tr("Confirmed XMP sidecar, unreadable"),
                                sidecar.path);
                            if (photo.placement)
                                addPath(entry, tr("Destination"), photo.placement->destinations[sidecarIndex++]);
                            for (const auto& candidate : sidecar.candidates) {
                                if (candidate != sidecar.path)
                                    addPath(entry, tr("Lower precedence, stays in place"), candidate);
                            }
                        } else if (sidecar.status == SidecarStatus::Ambiguous) {
                            auto* entry = addPath(image, tr("Ambiguous XMP sidecar"), sidecar.path);
                            for (const auto& candidate : sidecar.candidates)
                                addPath(entry, tr("Candidate sidecar"), candidate);
                            for (const auto& owner : sidecar.rawOwners)
                                addPath(entry, tr("Possible owner"), owner);
                            new QTreeWidgetItem(entry, { mode == ImportStorageMode::MoveIntoLibrary
                                ? tr("XMP stays in the source folder after the move")
                                : tr("XMP stays in the source folder") });
                        } else if (sidecar.status == SidecarStatus::Unavailable) {
                            image->setText(2, tr("Association unavailable"));
                        } else {
                            image->setText(2, tr("No sidecar"));
                        }
                    }
                }
            }
            if (!displayed.ignoredPaths.empty()) {
                auto* ignored = new QTreeWidgetItem { tree, { tr("Ignored files") } };
                for (const auto& path : displayed.ignoredPaths)
                    addPath(ignored, tr("Ignored"), path);
            }
            if (!displayed.ambiguousPaths.empty()) {
                auto* ambiguous = new QTreeWidgetItem { tree, { tr("Ambiguous groups") } };
                std::map<std::filesystem::path, QTreeWidgetItem*> groups;
                for (const auto& path : displayed.ambiguousPaths) {
                    auto key = path.parent_path() / path.stem();
                    auto& group = groups[key];
                    if (!group)
                        group = addPath(ambiguous, tr("Multiple RAW files"), key);
                    addPath(group, tr("Ambiguous"), path);
                }
            }
            if (!displayed.ambiguousSidecars.empty()) {
                auto* group = new QTreeWidgetItem { tree, { tr("Ambiguous XMP associations") } };
                for (const auto& sidecar : displayed.ambiguousSidecars) {
                    auto* entry = addPath(group, tr("XMP stays in place"), sidecar.path);
                    for (const auto& owner : sidecar.rawOwners)
                        addPath(entry, tr("Possible owner"), owner);
                }
            }
            tree->expandToDepth(2);
        };
        ImportBatchPlan displayed = plan;
        ImportStorageOptions storage;
        populate(displayed, ImportStorageMode::LeaveInPlace);

        auto* buttons = new QDialogButtonBox { QDialogButtonBox::Cancel, &dialog };
        auto* confirm = buttons->addButton(tr("Import"), QDialogButtonBox::AcceptRole);
        confirm->setObjectName(QStringLiteral("executeImportPlan"));
        confirm->setEnabled(!plan.imports.empty());
        QPushButton* keep = nullptr;
        if (allowKeep) {
            keep = buttons->addButton(tr("Keep for Later"), QDialogButtonBox::ActionRole);
            keep->setObjectName(QStringLiteral("keepImportPlan"));
            keep->setToolTip(tr("Reopen this plan from File > Review Import Plan."));
            keep->setEnabled(!plan.imports.empty());
            QObject::connect(keep, &QPushButton::clicked, &dialog,
                [&dialog] { dialog.done(keepPlanResult); });
        }
        QCheckBox* copy = nullptr;
        QLineEdit* destination = nullptr;
        QCheckBox* move = nullptr;
        if (!plan.imports.empty()) {
            copy = new QCheckBox { tr("&Copy files to a destination folder"), &dialog };
            copy->setObjectName(QStringLiteral("copyImportFiles"));
            copy->setChecked(initialStorage.mode == ImportStorageMode::CopyIntoLibrary);
            layout->addWidget(copy);
            move = new QCheckBox { tr("&Move files into a destination folder"), &dialog };
            move->setObjectName(QStringLiteral("moveImportFiles"));
            move->setChecked(initialStorage.mode == ImportStorageMode::MoveIntoLibrary);
            layout->addWidget(move);

            auto* row = new QWidget { &dialog };
            auto* fields = new QHBoxLayout { row };
            fields->setContentsMargins(0, 0, 0, 0);
            auto* label = new QLabel { tr("&Destination folder"), row };
            destination = new QLineEdit { displayPath(initialStorage.destinationDirectory), row };
            destination->setObjectName(QStringLiteral("importDestination"));
            destination->setPlaceholderText(tr("Absolute folder path"));
            label->setBuddy(destination);
            auto* browse = new QPushButton { tr("&Browse..."), row };
            fields->addWidget(label);
            fields->addWidget(destination, 1);
            fields->addWidget(browse);
            layout->addWidget(row);

            const auto updateConfirmation = [&, row] {
                const bool managed = copy->isChecked() || move->isChecked();
                row->setVisible(managed);
                bool valid = !managed || nativePath(destination->text()).is_absolute();
                storage = managed
                    ? ImportStorageOptions { move->isChecked() ? ImportStorageMode::MoveIntoLibrary
                                                              : ImportStorageMode::CopyIntoLibrary,
                        nativePath(destination->text()) }
                    : ImportStorageOptions { };
                try {
                    displayed = planImportPlacement(plan, valid ? storage : ImportStorageOptions { });
                    populate(displayed, storage.mode);
                    message->setText(move->isChecked()
                        ? tr("A managed move verifies copies and commits the catalog before attempting source removal.")
                        : tr("Review the file groups and destination paths before importing."));
                }
                catch (const std::exception& error) {
                    valid = false;
                    message->setText(QString::fromUtf8(error.what()));
                }
                confirm->setEnabled(valid);
                if (keep)
                    keep->setEnabled(valid);
            };
            QObject::connect(copy, &QCheckBox::toggled, &dialog, [&, updateConfirmation](bool checked) {
                if (checked)
                    move->setChecked(false);
                updateConfirmation();
            });
            QObject::connect(move, &QCheckBox::toggled, &dialog, [&, updateConfirmation](bool checked) {
                if (checked)
                    copy->setChecked(false);
                updateConfirmation();
            });
            QObject::connect(destination, &QLineEdit::textChanged, &dialog, updateConfirmation);
            QObject::connect(browse, &QPushButton::clicked, &dialog, [&dialog, destination, tr] {
                const auto folder = QFileDialog::getExistingDirectory(
                    &dialog, tr("Choose Import Destination"), destination->text());
                if (!folder.isEmpty()) {
                    destination->setText(folder);
                }
            });
            updateConfirmation();
        }
        buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        const auto result = dialog.exec();
        if ((result != QDialog::Accepted && result != keepPlanResult) || !confirm->isEnabled()) {
            return std::nullopt;
        }
        return ImportPlanDecision { std::move(storage), std::move(displayed),
            result == QDialog::Accepted };
    }

    void showImportResults(const BatchImportResult& result, QWidget* parent)
    {
        const auto tr
            = [](const char* text) { return QCoreApplication::translate("ImportResults", text); };
        const auto summary = tr("Imported %1\nDuplicates %2\nFailed %3\nNot processed %4\n"
                                "Ignored files %5\nAmbiguous files %6")
                                 .arg(result.imported.size())
                                 .arg(result.duplicates.size())
                                 .arg(result.failures.size())
                                 .arg(result.unprocessed.size())
                                 .arg(result.ignoredPaths.size())
                                 .arg(result.ambiguousPaths.size());
        QStringList details;
        for (const auto& entry : result.imported) {
            details << tr("Imported %1").arg(displayPath(entry.result.primaryPath));
            for (const auto& source : entry.plannedImport.reviewedSources) {
                if (source.sidecar.status == SidecarStatus::Ambiguous)
                    details << tr("Ambiguous XMP stayed in the source folder: %1")
                                   .arg(displayPath(source.sidecar.path));
            }
            for (const auto& warning : entry.result.sidecarCleanupFailures) {
                details << tr("Could not clean up XMP %1 for %2. %3")
                               .arg(displayPath(entry.result.sourceCleanupFailures[warning.sourceIndex]),
                                   displayPath(warning.owner), QString::fromUtf8(warning.reason));
            }
            for (std::size_t i = 0; i < entry.result.sourceCleanupFailures.size(); ++i) {
                const auto sidecar = std::any_of(entry.result.sidecarCleanupFailures.begin(),
                    entry.result.sidecarCleanupFailures.end(),
                    [&](const auto& warning) { return warning.sourceIndex == i; });
                if (!sidecar)
                    details << tr("Could not clean up source %1")
                                   .arg(displayPath(entry.result.sourceCleanupFailures[i]));
            }
        }
        for (const auto& entry : result.duplicates) {
            details << tr("Duplicate %1 (catalog photo %2)")
                           .arg(displayPath(entry.plannedImport.primaryPath),
                               QString::fromStdString(entry.existingPhotoId.toString()));
        }
        for (const auto& entry : result.failures) {
            details << tr("Failed %1\n%2")
                           .arg(displayPath(entry.plannedImport.primaryPath),
                               QString::fromUtf8(entry.message.c_str()));
        }
        for (const auto& entry : result.unprocessed) {
            details << tr("Not processed %1").arg(displayPath(entry.primaryPath));
        }
        for (const auto& path : result.ignoredPaths) {
            details << tr("Ignored %1").arg(displayPath(path));
        }
        for (const auto& path : result.ambiguousPaths) {
            details << tr("Ambiguous %1").arg(displayPath(path));
        }
        QMessageBox message { QMessageBox::Information, tr("Import Results"), summary,
            QMessageBox::Ok, parent };
        message.setObjectName(QStringLiteral("importResults"));
        message.setTextFormat(Qt::PlainText);
        message.setDetailedText(details.join(QLatin1Char('\n')));
        message.exec();
    }

} // namespace afterimage::frontend

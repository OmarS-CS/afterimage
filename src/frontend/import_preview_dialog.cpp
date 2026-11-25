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

#include <map>

namespace darkroom::frontend {

    namespace {
        QTreeWidgetItem* addPath(
            QTreeWidgetItem* parent, const QString& role, const std::filesystem::path& path)
        {
            const auto text = displayPath(path);
            auto* item = new QTreeWidgetItem { parent, { role, text } };
            item->setToolTip(1, text);
            return item;
        }
    } // namespace

    std::optional<ImportStorageOptions> reviewImportPlan(const ImportBatchPlan& plan,
        ImportReview review, QWidget* parent, const ImportStorageOptions& initialStorage)
    {
        const auto tr = [](const char* text) {
            return QCoreApplication::translate("ImportPreviewDialog", text);
        };
        QDialog dialog { parent };
        dialog.setObjectName(QStringLiteral("importPreviewDialog"));
        const bool keeping = review == ImportReview::Keep;
        dialog.setWindowTitle(keeping ? tr("Import Preview") : tr("Import Plan"));
        dialog.resize(760, 420);
        auto* layout = new QVBoxLayout { &dialog };
        auto* message = new QLabel { plan.imports.empty()
                ? tr("No photos can be imported from this selection.")
                : keeping
                ? tr("Keep the plan to review it again while this catalog is open.")
                : tr("The catalog can reference files where they are or store copies in a "
                     "folder you choose. Your originals stay where they are."),
            &dialog };
        message->setWordWrap(true);
        layout->addWidget(message);

        auto* tree = new QTreeWidget { &dialog };
        tree->setObjectName(QStringLiteral("importPreviewFiles"));
        tree->setAccessibleName(tr("Import plan files"));
        tree->setHeaderLabels({ tr("Role"), tr("Path") });
        tree->setTextElideMode(Qt::ElideMiddle);
        tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        layout->addWidget(tree);
        if (!plan.imports.empty()) {
            auto* planned = new QTreeWidgetItem { tree,
                { tr("Planned photos (%1)").arg(plan.imports.size()) } };
            for (const auto& photo : plan.imports) {
                auto* primary = addPath(planned, tr("Primary"), photo.primaryPath);
                for (const auto& path : photo.companionPaths) {
                    addPath(primary, tr("Companion"), path);
                }
            }
        }
        if (!plan.ignoredPaths.empty()) {
            auto* ignored = new QTreeWidgetItem { tree, { tr("Ignored files") } };
            for (const auto& path : plan.ignoredPaths) {
                addPath(ignored, tr("Ignored"), path);
            }
        }
        if (!plan.ambiguousPaths.empty()) {
            auto* ambiguous = new QTreeWidgetItem { tree, { tr("Ambiguous groups") } };
            std::map<std::filesystem::path, QTreeWidgetItem*> groups;
            for (const auto& path : plan.ambiguousPaths) {
                auto key = path.parent_path() / path.stem();
                auto& group = groups[key];
                if (!group) {
                    group = addPath(ambiguous, tr("Multiple RAW files"), key);
                }
                addPath(group, tr("Ambiguous"), path);
            }
        }
        tree->expandToDepth(1);

        auto* buttons = new QDialogButtonBox { QDialogButtonBox::Cancel, &dialog };
        auto* confirm = buttons->addButton(
            keeping ? tr("Keep Import Plan") : tr("Import"), QDialogButtonBox::AcceptRole);
        confirm->setObjectName(
            keeping ? QStringLiteral("keepImportPlan") : QStringLiteral("executeImportPlan"));
        confirm->setEnabled(!plan.imports.empty());
        QCheckBox* copy = nullptr;
        QLineEdit* destination = nullptr;
        if (!keeping && !plan.imports.empty()) {
            copy = new QCheckBox { tr("&Copy files to a destination folder"), &dialog };
            copy->setObjectName(QStringLiteral("copyImportFiles"));
            copy->setChecked(initialStorage.mode == ImportStorageMode::CopyIntoLibrary);
            layout->addWidget(copy);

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

            const auto updateConfirmation = [=] {
                row->setVisible(copy->isChecked());
                confirm->setEnabled(
                    !copy->isChecked() || nativePath(destination->text()).is_absolute());
            };
            QObject::connect(copy, &QCheckBox::toggled, &dialog, updateConfirmation);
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
        if (dialog.exec() != QDialog::Accepted || !confirm->isEnabled()) {
            return std::nullopt;
        }
        if (copy && copy->isChecked()) {
            return ImportStorageOptions { ImportStorageMode::CopyIntoLibrary,
                nativePath(destination->text()) };
        }
        return ImportStorageOptions { };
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
        QMessageBox message { QMessageBox::Information, tr("Import Results"), summary,
            QMessageBox::Ok, parent };
        message.setObjectName(QStringLiteral("importResults"));
        message.setTextFormat(Qt::PlainText);
        message.setDetailedText(details.join(QLatin1Char('\n')));
        message.exec();
    }

} // namespace darkroom::frontend

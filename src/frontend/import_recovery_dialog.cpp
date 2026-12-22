#include "import_recovery_dialog.hpp"
#include "application/library_session.hpp"
#include "qt_path.hpp"

#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <exception>

namespace afterimage::frontend {

    namespace {
        QString tr(const char* text)
        {
            return QCoreApplication::translate("ImportRecoveryDialog", text);
        }

        QString pathState(RecoveryPathState state)
        {
            switch (state) {
            case RecoveryPathState::Present:
                return tr("Present");
            case RecoveryPathState::Missing:
                return tr("Missing");
            case RecoveryPathState::Unavailable:
                return tr("Unavailable");
            case RecoveryPathState::NotApplicable:
                return { };
            }
            return { };
        }

        void addPath(QTreeWidgetItem* parent, const QString& role,
            const std::filesystem::path& path, RecoveryPathState state)
        {
            if (path.empty()) {
                return;
            }
            const auto text = displayPath(path);
            auto* item = new QTreeWidgetItem { parent, { role, pathState(state), text } };
            item->setToolTip(2, text);
        }
    } // namespace

    void showImportRecovery(const LibrarySession& session, QWidget* parent)
    {
        const auto reports = session.inspectImportRecovery();
        QDialog dialog { parent };
        dialog.setObjectName(QStringLiteral("importRecoveryDialog"));
        dialog.setWindowTitle(tr("Import Recovery"));
        dialog.resize(840, 440);

        auto* layout = new QVBoxLayout { &dialog };
        auto* message = new QLabel { &dialog };
        message->setWordWrap(true);
        layout->addWidget(message);

        auto* tree = new QTreeWidget { &dialog };
        tree->setObjectName(QStringLiteral("importRecoveryRecords"));
        tree->setAccessibleName(tr("Import recovery records and paths"));
        tree->setHeaderLabels({ tr("Import or file"), tr("Status"), tr("Path") });
        tree->setTextElideMode(Qt::ElideMiddle);
        tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
        layout->addWidget(tree, 1);

        for (const auto& report : reports) {
            const auto& record = report.record;
            const auto id = QString::fromStdString(record.photoId.toString());
            const auto name
                = record.files.empty() ? id : displayPath(record.files.front().source.filename());
            const auto title = (record.moveSources ? tr("Move %1") : tr("Copy %1")).arg(name);
            const auto status
                = record.catalogCommitted ? tr("Catalog committed") : tr("Catalog not committed");
            auto* group = new QTreeWidgetItem { tree, { title, status } };
            group->setData(0, Qt::UserRole, id);
            group->setToolTip(0, id);
            addPath(group, tr("Staging file"), record.stagingFile, report.stagingFile);
            for (std::size_t index = 0; index < record.files.size(); ++index) {
                const auto& file = record.files[index];
                const auto& state = report.files[index];
                addPath(group, tr("Source"), file.source, state.source);
                addPath(group, tr("Destination"), file.destination, state.destination);
                addPath(group, tr("Source recovery"), file.sourceRecovery, state.sourceRecovery);
                addPath(group, tr("Destination recovery"), file.destinationRecovery,
                    state.destinationRecovery);
            }
        }
        tree->expandToDepth(0);

        auto* buttons = new QDialogButtonBox { QDialogButtonBox::Close, &dialog };
        auto* acknowledge
            = buttons->addButton(tr("&Acknowledge Record..."), QDialogButtonBox::ActionRole);
        acknowledge->setObjectName(QStringLiteral("acknowledgeImportRecovery"));
        buttons->button(QDialogButtonBox::Close)->setDefault(true);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);

        const auto updateControls = [tree, acknowledge, message] {
            const bool empty = tree->topLevelItemCount() == 0;
            tree->setVisible(!empty);
            acknowledge->setEnabled(tree->currentItem() != nullptr);
            message->setText(empty ? tr("No import recovery records need review.")
                                   : tr("Review the recorded paths before acknowledging an import. "
                                        "A path marked Present may contain a different file."));
        };
        QObject::connect(tree, &QTreeWidget::currentItemChanged, &dialog, updateControls);
        QObject::connect(
            acknowledge, &QPushButton::clicked, &dialog, [&session, &dialog, tree, updateControls] {
                auto* group = tree->currentItem();
                if (!group) {
                    return;
                }
                if (group->parent()) {
                    group = group->parent();
                }
                const auto id
                    = PhotoId::parse(group->data(0, Qt::UserRole).toString().toStdString());
                QMessageBox confirmation { QMessageBox::Question, tr("Acknowledge Import Record"),
                    tr("Remove the recovery record for %1? This leaves all files and catalog "
                       "photos "
                       "in place. Stop managed imports in other windows for this catalog before "
                       "continuing.")
                        .arg(group->text(0)),
                    QMessageBox::Yes | QMessageBox::No, &dialog };
                confirmation.setObjectName(QStringLiteral("confirmImportRecovery"));
                confirmation.setTextFormat(Qt::PlainText);
                confirmation.button(QMessageBox::Yes)->setText(tr("Acknowledge"));
                confirmation.button(QMessageBox::No)->setText(tr("Cancel"));
                confirmation.setDefaultButton(QMessageBox::No);
                if (confirmation.exec() != QMessageBox::Yes) {
                    return;
                }
                try {
                    session.acknowledgeImportRecovery(id.value());
                }
                catch (const std::exception& error) {
                    QMessageBox warning { QMessageBox::Warning,
                        tr("Could not acknowledge import record"), QString::fromUtf8(error.what()),
                        QMessageBox::Ok, &dialog };
                    warning.setTextFormat(Qt::PlainText);
                    warning.exec();
                    return;
                }
                delete group;
                updateControls();
            });
        tree->setCurrentItem(tree->topLevelItem(0));
        updateControls();
        dialog.exec();
    }

} // namespace afterimage::frontend

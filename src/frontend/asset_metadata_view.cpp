#include "asset_metadata_view.hpp"
#include "application/asset_metadata_discovery.hpp"
#include "application/library_session.hpp"
#include "application/xmp_sidecar_discovery.hpp"
#include "core/photo_file_type.hpp"
#include "qt_path.hpp"

#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QStringList>
#include <QThread>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <array>
#include <memory>

namespace afterimage::frontend {
    AssetMetadataView::AssetMetadataView(QWidget* parent, std::function<void()> discoveryFinished)
        : QWidget(parent), status_(new QLabel(this)), values_(new QTreeWidget(this)),
          retryButton_(new QPushButton(tr("Refresh metadata"), this)),
          discoveryFinished_(std::move(discoveryFinished))
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        status_->setTextFormat(Qt::PlainText);
        status_->setWordWrap(true);
        status_->setObjectName(QStringLiteral("assetMetadataStatus"));
        layout->addWidget(status_);
        values_->setObjectName(QStringLiteral("assetMetadataValues"));
        values_->setAccessibleName(tr("Embedded asset metadata"));
        values_->setHeaderLabels({ tr("Metadata"), tr("Value") });
        values_->setRootIsDecorated(false);
        values_->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
        values_->setMaximumHeight(174);
        values_->hide();
        layout->addWidget(values_);
        retryButton_->setObjectName(QStringLiteral("refreshAssetMetadata"));
        retryButton_->hide();
        layout->addWidget(retryButton_, 0, Qt::AlignLeft);
        connect(retryButton_, &QPushButton::clicked, this, [this] { start(true); });
        hide();
    }

    AssetMetadataView::~AssetMetadataView()
    {
        if (active_) {
            active_->requestInterruption();
            active_->wait();
        }
    }

    void AssetMetadataView::showAsset(std::filesystem::path catalog, std::optional<Asset> asset,
        bool discover, std::optional<DiscoveredMetadata> cached, bool resolvePhoto,
        std::optional<Asset> companion)
    {
        catalog_ = std::move(catalog);
        asset_ = std::move(asset);
        companion_ = std::move(companion);
        resolvePhoto_ = resolvePhoto;
        discover_ = discover;
        cached_ = std::move(cached);
        start();
    }

    void AssetMetadataView::pauseDiscovery(bool paused)
    {
        paused_ = paused;
        if (paused_) {
            pending_ = false;
            retryButton_->hide();
            if (active_)
                active_->requestInterruption();
        }
    }

    void AssetMetadataView::start(bool retry)
    {
        values_->clear();
        values_->hide();
        retryButton_->hide();
        if (active_ && !paused_) {
            active_->requestInterruption();
            pending_ = true;
            retry_ = retry;
        }
        const auto kind = asset_ ? classifyPhotoFile(asset_->path()) : PhotoFileType::Other;
        if (kind != PhotoFileType::Jpeg && kind != PhotoFileType::Raw) {
            hide();
            return;
        }
        show();
        if (paused_ || (!discover_ && !retry)) {
            if (cached_) {
                showResult(*cached_);
                if (paused_)
                    retryButton_->hide();
                if (cached_->status == MetadataStatus::Ready)
                    status_->setText(
                        tr("Saved metadata for %1").arg(displayPath(asset_->path().filename())));
            }
            else {
                status_->setText(paused_
                        ? tr("Batch metadata discovery is running.")
                        : tr("Use Refresh metadata to discover this photo’s metadata."));
                retryButton_->setVisible(!paused_);
            }
            return;
        }
        status_->setText(
            tr("Discovering metadata for %1…").arg(displayPath(asset_->path().filename())));
        if (active_)
            return;
        const auto result = std::make_shared<DiscoveredMetadata>(
            DiscoveredMetadata { MetadataStatus::Unavailable, { } });
        auto* worker = QThread::create([catalog = catalog_, asset = *asset_, companion = companion_,
                                           resolvePhoto = resolvePhoto_, result, retry] {
            try {
                const auto cancelled
                    = [] { return QThread::currentThread()->isInterruptionRequested(); };
                *result = discoverAssetMetadata(catalog, asset, retry, cancelled);
                if (resolvePhoto && companion && !cancelled())
                    (void)discoverAssetMetadata(catalog, *companion, retry, cancelled);
                if (cancelled())
                    return;
                auto session = LibrarySession::open(catalog, false);
                discoverXmpSidecar(*session, asset, retry, cancelled);
                if (!cancelled())
                    *result
                        = resolveAssetDetails(*session, asset, resolvePhoto, std::move(*result));
            }
            catch (const std::exception&) {
                // A source or catalog failure is local to the metadata view.
            }
        });
        worker->setParent(this);
        active_ = worker;
        connect(worker, &QThread::finished, this, [this, worker, result] {
            worker->wait();
            worker->deleteLater();
            active_ = nullptr;
            if (paused_) {
                discoveryFinished_();
            }
            else if (pending_) {
                pending_ = false;
                start(retry_);
            }
            else {
                showResult(*result);
                discoveryFinished_();
            }
        });
        worker->start();
    }

    void AssetMetadataView::showResult(const DiscoveredMetadata& result)
    {
        if (!asset_)
            return;
        const std::array<QString, 22> labels { { tr("Captured"), tr("Camera make"),
            tr("Camera model"), tr("Lens make"), tr("Lens model"), tr("Exposure"), tr("Aperture"),
            tr("ISO"), tr("Focal length"), tr("Exposure compensation"), tr("Flash"), tr("Title"),
            tr("Caption"), tr("Creator"), tr("Copyright"), tr("Embedded rating"), tr("Label"),
            tr("Keywords"), tr("Hierarchical keywords"), tr("Latitude"), tr("Longitude"),
            tr("Altitude") } };
        std::array<QString, 22> displayed;
        std::array<bool, 22> fromSidecar { }, sidecarConflict { };
        for (const auto& item : result.values) {
            const auto field = static_cast<std::size_t>(item.field);
            if (field >= displayed.size())
                continue;
            auto text = QString::fromUtf8(item.value.data(), static_cast<int>(item.value.size()));
            if (item.winner.location == MetadataLocation::Sidecar) {
                fromSidecar[field] = true;
                sidecarConflict[field] |= item.conflict;
                if (item.value.empty())
                    text = tr("(empty)");
            }
            const auto rationalDecimal = [&] {
                const auto slash = text.indexOf(QLatin1Char('/'));
                if (slash >= 0 && text.mid(slash + 1).toDouble() != 0) {
                    return QString::number(
                        text.left(slash).toDouble() / text.mid(slash + 1).toDouble());
                }
                return text;
            };
            switch (item.field) {
            case MetadataField::Captured:
                if (text.size() > 10 && !text.endsWith(QLatin1Char('Z'))
                    && !text.mid(19).contains(QLatin1Char('+'))
                    && !text.mid(19).contains(QLatin1Char('-')))
                    text += tr(" (timezone unknown)");
                text.replace(QLatin1Char('T'), QLatin1Char(' '));
                break;
            case MetadataField::ExposureTime:
                if (rationalDecimal().toDouble() >= 1)
                    text = rationalDecimal();
                text = tr("%1 s").arg(text);
                break;
            case MetadataField::Aperture:
                text = tr("f/%1").arg(rationalDecimal());
                break;
            case MetadataField::Iso: {
                const auto kind = static_cast<int>(item.sensitivityKind);
                if (!kind)
                    break;
                QStringList measures;
                if (kind & static_cast<int>(SensitivityKind::StandardOutput))
                    measures << tr("SOS");
                if (kind & static_cast<int>(SensitivityKind::RecommendedExposure))
                    measures << tr("REI");
                if (kind & static_cast<int>(SensitivityKind::IsoSpeed))
                    measures << tr("ISO Speed");
                text = tr("%1 (%2)").arg(text, measures.join(QStringLiteral(", ")));
                break;
            }
            case MetadataField::FocalLength:
                text = tr("%1 mm").arg(rationalDecimal());
                break;
            case MetadataField::ExposureCompensation:
                text = tr("%1 EV").arg(rationalDecimal());
                break;
            case MetadataField::Altitude:
                text = tr("%1 m").arg(text);
                break;
            case MetadataField::Flash:
                text = text == QLatin1String("1") ? tr("Fired") : tr("Did not fire");
                break;
            default:
                break;
            }
            if (!displayed[field].isEmpty())
                displayed[field] += QStringLiteral(", ");
            displayed[field] += text;
        }
        if (result.lens) {
            auto& model = displayed[static_cast<std::size_t>(MetadataField::LensModel)];
            const auto identity = result.lens->identity;
            const auto known = identity == LensIdentity::Standard
                || identity == LensIdentity::MakerNote || identity == LensIdentity::QualifiedId;
            if (!known) {
                const auto status = identity == LensIdentity::Ambiguous ? tr("Ambiguous")
                    : identity == LensIdentity::UnqualifiedId ? tr("Unknown (unqualified lens ID)")
                                                              : tr("Unknown");
                if (model.isEmpty())
                    model = status;
                else {
                    if (resolvePhoto_)
                        model += tr(" (JPEG companion)");
                    new QTreeWidgetItem(values_, { tr("RAW lens identity"), status });
                }
            }
            if (result.lens->malformed)
                new QTreeWidgetItem(
                    values_, { tr("RAW lens metadata"), tr("Some data could not be read") });
        }
        for (std::size_t i = 0; i < labels.size(); ++i) {
            if (!displayed[i].isEmpty()) {
                auto* row = new QTreeWidgetItem(values_, { labels[i], displayed[i] });
                auto tooltip = displayed[i].toHtmlEscaped();
                if (fromSidecar[i]) {
                    tooltip += QStringLiteral("<br>")
                        + (sidecarConflict[i] ? tr("XMP sidecar differs from embedded metadata")
                                              : tr("Source: XMP sidecar"))
                              .toHtmlEscaped();
                }
                row->setToolTip(1, tooltip);
            }
        }
        if (result.sidecarStatus) {
            QString sidecar;
            switch (*result.sidecarStatus) {
            case SidecarStatus::Ready:
                sidecar = tr("Read successfully");
                break;
            case SidecarStatus::Missing:
                sidecar = tr("Previously observed sidecar is missing");
                break;
            case SidecarStatus::Malformed:
                sidecar = tr("Malformed sidecar. Showing embedded metadata.");
                break;
            case SidecarStatus::Unavailable:
                sidecar = tr("Sidecar could not be read. Showing embedded metadata.");
                break;
            case SidecarStatus::Ambiguous:
                sidecar = tr("Ambiguous sidecar association. Showing embedded metadata.");
                break;
            }
            new QTreeWidgetItem(values_, { tr("XMP sidecar"), sidecar });
        }
        values_->setVisible(values_->topLevelItemCount() != 0);
        const auto name = displayPath(asset_->path().filename());
        switch (result.status) {
        case MetadataStatus::Ready:
            status_->setText((resolvePhoto_ ? tr("Resolved capture metadata for %1")
                                            : tr("Embedded metadata for %1"))
                    .arg(name));
            break;
        case MetadataStatus::Absent:
            status_->setText(tr("No supported embedded metadata in %1.").arg(name));
            break;
        case MetadataStatus::Malformed:
            status_->setText(tr("Some metadata in %1 could not be read.").arg(name));
            break;
        case MetadataStatus::Unavailable:
            status_->setText(tr("Metadata for %1 is unavailable.").arg(name));
            break;
        case MetadataStatus::Unsupported:
            status_->setText(tr("Metadata discovery is unavailable for %1.").arg(name));
            break;
        }
        if (result.captureSettingsMalformed)
            status_->setText(
                status_->text() + tr("\nSome RAW capture settings could not be read."));
        retryButton_->show();
    }
}

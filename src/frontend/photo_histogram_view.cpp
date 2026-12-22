#include "photo_histogram_view.hpp"

#include <QPainter>
#include <QPainterPath>

#include <algorithm>

namespace afterimage::frontend {

    PhotoHistogramView::PhotoHistogramView(QWidget* parent)
        : QWidget { parent }
    {
        setObjectName(QStringLiteral("photoHistogram"));
        setAccessibleName(tr("Linear RGB histogram"));
        setToolTip(tr("Linear RGB histogram of the preview. Red, green, and blue channels."));
        setFixedHeight(72);
        hide();
    }

    void PhotoHistogramView::showHistogram(const imaging::RgbHistogram& histogram)
    {
        histogram_ = histogram;
        setVisible(histogram.totalPixels != 0);
        update();
    }

    const imaging::RgbHistogram& PhotoHistogramView::histogram() const noexcept
    {
        return histogram_;
    }

    void PhotoHistogramView::paintEvent(QPaintEvent*)
    {
        QPainter painter { this };
        painter.fillRect(rect(), Qt::black);
        const auto& red = histogram_.red.bins;
        const auto& green = histogram_.green.bins;
        const auto& blue = histogram_.blue.bins;
        const auto peak = std::max({ *std::max_element(red.begin(), red.end()),
            *std::max_element(green.begin(), green.end()),
            *std::max_element(blue.begin(), blue.end()) });
        if (peak != 0) {
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setCompositionMode(QPainter::CompositionMode_Plus);
            const auto drawChannel = [&](const auto& bins, QColor color) {
                QPainterPath path;
                path.moveTo(0, height() - 1);
                for (std::size_t i = 0; i < bins.size(); ++i) {
                    const auto left = static_cast<qreal>(i) * width() / bins.size();
                    const auto right = static_cast<qreal>(i + 1) * width() / bins.size();
                    const auto y = height() - 1
                        - (height() - 2) * static_cast<qreal>(bins[i]) / static_cast<qreal>(peak);
                    path.lineTo(left, y);
                    path.lineTo(right, y);
                }
                path.lineTo(width(), height() - 1);
                path.closeSubpath();
                painter.fillPath(path, color);
            };
            drawChannel(red, QColor { 220, 32, 32 });
            drawChannel(green, QColor { 32, 220, 32 });
            drawChannel(blue, QColor { 32, 64, 220 });
        }
        const auto nonFinite = histogram_.red.nonFinite + histogram_.green.nonFinite
            + histogram_.blue.nonFinite;
        if (nonFinite != 0) {
            painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
            painter.setPen(Qt::white);
            painter.drawText(rect().adjusted(4, 4, -4, -4), Qt::AlignTop | Qt::AlignLeft,
                tr("Non-finite samples: %1").arg(static_cast<qulonglong>(nonFinite)));
        }
    }

} // namespace afterimage::frontend

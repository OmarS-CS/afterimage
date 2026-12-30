#pragma once
#include "../imaging/noise_reference.hpp"
#include "imaging/noise_reduction.hpp"
#include <cstring>
#include "../imaging/sharpening_candidate.hpp"
#include "imaging/color_management.hpp"
#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QImage>
#include <QColorSpace>
#include <QLabel>
#include <QPixmap>
#include <iostream>

namespace afterimage::qualification {
    // Small test-only area accumulator; all retained RGB is display-sized.
    class NoiseStudyArea final {
    public:
        explicit NoiseStudyArea(QSize full, int edge = 320) : full_(full), target_(full)
        {
            if (std::max(full.width(), full.height()) > edge)
                target_ = full.scaled(edge, edge, Qt::KeepAspectRatio).expandedTo({ 1, 1 });
            sums_.resize(std::size_t(target_.width()) * target_.height());
            horizontal_.resize(target_.width());
        }
        void add(int y, const LinearRgb* input)
        {
            std::fill(horizontal_.begin(), horizontal_.end(), std::array<double, 3> {});
            const int w = full_.width(), tw = target_.width(), h = full_.height(),
                      th = target_.height();
            for (int x = 0; x < w; ++x) {
                int pos = x * tw, end = (x + 1) * tw;
                const std::array<float, 3> p { input[x].red, input[x].green, input[x].blue };
                while (pos < end) {
                    const int tx = pos / w, boundary = std::min(end, (tx + 1) * w);
                    const double fraction = double(boundary - pos) / w;
                    for (int c = 0; c < 3; ++c)
                        horizontal_[tx][c] += fraction * p[c];
                    pos = boundary;
                }
            }
            int pos = y * th, end = (y + 1) * th;
            while (pos < end) {
                const int ty = pos / h, boundary = std::min(end, (ty + 1) * h);
                const double fraction = double(boundary - pos) / h;
                for (int x = 0; x < tw; ++x)
                    for (int c = 0; c < 3; ++c)
                        sums_[std::size_t(ty) * tw + x][c] += fraction * horizontal_[x][c];
                pos = boundary;
            }
        }
        QSize size() const { return target_; }
        std::size_t scratchBytes() const noexcept { return (sums_.capacity()+horizontal_.capacity())*sizeof(std::array<double,3>); }
        std::vector<LinearRgb> pixels() const
        {
            std::vector<LinearRgb> result(sums_.size());
            for (std::size_t i = 0; i < result.size(); ++i)
                result[i] = { float(sums_[i][0]), float(sums_[i][1]), float(sums_[i][2]) };
            return result;
        }

    private:
        QSize full_, target_;
        std::vector<std::array<double, 3>> sums_, horizontal_;
    };
    inline QImage noiseStudyImage(std::vector<LinearRgb> pixels, QSize size)
    {
        auto transform = imaging::IccTransform::create(
            imaging::workingRommProfile(), imaging::canonicalSrgbProfile(), true);
        if (!transform || !transform->apply(pixels.data(), pixels.size()))
            throw std::runtime_error("Noise study ICC failed.");
        QImage image(size, QImage::Format_RGB888);
        if (image.isNull())
            throw std::runtime_error("Noise study image allocation failed.");
        for (int y = 0; y < size.height(); ++y) {
            auto* row = image.scanLine(y);
            for (int x = 0; x < size.width(); ++x) {
                auto p = pixels[std::size_t(y) * size.width() + x];
                for (float c : { p.red, p.green, p.blue })
                    *row++
                        = static_cast<unsigned char>(std::lround(std::clamp(c, 0.f, 1.f) * 255.f));
            }
        }
        image.setColorSpace(QColorSpace(QColorSpace::SRgb));
        return image;
    }
    inline void noiseStudyDifference(
        const QImage& reference, const QImage& candidate, const char* label)
    {
        if (reference.size() != candidate.size())
            throw std::runtime_error("Noise draft geometry mismatch.");
        double sum = 0;
        int max = 0;
        std::array<std::uint64_t, 256> counts {};
        for (int y = 0; y < reference.height(); ++y)
            for (int x = 0; x < reference.width() * 3; ++x) {
                const int d
                    = std::abs(int(reference.constScanLine(y)[x]) - candidate.constScanLine(y)[x]);
                sum += d;
                max = std::max(max, d);
                ++counts[d];
            }
        const auto count = std::uint64_t(reference.width()) * reference.height() * 3;
        std::uint64_t cumulative = 0;
        int p99 = 0;
        for (; p99 < 255; ++p99) {
            cumulative += counts[p99];
            if (cumulative * 100 >= count * 99)
                break;
        }
        std::cout << label << " meanCodeError=" << sum / count << " p99CodeError=" << p99
                  << " maxCodeError=" << max << '\n';
    }
    inline std::vector<LinearRgb> noiseStudyCrop(
        const std::vector<LinearRgb>& input, int width, QRect region)
    {
        std::vector<LinearRgb> output(std::size_t(region.width()) * region.height());
        for (int y = 0; y < region.height(); ++y)
            std::copy_n(input.data() + std::size_t(y + region.top()) * width + region.left(),
                region.width(), output.data() + std::size_t(y) * region.width());
        return output;
    }
    struct NoiseStudyResult {
        std::size_t scratch = 0;
        double totalMs = 0, readerMs = 0, sinkMs = 0;
    };
    template <typename Reader, typename Sink>
    NoiseStudyResult noiseStudyRun(QSize size, NoiseSettings settings, bool sharpen, Reader&& read,
        Sink&& store, afterimage::Sharpening sharp = afterimage::Sharpening(100, 10, 3),
        bool runningVertical = true)
    {
        NoiseStudyResult result;
        QElapsedTimer clock, stage;
        clock.start();
        auto reader = [&](int y, LinearRgb* dst, std::size_t count) {
            stage.start();
            read(y, dst, count);
            result.readerMs += stage.nsecsElapsed() / 1e6;
            return true;
        };
        auto cancel = []() { return false; };
        GuidedNoiseRows<decltype(reader), decltype(cancel)> guided(
            size.width(), size.height(), settings, reader, cancel, runningVertical);
        result.scratch = guided.scratchBytes();
        const auto sink = [&](int y, const LinearRgb* pixels, std::size_t count) {
            stage.start();
            store(y, pixels, count);
            result.sinkMs += stage.nsecsElapsed() / 1e6;
        };
        if (sharpen) {
            const auto stats = sharpenRows(
                size.width(), size.height(),
                { sharp.amount(), sharp.radiusTenths(), sharp.thresholdThousandths(),
                    SharpenHalo::SoftFivePercent },
                [&](int y, LinearRgb* dst, std::size_t count) {
                    if (!guided.read(y, dst, count))
                        throw std::runtime_error("Noise combined reader cancelled unexpectedly.");
                },
                [&](int y, const LinearRgb*, const LinearRgb* pixels, std::size_t count) {
                    sink(y, pixels, count);
                },
                cancel);
            if (!stats.complete)
                throw std::runtime_error("Noise combined stream incomplete.");
            result.scratch += stats.scratchBytes;
        }
        else {
            std::vector<LinearRgb> row(size.width());
            result.scratch += row.capacity() * sizeof(LinearRgb);
            for (int y = 0; y < size.height(); ++y) {
                if (!guided.read(y, row.data(), row.size()))
                    throw std::runtime_error("Noise stream incomplete.");
                sink(y, row.data(), row.size());
            }
        }
        result.totalMs = clock.nsecsElapsed() / 1e6;
        return result;
    }
    inline void noiseStudyReport(const char* label, NoiseStudyResult stats)
    {
        std::cout << label << " totalMs=" << stats.totalMs << " readerMs=" << stats.readerMs
                  << " sinkMs=" << stats.sinkMs
                  << " operatorMs=" << stats.totalMs - stats.readerMs - stats.sinkMs
                  << " scratchBytes=" << stats.scratch << '\n';
    }

    // Render a fixed central native crop in four states. The comparison
    // panels use one verified source and one pre-spatial composition.
    template <typename Read, typename Memory>
    void noiseProductionPhoto(QSize size, Read&& read, Memory&& memory, const QDir& output)
    {
        const int width = size.width(), height = size.height();
        const int w = std::min(384, width), h = std::min(256, height);
        const int left = (width - w) / 2, top = (height - h) / 2;
        const NoiseReduction moderate(50, 75, 2);
        const Sharpening sharp(100, 10, 3);
        const auto plan = [&](NoiseReduction noise, Sharpening sharpen) {
            return imaging::spatialPlan(width, height, left, top, w, h, noise, sharpen);
        };
        const auto saved = plan(NoiseReduction(100, 100, 4), sharp).upstream;
        std::vector<LinearRgb> source(std::size_t(saved.width) * saved.height), row(width);
        for (int y = 0; y < saved.height; ++y) {
            read(saved.y + y, row.data(), row.size());
            std::copy_n(row.data() + saved.x, saved.width,
                source.data() + std::size_t(y) * saved.width);
        }
        const auto region = [&](NoiseReduction noise, Sharpening sharpen) {
            const auto request = plan(noise, sharpen);
            const auto b = request.upstream;
            if (b.x < saved.x || b.y < saved.y || b.x + b.width > saved.x + saved.width
                || b.y + b.height > saved.y + saved.height)
                throw std::runtime_error("Study support mismatch.");
            std::vector<LinearRgb> pixels(std::size_t(w) * h);
            QElapsedTimer timer;
            timer.start();
            const bool ok = imaging::spatialCompositionRows(request, noise, sharpen,
                [&](int y, LinearRgb* dst, std::size_t n) {
                    const auto offset = std::size_t(y + b.y - saved.y) * saved.width + b.x - saved.x;
                    std::copy_n(source.data() + offset, n, dst);
                },
                [&](int y, const LinearRgb*, const LinearRgb* p, std::size_t n) {
                    std::copy_n(p, n, pixels.data() + std::size_t(y) * w);
                },
                [] { return false; });
            if (!ok)
                throw std::runtime_error("Incomplete regional study.");
            std::cout << "Production patch L=" << noise.luminance() << " C=" << noise.chrominance()
                      << " r=" << noise.radius() << " sharp=" << sharpen.amount()
                      << " ms=" << timer.nsecsElapsed() / 1e6
                      << " allowance=" << imaging::spatialScratchBytes(request, noise, sharpen)
                      << '\n';
            return pixels;
        };
        const auto original = region(NoiseReduction {}, Sharpening {});
        const auto filtered = region(moderate, Sharpening {});
        const auto sharpened = region(NoiseReduction {}, sharp);
        const auto combined = region(moderate, sharp);
        const auto strong = region(NoiseReduction(100, 100, 4), Sharpening {});
        const auto verify = [&](NoiseSettings settings, const std::vector<LinearRgb>& actual) {
            const auto ref = noiseReference(source, saved.width, saved.height, settings,
                NoiseMethod::Guided);
            double maxError = 0;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    const auto a = actual[y * w + x];
                    const auto b = ref[std::size_t(y + top - saved.y) * saved.width
                        + x + left - saved.x];
                    for (const auto& channel : { std::pair<float, float> { a.red, b.red },
                             { a.green, b.green }, { a.blue, b.blue } }) {
                        const auto error = std::abs(double(channel.first) - channel.second);
                        maxError = std::max(maxError, error);
                        if (error > 3e-6 * std::max(1., std::abs(double(channel.second))))
                            throw std::runtime_error("Production guided oracle mismatch.");
                    }
                }
            std::cout << "Production guided L=" << settings.luminance
                      << " oracleMaxError=" << maxError << '\n';
        };
        verify({ 50, 75, 2 }, filtered);
        verify({ 100, 100, 4 }, strong);

        // Compare the actual full native traversal before encoding. Keep no
        // second full-frame output. A one-bit working mismatch is a failure.
        memory("Before full production combined");
        QElapsedTimer timer;
        timer.start();
        int checked = 0;
        const bool complete = imaging::spatialCompositionRows(width, height, moderate, sharp, read,
            [&](int y, const LinearRgb*, const LinearRgb* p, std::size_t) {
                if (y < top || y >= top + h)
                    return;
                if (std::memcmp(p + left, combined.data() + std::size_t(y - top) * w,
                        std::size_t(w) * sizeof(LinearRgb)))
                    throw std::runtime_error("Regional and full working pixels differ.");
                ++checked;
            },
            [] { return false; });
        if (!complete || checked != h)
            throw std::runtime_error("Incomplete production comparison.");
        std::cout << "Exact full/region pixels=" << w * h << " fullMs=" << timer.nsecsElapsed() / 1e6
                  << " fullAllowance=" << imaging::spatialScratchBytes(width, height, moderate, sharp)
                  << '\n';
        memory("After full production combined");

        // Adjacent-pixel RMS measures all local detail, including texture,
        // subject contrast and grain. It does not isolate sensor noise.
        QImage panels(4 * w, h, QImage::Format_RGB888);
        if (panels.isNull())
            throw std::runtime_error("Comparison allocation failed.");
        panels.setColorSpace(QColorSpace(QColorSpace::SRgb));
        const auto save = [&](const std::vector<LinearRgb>& pixels, const char* name, int slot) {
            double deltaY = 0, deltaC = 0;
            for (int y = 0; y < h; ++y)
                for (int x = 1; x < w; ++x) {
                    const auto a = noiseDecompose(pixels[y * w + x]);
                    const auto b = noiseDecompose(pixels[y * w + x - 1]);
                    deltaY += (a.y - b.y) * (a.y - b.y);
                    deltaC += noiseChromaSquared(a.u - b.u, a.v - b.v) / 3;
                }
            const auto n = std::max(1, h * (w - 1));
            std::cout << name << " pairRMS_Y=" << std::sqrt(deltaY / n)
                      << " pairRMS_C=" << std::sqrt(deltaC / n) << '\n';
            const auto image = noiseStudyImage(pixels, { w, h });
            if (!image.save(output.filePath(QString::fromLatin1(name) + ".png")))
                throw std::runtime_error("Cannot save comparison.");
            if (slot >= 0)
                for (int y = 0; y < h; ++y)
                    std::copy_n(image.constScanLine(y), w * 3, panels.scanLine(y) + slot * w * 3);
        };
        save(original, "mOff", 0);
        save(filtered, "mNoise", 1);
        save(sharpened, "mSharpen", 2);
        save(combined, "mBoth", 3);
        save(strong, "strong", -1);
        if (!panels.save(output.filePath("four.png")))
            throw std::runtime_error("Cannot save comparison panels.");
    }

    template <typename Read, typename Memory>
    void noiseStudyPhoto(QSize size, Read&& read, Memory&& memory, const QDir& output)
    {
        const NoiseSettings moderate { 50, 75, 2, .02, .03 }, strong { 100, 100, 4, .04, .06 };
        const QSize roiSize(std::min(384, size.width()), std::min(256, size.height()));
        const QRect roi(
            QPoint((size.width() - roiSize.width()) / 2, (size.height() - roiSize.height()) / 2),
            roiSize);
        const QRect domain(QPoint {}, size),
            patch = roi.adjusted(-12, -12, 12, 12).intersected(domain);
        std::vector<LinearRgb> input(std::size_t(patch.width()) * patch.height()),
            fullRow(size.width());
        for (int y = 0; y < patch.height(); ++y) {
            read(y + patch.top(), fullRow.data(), fullRow.size());
            std::copy_n(fullRow.data() + patch.left(), patch.width(),
                input.data() + std::size_t(y) * patch.width());
        }
        const QRect local(roi.topLeft() - patch.topLeft(), roi.size());
        const auto save = [&](const QImage& image, const QString& filename) {
            if (!image.save(output.filePath(filename)))
                throw std::runtime_error("Could not save noise study PNG.");
        };
        save(noiseStudyImage(noiseStudyCrop(input, patch.width(), local), roi.size()),
            "original.png");
        for (auto settings : { moderate, strong })
            for (auto method :
                { NoiseMethod::Gaussian, NoiseMethod::JointBilateral, NoiseMethod::Guided }) {
                QElapsedTimer referenceTimer;
                referenceTimer.start();
                const auto reference
                    = noiseReference(input, patch.width(), patch.height(), settings, method);
                std::cout << "Patch reference method=" << int(method)
                          << " strength=" << settings.luminance
                          << " ms=" << referenceTimer.nsecsElapsed() / 1e6 << '\n';
                if (method == NoiseMethod::Guided && settings.luminance == 100) {
                    double maximum = 0;
                    auto stats = noiseStudyRun(
                        patch.size(), settings, false,
                        [&](int y, LinearRgb* dst, std::size_t n) {
                            std::copy_n(input.data() + std::size_t(y) * n, n, dst);
                        },
                        [&](int y, const LinearRgb* row, std::size_t n) {
                            for (std::size_t x = 0; x < n; ++x) {
                                auto expected = reference[std::size_t(y) * n + x];
                                const std::array<float, 3> a { row[x].red, row[x].green,
                                    row[x].blue },
                                    b { expected.red, expected.green, expected.blue };
                                for (int c = 0; c < 3; ++c) {
                                    const double error = std::abs(double(a[c]) - b[c]);
                                    maximum = std::max(maximum, error);
                                    if (error > 3e-6 * std::max(1.0, std::abs(double(b[c]))))
                                        throw std::runtime_error(
                                            "Photographic guided reference mismatch.");
                                }
                            }
                        });
                    noiseStudyReport("Patch efficient guided", stats);
                    std::cout << "Photographic maximum working error=" << maximum << '\n';
                }
                const QString name = method == NoiseMethod::Gaussian ? "gaussian"
                    : method == NoiseMethod::JointBilateral          ? "bilateral"
                                                                     : "guided";
                save(noiseStudyImage(noiseStudyCrop(reference, patch.width(), local), roi.size()),
                    name + (settings.luminance == 50 ? "-moderate.png" : "-strong.png"));
            }
        for (auto settings :
            { NoiseSettings { 0, 100, 2, .02, .04 }, NoiseSettings { 100, 0, 2, .02, .04 } }) {
            const auto pixels = noiseReference(
                input, patch.width(), patch.height(), settings, NoiseMethod::Guided);
            save(noiseStudyImage(noiseStudyCrop(pixels, patch.width(), local), roi.size()),
                settings.luminance == 0 ? "guided-chroma-only.png" : "guided-luma-only.png");
        }
        // Exact native region: use sufficient halo, with the full row source
        // adapter (including its row conversion cost) timed independently.
        std::vector<LinearRgb> fromRegion(std::size_t(patch.width()) * patch.height());
        const auto regionStats = noiseStudyRun(
            patch.size(), strong, true,
            [&](int y, LinearRgb* dst, std::size_t n) {
                read(y + patch.top(), fullRow.data(), fullRow.size());
                std::copy_n(fullRow.data() + patch.left(), n, dst);
            },
            [&](int y, const LinearRgb* p, std::size_t n) {
                std::copy_n(p, n, fromRegion.data() + std::size_t(y) * n);
            });
        // Strong radius 4 requires 8+3 =11 pixels; 12 covers both operators.
        noiseStudyReport("Native region combined", regionStats);
        save(noiseStudyImage(noiseStudyCrop(fromRegion, patch.width(), local), roi.size()),
            "region-sharp.png");
        NoiseStudyArea inputArea(size), exactArea(size);
        std::vector<LinearRgb> completeRoi(std::size_t(roi.width()) * roi.height());
        memory("Before full noise");
        for (bool combined : { false, true }) {
            const auto stats = noiseStudyRun(
                size, strong, combined,
                [&](int y, LinearRgb* dst, std::size_t n) {
                    read(y, dst, n);
                    if (combined)
                        inputArea.add(y, dst);
                },
                [&](int y, const LinearRgb* pixels, std::size_t) {
                    if (combined)
                        exactArea.add(y, pixels);
                    if (y >= roi.top() && y <= roi.bottom())
                        std::copy_n(pixels + roi.left(), roi.width(),
                            completeRoi.data() + std::size_t(y - roi.top()) * roi.width());
                });
            noiseStudyReport(combined ? "Full guided and sharpen" : "Full guided", stats);
            memory(combined ? "After combined" : "After guided");
            const auto image = noiseStudyImage(completeRoi, roi.size());
            save(image, combined ? "full-sharp.png" : "full-guided.png");
            if (combined) {
                const auto reference
                    = noiseStudyImage(noiseStudyCrop(fromRegion, patch.width(), local), roi.size());
                noiseStudyDifference(image, reference, "Region vs full combined");
            }
        }
        const auto exact = noiseStudyImage(exactArea.pixels(), exactArea.size());
        save(exact, "exact-fit.png");
        const auto smallInput = inputArea.pixels();
        const QSize small = inputArea.size();
        // Deliberately approximate scaled-radius candidate, minimum radius one.
        // Compare actual coded pixels with the exact downsampled full result.
        const auto unfiltered = noiseStudyImage(smallInput, small);
        noiseStudyDifference(exact, unfiltered, "Unfiltered fit vs exact");
        const NoiseSettings draft { strong.luminance, strong.chrominance, 1, strong.sigmaY,
            strong.sigmaC };
        std::vector<LinearRgb> reduced(smallInput.size());
        std::vector<double> times;
        QLabel display;
        display.resize(small);
        display.show();
        QImage approximation;
        for (int i = 0; i < 10; ++i) {
            QElapsedTimer timer;
            timer.start();
            noiseStudyRun(
                small, draft, true,
                [&](int y, LinearRgb* dst, std::size_t n) {
                    std::copy_n(smallInput.data() + std::size_t(y) * n, n, dst);
                },
                [&](int y, const LinearRgb* pixels, std::size_t n) {
                    std::copy_n(pixels, n, reduced.data() + std::size_t(y) * n);
                },
                afterimage::Sharpening(100, 5, 3));
            approximation = noiseStudyImage(reduced, small);
            display.setPixmap(QPixmap::fromImage(approximation));
            display.repaint();
            QApplication::processEvents();
            times.push_back(timer.nsecsElapsed() / 1e6);
        }
        std::sort(times.begin(), times.end());
        std::cout << "Reduced approximation paint N=10 medianMs=" << (times[4] + times[5]) / 2
                  << " p95Ms=" << times.back() << '\n';
        noiseStudyDifference(exact, approximation, "Reduced approximation vs exact");
        save(approximation, "approximate-fit.png");
        save(unfiltered, "unfiltered-fit.png");
    }
}

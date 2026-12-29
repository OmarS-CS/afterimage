#pragma once

#include <QStringList>

namespace afterimage::qualification {
    int runNativeStudy(const QStringList& arguments);
    void runSpatialCheck();
    int runSpatialStudy(const QStringList& arguments);
    int runNoiseStudy(const QStringList& arguments);
    int runSharpeningStudy(const QStringList& arguments);
}

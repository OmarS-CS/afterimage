#pragma once

#include <QStringList>

namespace afterimage::qualification {
    int runNoiseStudy(const QStringList& arguments);
    int runSharpeningStudy(const QStringList& arguments);
}

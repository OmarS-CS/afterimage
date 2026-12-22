#include "monitor_profile_provider.hpp"

#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QScreen>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <icm.h>
#endif

#ifdef __linux__
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#endif

#ifdef AFTERIMAGE_X11_PROFILE
#include <X11/Xlib.h>
#ifdef AFTERIMAGE_XRANDR_PROFILE
#include <X11/extensions/Xrandr.h>
#endif
#endif

#include <vector>

namespace afterimage::frontend {
    namespace {
        imaging::ProfileInput readProfile(const QString& path)
        {
            if (path.isEmpty()) {
                return { };
            }
            QFile file { path };
            if (!file.open(QIODevice::ReadOnly)
                || file.size() > static_cast<qint64>(imaging::maxIccBytes)) {
                return { true, { } };
            }
            const auto input = file.read(imaging::maxIccBytes + 1);
            if (file.error() != QFileDevice::NoError
                || input.size() > static_cast<int>(imaging::maxIccBytes)) {
                return { true, { } };
            }
            return { true, imaging::IccBytes(input.cbegin(), input.cend()) };
        }

#ifdef _WIN32
        QString wcsProfile(const wchar_t* device)
        {
            BOOL useUser = FALSE;
            if (!WcsGetUsePerUserProfiles(device, CLASS_MONITOR, &useUser)) {
                return { };
            }
            const auto scope = useUser ? WCS_PROFILE_MANAGEMENT_SCOPE_CURRENT_USER
                                       : WCS_PROFILE_MANAGEMENT_SCOPE_SYSTEM_WIDE;
            DWORD length = 0;
            if (!WcsGetDefaultColorProfileSize(scope, device, CPT_ICC, CPST_NONE, 0, &length)
                || !length || length > 65536 || length % sizeof(wchar_t)) {
                return { };
            }
            std::vector<wchar_t> name(length / sizeof(wchar_t));
            if (!WcsGetDefaultColorProfile(
                    scope, device, CPT_ICC, CPST_NONE, 0, length, name.data())) {
                return { };
            }
            name.back() = L'\0';
            const auto path = QString::fromWCharArray(name.data());
            if (QDir::isAbsolutePath(path)) {
                return path;
            }
            DWORD bytes = 65536;
            std::vector<wchar_t> directory(bytes / sizeof(wchar_t));
            if (!GetColorDirectoryW(nullptr, directory.data(), &bytes)) {
                return { };
            }
            return QDir(QString::fromWCharArray(directory.data())).filePath(path);
        }

        imaging::ProfileInput windowsProfile(const QScreen& screen)
        {
            const auto device = screen.name().toStdWString();
            DISPLAY_DEVICEW monitor { };
            monitor.cb = sizeof(monitor);
            if (EnumDisplayDevicesW(device.c_str(), 0, &monitor, 0)) {
                const auto path = wcsProfile(monitor.DeviceName);
                if (!path.isEmpty()) {
                    return readProfile(path);
                }
            }
            const auto dc = CreateDCW(L"DISPLAY", device.c_str(), nullptr, nullptr);
            if (!dc) {
                return { };
            }
            std::vector<wchar_t> name(32768);
            auto length = static_cast<DWORD>(name.size());
            const auto ok = GetICMProfileW(dc, &length, name.data());
            DeleteDC(dc);
            if (!ok) {
                return { };
            }
            name.back() = L'\0';
            const auto path = QString::fromWCharArray(name.data());
            if (path.endsWith(QStringLiteral("/sRGB Color Space Profile.icm"), Qt::CaseInsensitive)
                || path.endsWith(
                    QStringLiteral("\\sRGB Color Space Profile.icm"), Qt::CaseInsensitive)) {
                return { };
            }
            return readProfile(path);
        }
#endif

#ifdef __linux__
        QString colordCall(const QString& executable, const QString& object, const QString& method,
            const QStringList& parameters)
        {
            QProcess process;
            process.setStandardErrorFile(QProcess::nullDevice());
            process.start(executable,
                QStringList { QStringLiteral("call"), QStringLiteral("--system"),
                    QStringLiteral("--timeout"), QStringLiteral("1"), QStringLiteral("--dest"),
                    QStringLiteral("org.freedesktop.ColorManager"), QStringLiteral("--object-path"),
                    object, QStringLiteral("--method"), method }
                    + parameters,
                QIODevice::ReadOnly);
            if (!process.waitForFinished(200)) {
                process.kill();
                process.waitForFinished(100);
                return { };
            }
            if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
                return { };
            }
            return QString::fromUtf8(process.readAllStandardOutput().left(65536));
        }

        QString quotedFilename(const QString& reply)
        {
            static const QRegularExpression value(
                QStringLiteral(R"(^\(\s*<(['"])((?:\\.|[^\\])*?)\1>\s*,\s*\)\s*$)"));
            const auto match = value.match(reply);
            if (!match.hasMatch()) {
                return { };
            }
            const auto escaped = match.captured(2);
            QString path;
            for (int i = 0; i < escaped.size(); ++i) {
                auto c = escaped[i];
                if (c == QLatin1Char('\\')) {
                    if (++i == escaped.size()) {
                        return { };
                    }
                    c = escaped[i];
                    if (c != QLatin1Char('\\') && c != QLatin1Char('\'') && c != QLatin1Char('"')) {
                        return { };
                    }
                }
                path.append(c);
            }
            return QDir::isAbsolutePath(path) ? path : QString { };
        }

        imaging::ProfileInput colordProfile(const QScreen& screen)
        {
            const auto client = QStandardPaths::findExecutable(QStringLiteral("gdbus"));
            if (client.isEmpty()) {
                return { };
            }
            static const QRegularExpression path(
                QStringLiteral("'(/org/freedesktop/ColorManager/[A-Za-z0-9_/]+)'"));
            const auto find = [&](const QString& key, const QString& name) {
                const auto result
                    = colordCall(client, QStringLiteral("/org/freedesktop/ColorManager"),
                        QStringLiteral("org.freedesktop.ColorManager.FindDeviceByProperty"),
                        { key, name });
                return path.match(result).captured(1);
            };
            const auto property
                = [&](const QString& object, const QString& type, const QString& field) {
                      return colordCall(client, object,
                          QStringLiteral("org.freedesktop.DBus.Properties.Get"),
                          { QStringLiteral("org.freedesktop.ColorManager.") + type, field });
                  };
            auto device = find(QStringLiteral("XRANDR_name"), screen.name());
            if (device.isEmpty() && !screen.serialNumber().isEmpty()) {
                device = find(QStringLiteral("Serial"), screen.serialNumber());
            }
            const auto deviceType = QStringLiteral("Device");
            if (device.isEmpty()
                || !property(device, deviceType, QStringLiteral("Kind"))
                    .contains(QStringLiteral("<'display'>"))) {
                return { };
            }
            const auto selected
                = path.match(colordCall(client, device,
                                 QStringLiteral(
                                     "org.freedesktop.ColorManager.Device.GetProfileForQualifiers"),
                                 { QStringLiteral("['*']") }))
                      .captured(1);
            if (selected.isEmpty()) {
                return { };
            }
            return readProfile(quotedFilename(
                property(selected, QStringLiteral("Profile"), QStringLiteral("Filename"))));
        }
#endif

#ifdef AFTERIMAGE_X11_PROFILE
        imaging::ProfileInput x11Profile(const QScreen& screen)
        {
            if (QGuiApplication::platformName() != QStringLiteral("xcb")) {
                return { };
            }
            const std::unique_ptr<Display, decltype(&XCloseDisplay)> display(
                XOpenDisplay(nullptr), XCloseDisplay);
            if (!display) {
                return { };
            }
            const auto atom = XInternAtom(display.get(), "_ICC_PROFILE", True);
            if (!atom) {
                return { };
            }
            const auto root = DefaultRootWindow(display.get());
            Atom type = 0;
            int format = 0;
            unsigned long count = 0;
            unsigned long after = 0;
            unsigned char* bytes = nullptr;
            constexpr auto limit = static_cast<long>((imaging::maxIccBytes + 3) / 4);
#ifdef AFTERIMAGE_XRANDR_PROFILE
            const std::unique_ptr<XRRScreenResources, decltype(&XRRFreeScreenResources)> resources(
                XRRGetScreenResourcesCurrent(display.get(), root), XRRFreeScreenResources);
            if (resources) {
                const auto name = screen.name().toUtf8();
                for (int i = 0; i < resources->noutput; ++i) {
                    const auto output = resources->outputs[i];
                    const std::unique_ptr<XRROutputInfo, decltype(&XRRFreeOutputInfo)> info(
                        XRRGetOutputInfo(display.get(), resources.get(), output),
                        XRRFreeOutputInfo);
                    if (info && name == QByteArray(info->name, info->nameLen)) {
                        XRRGetOutputProperty(display.get(), output, atom, 0, limit, False, False,
                            AnyPropertyType, &type, &format, &count, &after, &bytes);
                        break;
                    }
                }
            }
#endif
            if (!type && QGuiApplication::primaryScreen() == &screen) {
                if (bytes)
                    XFree(bytes);
                bytes = nullptr;
                XGetWindowProperty(display.get(), root, atom, 0, limit, False, AnyPropertyType,
                    &type, &format, &count, &after, &bytes);
            }
            const std::unique_ptr<unsigned char, decltype(&XFree)> property(bytes, XFree);
            if (!type) {
                return { };
            }
            if (format != 8 || !bytes || after || count > imaging::maxIccBytes) {
                return { true, { } };
            }
            return { true, imaging::IccBytes(bytes, bytes + count) };
        }
#endif

        class SystemMonitorProfiles final : public MonitorProfileProvider {
        public:
            imaging::ProfileInput profile(const QScreen& screen) const override
            {
                const auto platform = QGuiApplication::platformName();
                if (platform == QStringLiteral("offscreen")
                    || platform == QStringLiteral("minimal")) {
                    return { };
                }
#ifdef _WIN32
                return windowsProfile(screen);
#else
#ifdef __linux__
                auto profile = colordProfile(screen);
                if (profile.present) {
                    return profile;
                }
#endif
#ifdef AFTERIMAGE_X11_PROFILE
                return x11Profile(screen);
#else
                (void)screen;
                return { };
#endif
#endif
            }
        };
    }

    std::unique_ptr<MonitorProfileProvider> systemMonitorProfiles()
    {
        return std::make_unique<SystemMonitorProfiles>();
    }
}

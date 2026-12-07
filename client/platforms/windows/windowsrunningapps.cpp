#include "windowsrunningapps.h"

#include <windows.h>

#include <tlhelp32.h>
#include <winver.h>

#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QList>
#include <QScopeGuard>
#include <QSet>

#include <algorithm>
#include <iterator>

namespace
{
    QString systemDirectoryPrefix()
    {
        wchar_t buffer[MAX_PATH];
        const UINT length = GetWindowsDirectoryW(buffer, MAX_PATH);
        return QDir::fromNativeSeparators(QString::fromWCharArray(buffer, length)) + '/';
    }

    QString processImagePath(DWORD processId)
    {
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
        if (process == nullptr) {
            return {};
        }
        auto closeProcess = qScopeGuard([process] { CloseHandle(process); });

        wchar_t buffer[MAX_PATH * 4];
        DWORD length = static_cast<DWORD>(std::size(buffer));
        if (!QueryFullProcessImageNameW(process, 0, buffer, &length)) {
            return {};
        }
        return QDir::fromNativeSeparators(QString::fromWCharArray(buffer, length));
    }

    QString fileDescription(const QString &path)
    {
        const std::wstring nativePath = QDir::toNativeSeparators(path).toStdWString();

        const DWORD size = GetFileVersionInfoSizeW(nativePath.c_str(), nullptr);
        if (size == 0) {
            return {};
        }
        QByteArray versionInfo(static_cast<qsizetype>(size), 0);
        if (!GetFileVersionInfoW(nativePath.c_str(), 0, size, versionInfo.data())) {
            return {};
        }

        struct Translation
        {
            WORD language;
            WORD codePage;
        };
        Translation *translations = nullptr;
        UINT translationsSize = 0;
        if (!VerQueryValueW(versionInfo.constData(), L"\\VarFileInfo\\Translation",
                            reinterpret_cast<LPVOID *>(&translations), &translationsSize)
            || translationsSize < sizeof(Translation)) {
            return {};
        }

        const QString descriptionKey = QString("\\StringFileInfo\\%1%2\\FileDescription")
                                               .arg(translations[0].language, 4, 16, QChar('0'))
                                               .arg(translations[0].codePage, 4, 16, QChar('0'));
        wchar_t *description = nullptr;
        UINT descriptionLength = 0;
        if (!VerQueryValueW(versionInfo.constData(), reinterpret_cast<LPCWSTR>(descriptionKey.utf16()),
                            reinterpret_cast<LPVOID *>(&description), &descriptionLength)
            || descriptionLength == 0) {
            return {};
        }
        return QString::fromWCharArray(description).trimmed();
    }
}

QJsonArray WindowsRunningApps::list()
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return {};
    }
    auto closeSnapshot = qScopeGuard([snapshot] { CloseHandle(snapshot); });

    const QString systemPrefix = systemDirectoryPrefix();
    QSet<QString> seenPaths;
    QList<QJsonObject> apps;

    PROCESSENTRY32W entry;
    entry.dwSize = sizeof(entry);
    for (BOOL hasEntry = Process32FirstW(snapshot, &entry); hasEntry; hasEntry = Process32NextW(snapshot, &entry)) {
        const QString path = processImagePath(entry.th32ProcessID);
        if (path.isEmpty() || path.startsWith(systemPrefix, Qt::CaseInsensitive) || seenPaths.contains(path.toLower())) {
            continue;
        }
        seenPaths.insert(path.toLower());

        QString name = fileDescription(path);
        if (name.isEmpty()) {
            name = QFileInfo(path).completeBaseName();
        }
        apps.append(QJsonObject { { "name", name }, { "package", path } });
    }

    std::sort(apps.begin(), apps.end(), [](const QJsonObject &left, const QJsonObject &right) {
        return left.value("name").toString().localeAwareCompare(right.value("name").toString()) < 0;
    });

    QJsonArray result;
    for (const QJsonObject &app : apps) {
        result.append(app);
    }
    return result;
}

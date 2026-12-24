// SPDX-FileCopyrightText: 2023 Joshua Goins <josh@redstrate.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QMutex>
#include <QNetworkAccessManager>
#include <QStorageInfo>
#include <QString>
#include <qcorotask.h>

#include <physis.hpp>

class LauncherCore;

// General-purpose patcher routine. It opens a nice dialog box, handles downloading
// and processing patches.
class Patcher : public QObject
{
    Q_OBJECT

public:
    Patcher(LauncherCore &launcher, const QString &baseDirectory, bool isBoot, QObject *parent = nullptr);
    ~Patcher() override;

    QCoro::Task<bool> patch(const physis_PatchList &patchList);

private:
    void setupDirectories();
    [[nodiscard]] QString getBaseString() const;

    [[nodiscard]] bool isBoot() const
    {
        return m_isBoot;
    }

    struct QueuedPatch {
        QString name, repository, version, path;
        QStringList hashes;
        int64_t hashBlockSize;
        int64_t length;
        bool isBoot;

        int64_t bytesDownloaded = 0;
        bool downloaded = false;

        [[nodiscard]] QString getVersion() const
        {
            if (isBoot) {
                return QStringLiteral("ffxivboot - %1").arg(name);
            }
            return QStringLiteral("%1 - %2").arg(repository, name);
        }
    };

    bool processPatch(const QueuedPatch &patch) const;

    QList<QueuedPatch> m_patchQueue;

    QDir m_patchesDir;
    QDir m_baseDirectory;
    QStorageInfo m_patchesDirStorageInfo;
    QStorageInfo m_baseDirStorageInfo;
    bool m_isBoot;

    int m_remainingPatches = -1;

    LauncherCore &m_launcher;

    QMutex m_patchesMutex;
    int m_finishedPatches = 0;

    void updateDownloadProgress(int index, int64_t received);
    void updateMessage();
};

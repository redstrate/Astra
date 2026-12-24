// SPDX-FileCopyrightText: 2023 Joshua Goins <josh@redstrate.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "patcher.h"

#include <KFormat>
#include <KLocalizedString>
#include <QDir>
#include <QFile>
#include <QFutureSynchronizer>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QtConcurrentRun>
#include <physis.hpp>
#include <qcorofuture.h>

#include "astra_patcher_log.h"
#include "launchercore.h"
#include "utility.h"

using namespace Qt::StringLiterals;

Patcher::Patcher(LauncherCore &launcher, const QString &baseDirectory, const bool isBoot, QObject *parent)
    : QObject(parent)
    , m_baseDirectory(baseDirectory)
    , m_isBoot(isBoot)
    , m_launcher(launcher)
{
    m_launcher.m_isPatching = true;

    setupDirectories();

    Q_EMIT m_launcher.stageChanged(i18n("Checking %1 version", getBaseString()));
}

Patcher::~Patcher()
{
    m_launcher.m_isPatching = false;
}

QCoro::Task<bool> Patcher::patch(const physis_PatchList &patchList)
{
    if (patchList.num_entries == 0) {
        co_return false;
    }

    // First, let's check if we have enough space to even download the patches
    const qint64 neededSpace = patchList.total_size_downloaded - m_patchesDirStorageInfo.bytesAvailable();
    if (neededSpace > 0) {
        KFormat format;
        QString neededSpaceStr = format.formatByteSize(neededSpace);
        Q_EMIT m_launcher.miscError(i18n("There isn't enough space available on %1 (%2) to update the game. You need %3 more free space to continue.",
                                         m_patchesDirStorageInfo.displayName(),
                                         m_patchesDirStorageInfo.rootPath(),
                                         neededSpaceStr));
        co_return false;
    }

    // Calculate the existing repository sizes, which will be used to have an idea of how much space it will grow by.
    QMap<QString, int64_t> localRepositorySizes;
    for (int i = 0; i < patchList.num_entries; i++) {
        const auto &patch = patchList.entries[i];

        // The "game" repository is written as "ffxiv" locally.
        QString key = Utility::repositoryFromPatchUrl(QLatin1String(patch.url));
        QString folder = Utility::repositoryFromPatchUrl(QLatin1String(patch.url));
        if (key == QStringLiteral("game")) {
            folder = QStringLiteral("ffxiv");
        }

        // Take the movie directory
        const QDir movieDir = m_baseDirectory.absoluteFilePath(QStringLiteral("movie"));
        const QDir repoMovieDir = movieDir.absoluteFilePath(folder);

        // Take the sqpack directory
        const QDir sqPackDir = m_baseDirectory.absoluteFilePath(QStringLiteral("sqpack"));
        const QDir repoSqPackDir = sqPackDir.absoluteFilePath(folder);

        // TODO: other files should be accounted for the game repository, such as the game executable. This isn't too important as it's only ~100 MiB

        auto totalSize = Utility::getDirectorySize(repoSqPackDir.absolutePath()) + Utility::getDirectorySize(repoMovieDir.absolutePath());
        if (totalSize > 0) {
            localRepositorySizes[key] = totalSize;
        }
    }

    // If we do, we want to make sure we have enough space for all the repositories we download
    for (int i = 0; i < patchList.num_entries; i++) {
        // Record the largest byte size for the repository
        const auto &patch = patchList.entries[i];
        const auto &key = Utility::repositoryFromPatchUrl(QLatin1String(patch.url));
        if (localRepositorySizes.contains(key)) {
            // Now calculate how much space we need, and cull anything that would be "negative space" which makes no sense.
            auto newSize = localRepositorySizes[key] - patch.size_on_disk;
            if (newSize > 0) {
                localRepositorySizes[key] = newSize;
            } else {
                localRepositorySizes.remove(key);
            }
        }
    }

    int64_t requiredInstallSize = neededSpace; // We need to begin counting after the patches are downloaded
    for (const auto &[_, value] : localRepositorySizes.asKeyValueRange()) {
        requiredInstallSize += value;
    }
    const qint64 neededInstallSpace = requiredInstallSize - m_baseDirStorageInfo.bytesAvailable();
    if (neededInstallSpace > 0) {
        KFormat format;
        QString neededSpaceStr = format.formatByteSize(neededInstallSpace);
        Q_EMIT m_launcher.miscError(i18n("There is not enough space available on %1 (%2) to update the game. You need %3 more free space to continue.",
                                         m_baseDirStorageInfo.displayName(),
                                         m_baseDirStorageInfo.rootPath(),
                                         neededSpaceStr));
        co_return false;
    }

    Q_EMIT m_launcher.stageIndeterminate();
    Q_EMIT m_launcher.stageChanged(i18n("Updating %1", getBaseString()));

    m_remainingPatches = patchList.num_entries;
    m_patchQueue.resize(m_remainingPatches);

    QFutureSynchronizer<void> synchronizer;

    for (int i = 0; i < patchList.num_entries; i++) {
        const auto &patch = patchList.entries[i];

        const QString filename = QStringLiteral("%1.patch").arg(QLatin1String(patch.version));
        const QString tempFilename = QStringLiteral("%1.patch~").arg(QLatin1String(patch.version)); // tilde afterward to hide it easily

        const QString repository = Utility::repositoryFromPatchUrl(QLatin1String(patch.url));
        const QDir repositoryDir = m_patchesDir.absoluteFilePath(repository);
        Utility::createPathIfNeeded(repositoryDir);

        const QString patchPath = repositoryDir.absoluteFilePath(filename);
        const QString tempPatchPath = repositoryDir.absoluteFilePath(tempFilename);

        QStringList convertedHashes;
        for (uint64_t j = 0; j < patch.hash_count; j++) {
            convertedHashes.push_back(QLatin1String(patch.hashes[j]));
        }

        const QueuedPatch queuedPatch{.name = QLatin1String(patch.version),
                                      .repository = repository,
                                      .version = QLatin1String(patch.version),
                                      .path = patchPath,
                                      .hashes = convertedHashes,
                                      .hashBlockSize = patch.hash_block_size,
                                      .length = patch.length,
                                      .isBoot = isBoot()};

        qDebug(ASTRA_PATCHER) << "Adding a queued patch:";
        qDebug(ASTRA_PATCHER) << "- Repository or is boot:" << (isBoot() ? QStringLiteral("boot") : repository);
        qDebug(ASTRA_PATCHER) << "- Version:" << patch.version;
        qDebug(ASTRA_PATCHER) << "- Downloaded Path:" << patchPath;
        qDebug(ASTRA_PATCHER) << "- Hashes:" << patch.hashes;
        qDebug(ASTRA_PATCHER) << "- Hash Block Size:" << patch.hash_block_size;
        qDebug(ASTRA_PATCHER) << "- Length:" << patch.length;

        m_patchQueue[i] = queuedPatch;

        if (!QFile::exists(patchPath)) {
            // make sure to remove any previous attempts
            if (QFile::exists(tempPatchPath)) {
                QFile::remove(tempPatchPath);
            }

            QNetworkRequest patchRequest(QUrl(QLatin1String(patch.url)));
            patchRequest.setTransferTimeout(
                0); // We don't have a timeout set because these are large files, usually parallelized a ton (espcially for new installations)
            Utility::printRequest(QStringLiteral("GET"), patchRequest);

            auto patchReply = m_launcher.mgr()->get(patchRequest);
            connect(patchReply, &QNetworkReply::downloadProgress, this, [this, i](const int64_t received, const int64_t total) {
                Q_UNUSED(total)
                updateDownloadProgress(i, received);
            });

            connect(patchReply, &QNetworkReply::readyRead, this, [tempPatchPath, patchReply] {
                QFile file(tempPatchPath);
                if (file.open(QIODevice::WriteOnly | QIODevice::Append)) {
                    file.write(patchReply->readAll());
                } else {
                    qCWarning(ASTRA_PATCHER) << "Could not open" << file.fileName() << "for writing:" << file.errorString();
                }
            });

            synchronizer.addFuture(QtFuture::connect(patchReply, &QNetworkReply::finished).then([this, i, patchPath, tempPatchPath, patchReply] {
                if (patchReply->error() == QNetworkReply::NoError) {
                    qDebug(ASTRA_PATCHER) << "Downloaded to" << patchPath;

                    QDir().rename(tempPatchPath, patchPath);

                    QMutexLocker locker(&m_patchesMutex);
                    m_finishedPatches++;
                    m_patchQueue[i].downloaded = true;

                    updateMessage();
                } else {
                    qWarning(ASTRA_PATCHER) << "Failed to download patch" << patchReply->url() << patchReply->errorString();
                    Q_EMIT m_launcher.miscError(i18n("Patch %1 could not be downloaded. Please check the log for more details.", m_patchQueue[i].name));
                }

                patchReply->deleteLater();
            }));
        } else {
            QMutexLocker locker(&m_patchesMutex);
            m_finishedPatches++;
            m_patchQueue[i].downloaded = true;
            qDebug(ASTRA_PATCHER) << "Found existing patch: " << patch.version;
        }
    }

    co_await QtConcurrent::run([&synchronizer] {
        synchronizer.waitForFinished();
    });

    // Exit if a patch failed to download
    for (const auto &patch : m_patchQueue) {
        if (!patch.downloaded) {
            co_return false;
        }
    }

    // This must happen synchronously
    int i = 0;
    for (const auto &patch : m_patchQueue) {
        QString repositoryName = patch.repository;
        if (repositoryName == QStringLiteral("game")) {
            repositoryName = QStringLiteral("ffxiv");
        }

        Q_EMIT m_launcher.stageChanged(i18n("Installing %1 - %2 [%3/%4]", repositoryName, patch.version, i++, m_remainingPatches));
        Q_EMIT m_launcher.stageDeterminate(0, static_cast<int>(m_patchQueue.size()), i);

        const bool success = co_await QtConcurrent::run([this, patch] {
            return processPatch(patch);
        });
        if (!success) {
            co_return false;
        }
    }

    co_return true;
}

bool Patcher::processPatch(const QueuedPatch &patch) const
{
    // Perform hash checking
    if (!patch.hashes.isEmpty()) {
        QFile f(patch.path);
        if (!f.open(QIODevice::ReadOnly)) {
            qCWarning(ASTRA_PATCHER) << "Could not open" << f.fileName() << "for reading:" << f.errorString();
            Q_EMIT m_launcher.miscError(i18n("Patch %1 could not be read. Please check the log for more details.", patch.name));
            return false;
        }

        qDebug(ASTRA_PATCHER) << "Installing" << patch.path;

        if (patch.length != f.size()) {
            qCritical(ASTRA_PATCHER) << patch.path << "has the wrong size. Expecting" << patch.length << "and got" << f.size();
            Q_EMIT m_launcher.miscError(i18n("Patch %1 is the wrong size. The downloaded patch has been discarded, please log in again.", patch.name));
            if (!f.remove()) {
                qCritical(ASTRA_PATCHER) << "Invalid patch" << patch.path << "could not be removed:" << f.errorString() << "it needs to be dealt with manually";
            }
            return false;
        }

        const int parts = std::ceil(static_cast<double>(patch.length) / static_cast<double>(patch.hashBlockSize));

        QByteArray block;
        block.resize(patch.hashBlockSize);

        for (int i = 0; i < parts; i++) {
            const auto read = f.read(patch.hashBlockSize);

            if (read.length() <= patch.hashBlockSize) {
                block = read;
            }

            QCryptographicHash hash(QCryptographicHash::Sha1);
            hash.addData(block);

            if (QString::fromUtf8(hash.result().toHex()) != patch.hashes[i]) {
                qCritical(ASTRA_PATCHER) << patch.path << "failed the hash check.";
                Q_EMIT m_launcher.miscError(i18n("Patch %1 failed the hash check. The downloaded patch has been discarded, please log in again.", patch.name));
                if (!f.remove()) {
                    qCritical(ASTRA_PATCHER) << "Invalid patch" << patch.path << "could not be removed:" << f.errorString()
                                             << "it needs to be dealt with manually";
                }
                return false;
            }
        }
    }

    const char *res = physis_patch_apply(m_baseDirectory.absolutePath().toStdString().c_str(), patch.path.toStdString().c_str());
    if (res) {
        qCritical(ASTRA_PATCHER) << "Failed to install" << patch.path << "to" << (isBoot() ? QStringLiteral("boot") : patch.repository) << "because:" << res;
        Q_EMIT m_launcher.miscError(i18n("Patch %1 failed to apply. The game is now in an invalid state and must be immediately repaired.", patch.name));
        return false;
    }

    qDebug(ASTRA_PATCHER) << "Installed" << patch.path << "to" << (isBoot() ? QStringLiteral("boot") : patch.repository);

    QString verFilePath;
    if (isBoot()) {
        verFilePath = m_baseDirectory.absoluteFilePath(QStringLiteral("ffxivboot.ver"));
    } else {
        if (patch.repository == "game"_L1) {
            verFilePath = m_baseDirectory.absoluteFilePath(QStringLiteral("ffxivgame.ver"));
        } else {
            const QDir sqPackDir = m_baseDirectory.absoluteFilePath(QStringLiteral("sqpack/%1").arg(patch.repository));
            Utility::createPathIfNeeded(sqPackDir);
            verFilePath = sqPackDir.absoluteFilePath(patch.repository + QStringLiteral(".ver"));
        }
    }

    Utility::writeVersion(verFilePath, patch.version);

    if (!m_launcher.config()->keepPatches()) {
        QFile::remove(patch.path);
    }

    return true;
}

void Patcher::setupDirectories()
{
    const QDir dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    m_patchesDir = dataDir.absoluteFilePath(QStringLiteral("patch"));
    Utility::createPathIfNeeded(m_patchesDir);

    m_patchesDirStorageInfo = QStorageInfo(m_patchesDir);
    m_baseDirStorageInfo = QStorageInfo(m_baseDirectory);
}

QString Patcher::getBaseString() const
{
    if (isBoot()) {
        return i18n("FINAL FANTASY XIV Update/Launcher");
    }
    return i18n("FINAL FANTASY XIV Game");
}

void Patcher::updateDownloadProgress(const int index, const int64_t received)
{
    QMutexLocker locker(&m_patchesMutex);

    m_patchQueue[index].bytesDownloaded = received;

    updateMessage();
}

void Patcher::updateMessage()
{
    // Find first not-downloaded patch
    for (const auto &patch : m_patchQueue) {
        if (!patch.downloaded) {
            QString repositoryName = patch.repository;
            if (repositoryName == QStringLiteral("game")) {
                repositoryName = QStringLiteral("ffxiv");
            }

            const float progress = static_cast<float>(patch.bytesDownloaded) / static_cast<float>(patch.length) * 100.0f;
            const QString progressStr = QStringLiteral("%1").arg(progress, 1, 'f', 1, QLatin1Char('0'));

            Q_EMIT m_launcher.stageChanged(i18n("Downloading %1 - %2 [%3/%4]", repositoryName, patch.version, m_finishedPatches, m_remainingPatches),
                                           i18n("%1%", progressStr));
            Q_EMIT m_launcher.stageDeterminate(0, static_cast<int>(patch.length), static_cast<int>(patch.bytesDownloaded));
            return;
        }
    }
}

#include "moc_patcher.cpp"

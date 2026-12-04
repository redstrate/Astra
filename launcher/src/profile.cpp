// SPDX-FileCopyrightText: 2023 Joshua Goins <josh@redstrate.com>
// SPDX-License-Identifier: GPL-3.0-or-later

#include "profile.h"

#include <KLocalizedString>
#include <QJsonObject>
#include <QJsonValue>
#include <QProcess>

#include "account.h"
#include "astra_log.h"
#include "launchercore.h"
#include "profileconfig.h"
#include "utility.h"

#include <accountconfig.h>

using namespace Qt::StringLiterals;

Profile::Profile(const QString &key, QObject *parent)
    : QObject(parent)
    , m_uuid(key)
    , m_config(new ProfileConfig(key, this))
{
    readGameVersion();
    readWineInfo();
    readDalamudInfo();

    connect(m_config, &ProfileConfig::WineTypeChanged, this, &Profile::readWineInfo);
    connect(m_config, &ProfileConfig::GamePathChanged, this, &Profile::readGameVersion);
    connect(m_config, &ProfileConfig::GamePathChanged, this, &Profile::hasDirectx9Changed);
    connect(this, &Profile::accountChanged, this, &Profile::readExpansionNames);
}

Profile::~Profile()
{
    m_config->save();
}

void Profile::readDalamudInfo()
{
    const QDir dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QDir dalamudDir = dataDir.absoluteFilePath(QStringLiteral("dalamud"));

    if (dalamudDir.exists()) {
        const QDir dalamudInstallDir = dalamudDir.absoluteFilePath(config()->dalamudChannel());
        const QDir dalamudAssetsDir = dalamudDir.absoluteFilePath(QStringLiteral("assets"));
        const QDir dalamudRuntimeDir = dalamudDir.absoluteFilePath(QStringLiteral("runtime"));

        const QString dalamudDepsJson = dalamudInstallDir.absoluteFilePath(QStringLiteral("Dalamud.deps.json"));
        if (QFile::exists(dalamudDepsJson)) {
            QFile depsJson(dalamudDepsJson);
            if (!depsJson.open(QFile::ReadOnly)) {
                qCWarning(ASTRA_LOG) << "Could not open" << depsJson.fileName() << "for reading:" << depsJson.errorString();
            }
            const QJsonDocument doc = QJsonDocument::fromJson(depsJson.readAll());

            const auto targetsObj = doc["targets"_L1].toObject();

            QString versionString;
            for (const auto &target : targetsObj.keys()) {
                if (target.contains(".NETCoreApp"_L1)) {
                    const auto dalamudKeys = targetsObj[target].toObject().keys().filter(QStringLiteral("Dalamud/"));
                    if (!dalamudKeys.empty()) {
                        versionString = dalamudKeys.first();
                    }
                }
            }

            m_dalamudVersion = versionString.remove("Dalamud/"_L1);
            qInfo(ASTRA_LOG) << "Dalamud version:" << m_dalamudVersion;
        }

        const QString dalamudAssetsVer = dalamudAssetsDir.absoluteFilePath(QStringLiteral("asset.ver"));
        if (QFile::exists(dalamudAssetsVer)) {
            m_dalamudAssetVersion = Utility::readVersion(dalamudAssetsVer).toInt();
            qInfo(ASTRA_LOG) << "Dalamud asset version:" << m_dalamudAssetVersion;
        }

        const QString dalamudRuntimeVer = dalamudRuntimeDir.absoluteFilePath(QStringLiteral("runtime.ver"));
        if (QFile::exists(dalamudRuntimeVer)) {
            m_runtimeVersion = Utility::readVersion(dalamudRuntimeVer);
            qInfo(ASTRA_LOG) << "Dalamud runtime version:" << m_runtimeVersion;
        }
    }
}

void Profile::readExpansionNames()
{
    m_expansionNames.clear();

    if (!m_resource.p_ptr) {
        return;
    }

    if (!physis_sqpack_exists(&m_resource, "exd/exversion.exh")) {
        qCWarning(ASTRA_LOG) << "Failed to find ExVersion sheet.";
        return;
    }

    // If the account isn't associated yet, whatever
    AccountConfig::EnumLanguage::type preferredLanguage = AccountConfig::EnumLanguage::type::English;
    if (m_account) {
        preferredLanguage = m_account->config()->language();
    }

    const auto header = physis_sqpack_read(&m_resource, "exd/exversion.exh");
    const physis_EXH exh = physis_exh_parse(m_resource.platform, header);
    if (exh.p_ptr) {
        // TODO: Maybe use Kawari's ClientLanguage type at some point
        const auto matchesExdLanguage = [](const AccountConfig::EnumLanguage::type language, const Language exdLanguage) {
            switch (language) {
            case AccountConfig::EnumLanguage::Japanese:
                return exdLanguage == Language::Japanese;
            case AccountConfig::EnumLanguage::English:
                return exdLanguage == Language::English;
            case AccountConfig::EnumLanguage::German:
                return exdLanguage == Language::German;
            case AccountConfig::EnumLanguage::French:
                return exdLanguage == Language::French;
            case AccountConfig::EnumLanguage::ChineseSimplified:
                return exdLanguage == Language::ChineseSimplified;
            case AccountConfig::EnumLanguage::ChineseTraditional:
                return exdLanguage == Language::ChineseTraditional;
            case AccountConfig::EnumLanguage::Korean:
                return exdLanguage == Language::Korean;
            case AccountConfig::EnumLanguage::COUNT:
            default:
                Q_UNREACHABLE();
            }
        };

        std::optional<Language> language;
        for (uint32_t i = 0; i < exh.language_count; i++) {
            if (matchesExdLanguage(preferredLanguage, exh.languages[i])) {
                language = exh.languages[i];
                break;
            }
        }

        // Fall back to the first found one, e.g. Korean.
        if (!language.has_value() && exh.language_count >= 1) {
            language = exh.languages[0];
        }

        if (!language.has_value()) {
            qCWarning(ASTRA_LOG) << "No languages available when reading ExVersion?!";
            return;
        }

        const physis_ExcelSheet sheet = physis_sqpack_read_excel_sheet(&m_resource, "ExVersion", &exh, language.value());
        if (sheet.p_ptr) {
            for (unsigned int i = 0; i < sheet.pages[0].entry_count; i++) {
                const auto entry = sheet.pages[0].entries[i];
                if (entry.subrow_count > 0) {
                    m_expansionNames.push_back(QString::fromStdString(entry.subrows[0].columns[0].string._0));
                }
            }
            physis_sqpack_free_excel_sheet(&sheet);
        }
        physis_exh_free(&exh);
    } else {
        qCWarning(ASTRA_LOG) << "Failed to parse ExVersion sheet.";
    }
}

void Profile::readWineInfo()
{
    auto wineProcess = new QProcess(this);

    connect(wineProcess, &QProcess::readyReadStandardOutput, this, [wineProcess, this] {
        m_wineVersion = QString::fromUtf8(wineProcess->readAllStandardOutput().trimmed());
        Q_EMIT wineChanged();
    });

    wineProcess->start(winePath(), {QStringLiteral("--version")});
    wineProcess->waitForFinished();
}

QString Profile::winePath() const
{
    switch (config()->wineType()) {
    case BuiltIn:
        return QStringLiteral("/app/lib/wine/bin/wine64");
    case Custom: // custom pth
        return m_config->winePath();
    default:
        return {};
    }
}

void Profile::setWinePath(const QString &path)
{
    if (m_config->winePath() != path) {
        m_config->setWinePath(path);
        m_config->save();
        Q_EMIT winePathChanged();
    }
}

bool Profile::hasDirectx9() const
{
    const QDir gameDir(config()->gamePath());
    return QFileInfo::exists(gameDir.absoluteFilePath(QStringLiteral("game/ffxiv.exe")));
}

Account *Profile::account() const
{
    return m_account;
}

void Profile::setAccount(Account *account)
{
    if (m_account) {
        disconnect(m_account->config(), nullptr, this, nullptr);
    }

    m_account = account;

    if (account) {
        m_config->setAccount(account->uuid());
        m_config->save();
        connect(account->config(), &AccountConfig::LanguageChanged, this, &Profile::readExpansionNames);
    }
    Q_EMIT accountChanged();
}

void Profile::readGameVersion()
{
    if (config()->gamePath().isEmpty()) {
        return;
    }

    m_resource = physis_sqpack_initialize(QDir(config()->gamePath()).absoluteFilePath(QStringLiteral("game")).toStdString().c_str());
    const QDir bootDirectory(QDir(config()->gamePath()).absoluteFilePath(QStringLiteral("boot")));
    if (bootDirectory.exists()) {
        m_bootVersion = Utility::readVersion(bootDirectory.absoluteFilePath(QStringLiteral("ffxivboot.ver")));
    }

    if (m_resource.p_ptr) {
        m_repositories = physis_sqpack_get_repositories(&m_resource);
        readExpansionNames();
    }

    // Extract frontier url if possible
    const auto launcherPath = bootDirectory.absoluteFilePath(QStringLiteral("ffxivlauncher64.exe"));
    if (QFile::exists(launcherPath)) {
        m_frontierUrl = QString::fromUtf8(physis_extract_frontier_url(launcherPath.toStdString().c_str()));
    }

    Q_EMIT gameInstallChanged();
}

QString Profile::expansionVersionText() const
{
    if (!isGameInstalled()) {
        return i18n("No game installed.");
    }
    QString versionString = QStringLiteral("Boot");

    if (m_bootVersion.isEmpty()) {
        versionString += i18n(" (Not Installed)");
    } else {
        versionString += QStringLiteral(" (%1)").arg(m_bootVersion);
    }

    for (unsigned int i = 0; i < m_repositories.repositories_count; i++) {
        QString expansionName = i18n("Unknown Expansion");
        if (i < static_cast<unsigned int>(m_expansionNames.size())) {
            expansionName = m_expansionNames[i];
        }

        versionString += QStringLiteral("\n%1 (%2)").arg(expansionName, QString::fromLatin1(m_repositories.repositories[i].version));
    }

    return versionString;
}

QString Profile::dalamudVersionText() const
{
    QString text;
    if (m_dalamudVersion.isEmpty()) {
        text += i18n("Dalamud will be installed when you launch the game.");
    } else {
        text += QStringLiteral("Dalamud (%1)").arg(m_dalamudVersion);
    }

    if (m_dalamudAssetVersion != -1) {
        text += QStringLiteral("\nAssets (%1)").arg(QString::number(m_dalamudAssetVersion));
    }

    return text;
}

QString Profile::uuid() const
{
    return m_uuid;
}

QString Profile::wineVersionText() const
{
    if (!isWineInstalled()) {
        if (config()->wineType() == Profile::WineType::BuiltIn) {
            return i18n("Built-in Wine is missing, and the game will not launch!");
        }
        return i18n("Wine is not installed.");
    }
    return m_wineVersion;
}

[[nodiscard]] bool Profile::isGameInstalled() const
{
    // This ensures we don't accidentally detext directories that have a folder named "game".
    return m_repositories.repositories_count > 0 && m_repositories.repositories[0].repository_type.tag == RepositoryType::Tag::Base
        && m_repositories.repositories[0].version != nullptr;
}

[[nodiscard]] bool Profile::isWineInstalled() const
{
    return !m_wineVersion.isEmpty();
}

QString Profile::bootVersion() const
{
    if (m_bootVersion.isEmpty()) {
        return Utility::fromCString(physis_get_base_version());
    }
    return m_bootVersion;
}

QString Profile::baseGameVersion() const
{
    Q_ASSERT(m_repositories.repositories_count >= 1);
    if (m_repositories.repositories_count == 0 || m_repositories.repositories[0].version == nullptr) {
        return Utility::fromCString(physis_get_base_version());
    }
    return QString::fromLatin1(m_repositories.repositories[0].version);
}

int Profile::numInstalledExpansions() const
{
    Q_ASSERT(m_repositories.repositories_count >= 1);
    return static_cast<int>(m_repositories.repositories_count) - 1;
}

QString Profile::expansionVersion(const int index) const
{
    Q_ASSERT(index <= numInstalledExpansions());
    return QString::fromLatin1(m_repositories.repositories[index + 1].version);
}

QString Profile::frontierUrl() const
{
    if (m_frontierUrl.isEmpty()) {
        // fallback url
        return QStringLiteral("https://launcher.finalfantasyxiv.com/v700/");
    }
    return m_frontierUrl;
}

int Profile::dalamudAssetVersion() const
{
    return m_dalamudAssetVersion;
}

void Profile::setDalamudAssetVersion(const int version)
{
    m_dalamudAssetVersion = version;
}

QString Profile::runtimeVersion() const
{
    return m_runtimeVersion;
}

QString Profile::dalamudVersion() const
{
    return m_dalamudVersion;
}

void Profile::setDalamudVersion(const QString &version)
{
    m_dalamudVersion = version;
}

void Profile::setDalamudApplicable(const bool applicable)
{
    m_dalamudApplicable = applicable;
}

bool Profile::dalamudShouldLaunch() const
{
    // Local Dalamud installations can always run
    return config()->dalamudEnabled() && (config()->dalamudChannel() != QStringLiteral("local") ? m_dalamudApplicable : true);
}

physis_SqPackResource const *Profile::resource() const
{
    return &m_resource;
}

QString Profile::subtitle() const
{
    if (config()->isBenchmark()) {
        return i18n("Benchmark");
    }
    if (m_repositories.repositories_count > 0) {
        const unsigned int latestExpansion = m_repositories.repositories_count - 1;
        QString expansionName = i18n("Unknown Expansion");
        if (latestExpansion < static_cast<unsigned int>(m_expansionNames.size())) {
            expansionName = m_expansionNames[latestExpansion];
        }

        return QStringLiteral("%1 (%2)").arg(expansionName, QString::fromLatin1(m_repositories.repositories[latestExpansion].version));
    }
    return i18n("Unknown");
}

ProfileConfig *Profile::config() const
{
    return m_config;
}

bool Profile::isGamePathDefault() const
{
    return m_config->gamePath() == m_config->defaultGamePathValue();
}

QDir Profile::logDirectory() const
{
    const QDir dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    const QDir logDir = dataDir.absoluteFilePath(QStringLiteral("log"));
    return logDir.absoluteFilePath(m_uuid);
}

#include "moc_profile.cpp"

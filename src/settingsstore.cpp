#include "settingsstore.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <algorithm>

namespace {
constexpr int kSettingsSaveDelayMs = 300;
}

SettingsStore::SettingsStore(const QString &configDirectory, QObject *parent)
    : QObject(parent),
      m_configDir(configDirectory.isEmpty() ? defaultConfigDirectory() : configDirectory) {
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(kSettingsSaveDelayMs);
    connect(&m_saveTimer, &QTimer::timeout, this, [this] { saveNow(m_pending); });
}

SettingsStore::~SettingsStore() {
    flush();
}

QString SettingsStore::defaultConfigDirectory() {
    const QString xdgConfig = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (!xdgConfig.isEmpty())
        return xdgConfig + QStringLiteral("/gonzo-writer");
    return QDir::homePath() + QStringLiteral("/.config/gonzo-writer");
}

QString SettingsStore::settingsPath() const {
    return m_configDir + QStringLiteral("/settings.json");
}

AppSettings SettingsStore::load(qreal defaultFontSize, qreal minFontSize, qreal maxFontSize) const {
    AppSettings out;
    out.fontSize = defaultFontSize;
    out.spellCheckEnabled = true;

    QFile file(settingsPath());
    if (!file.open(QIODevice::ReadOnly))
        return out;
    const QJsonObject obj = QJsonDocument::fromJson(file.readAll()).object();
    if (obj.contains(QStringLiteral("fontSize"))) {
        out.fontSize = std::clamp(obj.value(QStringLiteral("fontSize")).toDouble(defaultFontSize),
                                  minFontSize, maxFontSize);
    }
    if (obj.contains(QStringLiteral("spellCheckEnabled")))
        out.spellCheckEnabled = obj.value(QStringLiteral("spellCheckEnabled")).toBool(true);
    return out;
}

void SettingsStore::scheduleSave(const AppSettings &settings) {
    m_pending = settings;
    m_saveTimer.start();
}

void SettingsStore::flush() {
    if (m_saveTimer.isActive()) {
        m_saveTimer.stop();
        saveNow(m_pending);
    }
}

void SettingsStore::saveNow(const AppSettings &settings) const {
    QDir().mkpath(m_configDir);
    QJsonObject obj;
    obj.insert(QStringLiteral("fontSize"), settings.fontSize);
    obj.insert(QStringLiteral("spellCheckEnabled"), settings.spellCheckEnabled);
    QSaveFile file(settingsPath());
    const QByteArray bytes = QJsonDocument(obj).toJson(QJsonDocument::Indented);
    if (file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size())
        file.commit();
}

#pragma once

#include <QObject>
#include <QString>
#include <QTimer>

struct AppSettings {
    qreal fontSize = 13.0;
    bool spellCheckEnabled = true;
};

// Persists user preferences (font size, spell check toggle) to settings.json
// with debounced atomic writes via QSaveFile.
class SettingsStore : public QObject {
    Q_OBJECT

public:
    explicit SettingsStore(const QString &configDirectory = {}, QObject *parent = nullptr);
    ~SettingsStore() override;

    static QString defaultConfigDirectory();
    QString settingsPath() const;

    AppSettings load(qreal defaultFontSize, qreal minFontSize, qreal maxFontSize) const;
    void scheduleSave(const AppSettings &settings);
    void flush();

private:
    void saveNow(const AppSettings &settings) const;

    QString m_configDir;
    AppSettings m_pending;
    QTimer m_saveTimer;
};

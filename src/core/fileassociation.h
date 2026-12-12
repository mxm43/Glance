#pragma once

#include <QObject>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QJSEngine;

namespace pv {

// Registers Glance as a handler for its supported image/video extensions in
// HKCU\Software\Classes (no administrator rights required) and guides the user
// to the Windows "Default apps" page, which is the only supported way to become
// the actual default on Windows 10/11.
class FileAssociation : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)

public:
    static FileAssociation *instance();
    static FileAssociation *create(QQmlEngine *engine, QJSEngine *jsEngine);

    Q_INVOKABLE int registerAll();
    Q_INVOKABLE int registerExtensions(const QStringList &suffixes);
    Q_INVOKABLE bool unregisterAll();
    Q_INVOKABLE int unregisterExtensions(const QStringList &suffixes);
    Q_INVOKABLE QStringList imageSuffixes() const;
    Q_INVOKABLE QStringList videoSuffixes() const;
    Q_INVOKABLE QStringList registeredSuffixes() const;
    Q_INVOKABLE bool isRegisteredFor(const QString &suffix) const;
    Q_INVOKABLE bool isDefaultFor(const QString &suffix) const;
    Q_INVOKABLE bool openDefaultAppsSettings();
    QString lastError() const { return m_lastError; }

    // Re-points existing registrations at the running executable when the
    // portable folder was moved or the executable renamed. No-op otherwise.
    void refreshRegisteredPaths();

signals:
    void lastErrorChanged();

private:
    explicit FileAssociation(QObject *parent = nullptr);

    static QString progIdForSuffix(const QString &suffix);
    bool registerProgId(const QString &progId, const QString &description, bool video);
    bool registerApplicationEntry();
    bool updateDefaultApplication(const QStringList &suffixes);
    void setLastError(const QString &error);
    void notifyShell();
    QString m_lastError;
};

} // namespace pv

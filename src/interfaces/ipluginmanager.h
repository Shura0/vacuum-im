#ifndef IPLUGINMANAGER_H
#define IPLUGINMANAGER_H

#include <QUrl>
#include <QObject>
#include <QUuid>
#include <QList>
#include <QLocale>
#include <QtPlugin>
#include <QDateTime>

class IPluginManager;

struct IPluginInfo
{
	QString name;
	QString description;
	QString version;
	QString author;
	QUrl homePage;
	QList<QUuid> implements;
	QList<QUuid> dependences;
	QList<QUuid> conflicts;
	// Set to false by a plugin which should be shipped but start disabled in a
	// profile that has no plugin settings yet. The plugin is still recorded in
	// plugins.xml (with enabled="false"), so it can be turned on in the plugin
	// setup dialog.
	bool enabledByDefault = true;
};

class IPlugin
{
public:
	virtual QObject *instance() =0;
	virtual QUuid pluginUuid() const =0;
	virtual void pluginInfo(IPluginInfo *APluginInfo) =0;
	virtual bool initConnections(IPluginManager *APluginManager, int &AInitOrder) =0;
	virtual bool initObjects() =0;
	virtual bool initSettings()=0;
	virtual bool startPlugin() =0;
};

class IPluginManager
{
public:
	virtual QObject *instance() =0;
	virtual QString version() const =0;
	virtual QString revision() const =0;
	virtual QDateTime revisionDate() const =0;
	virtual bool isShutingDown() const =0;
	virtual QString homePath() const =0;
	virtual void setHomePath(const QString &APath) =0;
	virtual QString cachePath() const = 0;
	virtual void setLocale(QLocale::Language ALanguage, QLocale::Country ACountry) =0;
	virtual IPlugin *pluginInstance(const QUuid &AUuid) const =0;
	virtual QList<IPlugin *> pluginInterface(const QString &AInterface = QString()) const =0;
	virtual const IPluginInfo *pluginInfo(const QUuid &AUuid) const =0;
	virtual QSet<QUuid> pluginDependencesOn(const QUuid &AUuid) const =0;
	virtual QSet<QUuid> pluginDependencesFor(const QUuid &AUuid) const =0;
public slots:
	virtual void quit() =0;
	virtual void restart() =0;
	virtual void delayShutdown() =0;
	virtual void continueShutdown() =0;
protected:
	virtual void aboutToQuit() =0;
	virtual void shutdownStarted() =0;
};

Q_DECLARE_INTERFACE(IPlugin,"Vacuum.Core.IPlugin/1.0");
Q_DECLARE_INTERFACE(IPluginManager,"Vacuum.Core.IPluginManager/1.2");

#endif

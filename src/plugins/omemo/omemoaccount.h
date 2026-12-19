#ifndef OMEMOACCOUNT_H
#define OMEMOACCOUNT_H

#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QUuid>

#include <interfaces/iaccountmanager.h>
#include <interfaces/ipepmanager.h>
#include <interfaces/istanzaprocessor.h>
#include <utils/jid.h>
#include <utils/stanza.h>

#include "omemocrypto.h"

class Omemo;
class IMessageStore;
class OmemoStore;

// Per-account OMEMO state: encrypted store, Signal sessions, PEP device list
// and bundle cache.  One object exists for every Vacuum account, but it only
// starts on an opened XMPP stream.
class OmemoAccount :
	public QObject,
	public IStanzaRequestOwner,
	public IPEPHandler
{
	Q_OBJECT
	Q_INTERFACES(IStanzaRequestOwner IPEPHandler)
public:
	OmemoAccount(Omemo *APlugin, IAccount *AAccount,
		IStanzaProcessor *AStanzaProcessor, IPEPManager *APepManager);
	virtual ~OmemoAccount();

	// IStanzaRequestOwner
	virtual QObject *instance() { return this; }
	virtual void stanzaRequestResult(const Jid &AStreamJid, const Stanza &AStanza);

	// IPEPHandler
	virtual bool processPEPEvent(const Jid &AStreamJid, const Stanza &AStanza);

	bool start(bool AInitializeTransport = true);
	void stop();
	void streamOpened(const Jid &AStreamJid);
	void streamClosed();
	bool isStarted() const { return FStarted; }

	QUuid accountId() const;
	Jid streamJid() const { return FStreamJid; }
	QString bareJid() const { return FStreamJid.bare(); }
	OmemoCrypto *crypto() const { return FCrypto; }
	OmemoStore *store() const { return FStore; }

	QList<quint32> devices(const QString &AJid) const;
	QList<quint32> encryptableDevices(const QString &AJid) const;
	bool isDeviceListKnown(const QString &AJid) const;
	bool hasDevices(const QString &AJid) const;
	bool hasEncryptableDevices(const QString &AJid) const;
	bool sessionsReady(const QString &AJid, bool AIgnoreFailed = false) const;
	bool isChatEnabled(const QString &AJid) const;
	void setChatEnabled(const QString &AJid, bool AEnabled);
	// Strict trust: only devices explicitly marked trusted may send to us.
	// Effective policy also includes the global OPV_OMEMO_GLOBAL_POLICY.
	bool isChatStrict(const QString &AJid) const;
	void setChatStrict(const QString &AJid, bool AStrict);
	int deviceTrust(const QString &AJid, quint32 ADeviceId) const;
	void setDeviceTrust(const QString &AJid, quint32 ADeviceId, int ATrustLevel);
	bool deviceIdentityChanged(const QString &AJid, quint32 ADeviceId) const;
	bool resetChangedIdentity(const QString &AJid, quint32 ADeviceId);
	QString deviceFingerprint(const QString &AJid, quint32 ADeviceId) const;
	QString ownFingerprint() const;
	// Label of this device, stored next to the encrypted identity
	QString deviceLabel() const;
	void setDeviceLabel(const QString &ALabel);
	// Drops all Signal ratchet states; sessions are rebuilt from the bundles
	void clearSessions();
	bool isOwnDevice(quint32 ADeviceId) const;
	// Clears the ratchet of one device only; trust and the identity are kept
	bool resetDeviceSession(const QString &AJid, quint32 ADeviceId);
	// Removes another own device from PEP and from the store.  Removing the
	// current device regenerates the identity (new id, keys and bundle).
	bool removeOwnDevice(quint32 ADeviceId, QString *AError = nullptr);
	bool regenerateIdentity(QString *AError = nullptr);

	// Returns true when the device list and every needed bundle are cached and
	// sessions have been established.  Missing data is requested in the
	// background; stateChanged() is emitted when it arrives.
	bool ensureSessions(const QString &AJid);
	bool ensureDeviceList(const QString &AJid);
	void refreshDeviceList(const QString &AJid);
	void fetchDeviceBundles(const QString &AJid);

	bool ensureSelfSession(QString *AError = nullptr);
	// AContactJid scopes the in-memory cache key of a bare stanza id (the
	// derivation lives in omemocachekey.h): stanza ids repeat across
	// conversations, so an unscoped entry could be read by another peer's
	// recovery. A bare id without a peer is not cached at all. Payload hashes
	// and "time:" keys carry their own scope and ignore the contact.
	void cacheMessage(const QString &AMessageId, const QByteArray &APlain,
		const Jid &AContactJid = Jid::null);
	// The SQL message store is consulted when the in-session cache misses:
	// archive copies of OMEMO messages reloaded after a restart recover their
	// plaintext from the persisted store rows instead of the (no longer
	// persisted) plaintext cache of the encrypted store.
	void setMessageStore(IMessageStore *AStore);
	// AContactJid scopes both the in-memory tier and the store read-through of
	// bare ids: stanza ids repeat across conversations, so an account-wide
	// match can return another peer's plaintext. Payload hashes and "time:"
	// keys carry their own scope.
	bool cachedMessage(const QString &AMessageId, QByteArray &APlain,
		const Jid &AContactJid = Jid::null) const;
	bool encryptMessage(const QString &ATargetJid, const QByteArray &APlain,
		QDomElement &AEncrypted, QString *AError = nullptr);
	bool decryptMessage(const QString &ASenderJid, const QDomElement &AEncrypted,
		QByteArray &APlain, QString *AError = nullptr);

	void publishOwnDevice();
	void refreshOwnBundle();

signals:
	void stateChanged(const QString &AJid);
	void error(const QString &AMessage);

private:
	enum RequestType
	{
		RequestDeviceList,
		RequestBundle,
		RequestNodeConfig,
		RequestNodeConfigSubmit
	};

	struct RequestInfo
	{
		RequestType type = RequestDeviceList;
		QString jid;
		quint32 deviceId = 0;
		QString node;
	};

	void parseDeviceList(const QDomElement &AItems, const QString &AJid);
	void parseBundle(const QDomElement &AItems, const QString &AJid, quint32 ADeviceId);
	bool parseNodeConfigAndMaybeSubmit(const QDomElement &AConfigure, const QString &ANode);

	void registerDevices(const QString &AJid, const QList<quint32> &ADevices);
	void publishDeviceList(const QList<quint32> &ADevices);
	bool publishPepItem(const QString &ANode, const QDomElement &AItem);
	bool publishBundle();
	void subscribeDeviceList(const QString &AJid);
	void configureNodeOpen(const QString &ANode);

	bool requestDeviceList(const QString &AJid);
	bool requestBundle(const QString &AJid, quint32 ADeviceId);
	bool requestNodeConfig(const QString &ANode);
	bool submitNodeConfig(const QString &ANode, const QDomElement &AForm);
	bool sendPubsubItemsRequest(const Jid &ATo, const QString &ANode,
		RequestType AType, const QString &AJid, quint32 ADeviceId);
	bool sendPubsubRequest(const Jid &ATo, const QDomElement &APayload,
		RequestType AType, const QString &AJid, quint32 ADeviceId, const QString &ANode);

	QString bundleNode(quint32 ADeviceId) const;
	QString bundleCacheKey(const QString &AJid, quint32 ADeviceId) const;
	bool isOwnJid(const QString &AJid) const;

private:

private:
	Omemo *FPlugin;
	IAccount *FAccount;
	IStanzaProcessor *FStanzaProcessor;
	IPEPManager *FPepManager;
	IMessageStore *FMessageStore;
	Jid FStreamJid;
	QString FStorePath;
	OmemoStore *FStore;
	OmemoCrypto *FCrypto;
	int FPepHandler;
	bool FStarted;

	QHash<QString, QList<quint32> > FDeviceLists;
	QHash<QString, qint64> FDeviceListTimes;
	QSet<QString> FKnownDeviceLists;
	QHash<QString, QHash<quint32, OmemoCrypto::PreKeyBundle> > FBundles;
	QHash<QString, RequestInfo> FRequests;
	QSet<QString> FPendingDeviceLists;
	QSet<QString> FFailedDeviceLists;
	QSet<QString> FPendingBundles;
	QSet<QString> FFailedBundles;
	QSet<QString> FSubscriptions;
	QSet<QString> FConfiguringNodes;
	bool FPublishingDeviceList;
	bool FPublishingBundle;
};

#endif // OMEMOACCOUNT_H

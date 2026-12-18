#ifndef MESSAGEARCHIVER_H
#define MESSAGEARCHIVER_H

#include <QPair>
#include <QObject>
#include <QList>
#include <QSet>
#include <QUuid>
#include <QMultiMap>
#include <interfaces/ipluginmanager.h>
#include <interfaces/imessagearchiver.h>
#include <interfaces/imessagewidgets.h>
#include <interfaces/imessagestylemanager.h>
#include <interfaces/imessageprocessor.h>
#include <interfaces/ixmppstreammanager.h>
#include <interfaces/istanzaprocessor.h>
#include <interfaces/ioptionsmanager.h>
#include <interfaces/idataforms.h>
#include <interfaces/iaccountmanager.h>
#include <interfaces/irostersview.h>
#include <interfaces/imultiuserchat.h>
#include <interfaces/irostermanager.h>
#include <interfaces/iendtoendencryption.h>
#include <interfaces/irecentcontacts.h>
#include "archiveviewwindow.h"

struct RemoveRequest {
	XmppError lastError;
	IArchiveRequest request;
	QList<IArchiveEngine *> engines;
};

struct MessagesRequest {
	Jid streamJid;
	XmppError lastError;
	IArchiveRequest request;
	QList<IArchiveHeader> headers;
	IArchiveCollectionBody body;
};

struct HeadersRequest {
	XmppError lastError;
	IArchiveRequest request;
	QList<IArchiveEngine *> engines;
	QMap<IArchiveEngine *,QList<IArchiveHeader> > headers;
};

struct CollectionRequest {
	Jid streamJid;
	IArchiveEngine *engine;
	XmppError lastError;
	IArchiveCollection collection;
};

struct ArchiveSyncState {
	// The forward pass catches up with the messages that arrived since the last
	// synchronization, the backfill walk goes backwards through the older part
	// of the server archive and resumes where the previous session stopped.
	enum Phase {
		Forward,
		Backfill
	};
	IArchiveEngine *engine;
	Phase phase;
	QString headersId;
	int pendingCollections;
	int collectionsCount;
	int messagesCount;
	int totalMessages;
	int passesCount;
	QDateTime previousNewest;
	QDateTime previousOldest;
	QDateTime newest;
	QDateTime oldest;
	QDateTime passNewest;
	QDateTime passOldest;
	QDateTime passEnd;
	QDateTime gapStop;
	QDateTime pendingNewest;
	bool endReached;
	bool failed;
	QMap<Jid,QDateTime> recentContacts;
	QMap<Jid,QSet<QString> > knownIds;
	ArchiveSyncState() {
		engine = NULL;
		phase = Backfill;
		pendingCollections = 0;
		collectionsCount = 0;
		messagesCount = 0;
		totalMessages = 0;
		passesCount = 0;
		endReached = false;
		failed = false;
	}
};

class MessageArchiver :
	public QObject,
	public IPlugin,
	public IMessageArchiver,
	public IStanzaHandler,
	public IOptionsDialogHolder
{
	Q_OBJECT;
	Q_INTERFACES(IPlugin IMessageArchiver IStanzaHandler IOptionsDialogHolder);
	Q_PLUGIN_METADATA(IID "org.vacuum-im.plugins.MessageArchiver");
public:
	MessageArchiver();
	~MessageArchiver();
	//IPlugin
	virtual QObject *instance() { return this; }
	virtual QUuid pluginUuid() const { return QUuid(MESSAGEARCHIVER_UUID); }
	virtual void pluginInfo(IPluginInfo *APluginInfo);
	virtual bool initConnections(IPluginManager *APluginManager, int &AInitOrder);
	virtual bool initObjects();
	virtual bool initSettings();
	virtual bool startPlugin()  { return true; }
	//IStanzaHandler
	virtual bool stanzaReadWrite(int AHandlerId, const Jid &AStreamJid, Stanza &AStanza, bool &AAccept);
	//IOptionsHolder
	virtual QMultiMap<int, IOptionsDialogWidget *> optionsDialogWidgets(const QString &ANodeId, QWidget *AParent);
	//IMessageArchiver
	virtual bool isReady(const Jid &AStreamJid) const;
	virtual QString archiveDirPath(const Jid &AStreamJid = Jid::null) const;
	virtual QWidget *showArchiveWindow(const QMultiMap<Jid,Jid> &AAddresses);
  //Preferences
	virtual bool isArchivingAllowed(const Jid &AStreamJid, const Jid &AItemJid, const QString &AThreadId) const;
	virtual IArchiveStreamPrefs archivePrefs(const Jid &AStreamJid) const;
	virtual IArchiveItemPrefs archiveItemPrefs(const Jid &AStreamJid, const Jid &AItemJid, const QString &AThreadId = QString()) const;
	//Direct Archiving
	virtual bool submitMessage(const Jid &AStreamJid, const Message &AMessage, bool ADirectionIn, int ASource);
	virtual bool saveMessage(const Jid &AStreamJid, const Jid &AItemJid, const Message &AMessage);
	virtual bool saveNote(const Jid &AStreamJid, const Jid &AItemJid, const QString &ANote, const QString &AThreadId = QString());
	//Archive Management
	virtual QString loadMessages(const Jid &AStreamJid, const IArchiveRequest &ARequest);
	virtual QString loadHeaders(const Jid &AStreamJid, const IArchiveRequest &ARequest);
	virtual QString loadCollection(const Jid &AStreamJid, const IArchiveHeader &AHeader);
	virtual QString removeCollections(const Jid &AStreamJid, const IArchiveRequest &ARequest);
	//Utilities
	virtual void elementToCollection(const Jid &AStreamJid, const QDomElement &AChatElem, IArchiveCollection &ACollection) const;
	virtual void collectionToElement(const IArchiveCollection &ACollection, QDomElement &AChatElem, const QString &ASaveMode) const;
	//Handlers
	virtual void insertArchiveHandler(int AOrder, IArchiveHandler *AHandler);
	virtual void removeArchiveHandler(int AOrder, IArchiveHandler *AHandler);
	//Engines
	virtual quint32 totalCapabilities(const Jid &AStreamJid) const;
	virtual QList<IArchiveEngine *> archiveEngines() const;
	virtual IArchiveEngine *findArchiveEngine(const QUuid &AId) const;
	virtual bool isArchiveEngineEnabled(const QUuid &AId) const;
	virtual void setArchiveEngineEnabled(const QUuid &AId, bool AEnabled);
	virtual void registerArchiveEngine(IArchiveEngine *AEngine);
signals:
	//Common Requests
	void requestCompleted(const QString &AId);
	void requestFailed(const QString &AId, const XmppError &AError);
	//Archive Preferences
	void archivePrefsOpened(const Jid &AStreamJid);
	void archivePrefsChanged(const Jid &AStreamJid);
	void archivePrefsClosed(const Jid &AStreamJid);
	//Archive Management
	void messagesLoaded(const QString &AId, const IArchiveCollectionBody &ABody);
	void headersLoaded(const QString &AId, const QList<IArchiveHeader> &AHeaders);
	void collectionLoaded(const QString &AId, const IArchiveCollection &ACollection);
	void collectionsRemoved(const QString &AId, const IArchiveRequest &ARequest);
	//Engines
	void totalCapabilitiesChanged(const Jid &AStreamJid);
	void archiveEngineRegistered(IArchiveEngine *AEngine);
	void archiveEngineEnableChanged(const QUuid &AId, bool AEnabled);
protected:
	QString archiveFilePath(const Jid &AStreamJid, const QString &AFileName) const;
protected:
	void openArchiveState(const Jid &AStreamJid);
	void loadPendingMessages(const Jid &AStreamJid);
	void savePendingMessages(const Jid &AStreamJid);
	void processPendingMessages(const Jid &AStreamJid);
	bool prepareMessage(const Jid &AStreamJid, Message &AMessage, bool ADirectionIn);
	bool processMessage(const Jid &AStreamJid, const Message &AMessage, bool ADirectionIn, bool AForceSave = false);
	bool saveMessageInternal(const Jid &AStreamJid, const Jid &AItemJid, const Message &AMessage, bool AForceSave, int ASource);
protected:
	IArchiveEngine *findEngineByCapability(const Jid &AStreamJid, quint32 ACapability) const;
	QMultiMap<int, IArchiveEngine *> engineOrderByCapability(const Jid &AStreamJid, quint32 ACapability) const;
protected:
	void processMessagesRequest(const QString &ALocalId, MessagesRequest &ARequest);
	void processHeadersRequest(const QString &ALocalId, HeadersRequest &ARequest);
	void processCollectionRequest(const QString &ALocalId, CollectionRequest &ARequest);
	void processRemoveRequest(const QString &ALocalId, RemoveRequest &ARequest);
protected:
	bool isSelectionAccepted(const QList<IRosterIndex *> &ASelected) const;
	Menu *createContextMenu(const QStringList &AStreams, const QStringList &AContacts, QWidget *AParent) const;
private:
	void saveCollectionMessages(const Jid &AStreamJid, const IArchiveCollection &ACollection, QMap<Jid,QSet<QString> > *AKnownIds = NULL, bool AForceSave = false);
	void trySyncServerArchive(const Jid &AStreamJid);
	void startSyncPass(const Jid &AStreamJid);
	void processSyncHeaders(const Jid &AStreamJid, const QList<IArchiveHeader> &AHeaders);
	void processSyncCollection(const Jid &AStreamJid, const IArchiveCollection &ACollection);
	void syncPassFinished(const Jid &AStreamJid);
	void finishSyncServerArchive(const Jid &AStreamJid, const XmppError &AError = XmppError());
	void clearSyncServerArchive(const Jid &AStreamJid);
	IArchiveEngine *findServerArchiveEngine(const Jid &AStreamJid) const;
	bool loadArchiveSyncState(const Jid &AStreamJid, IArchiveEngine *AEngine, QDateTime &ANewest, QDateTime &AOldest, bool &AEndReached) const;
	void saveArchiveSyncState(const Jid &AStreamJid, IArchiveEngine *AEngine, const ArchiveSyncState &ASync) const;
protected slots:
	void onEngineCapabilitiesChanged(const Jid &AStreamJid);
	void onEngineRequestFailed(const QString &AId, const XmppError &AError);
	void onEngineHeadersLoaded(const QString &AId, const QList<IArchiveHeader> &AHeaders);
	void onEngineCollectionLoaded(const QString &AId, const IArchiveCollection &ACollection);
	void onEngineCollectionsRemoved(const QString &AId, const IArchiveRequest &ARequest);
	void onEndToEndEncryptionDestroyed(QObject *AObject);
	void onSelfRequestFailed(const QString &AId, const XmppError &AError);
	void onSelfHeadersLoaded(const QString &AId, const QList<IArchiveHeader> &AHeaders);
	void onSelfCollectionLoaded(const QString &AId, const IArchiveCollection &ACollection);
protected slots:
	void onXmppStreamOpened(IXmppStream *AXmppStream);
	void onXmppStreamClosed(IXmppStream *AXmppStream);
	void onShortcutActivated(const QString &AId, QWidget *AWidget);
	void onRostersViewIndexMultiSelection(const QList<IRosterIndex *> &ASelected, bool &AAccepted);
	void onRostersViewIndexContextMenu(const QList<IRosterIndex *> &AIndexes, quint32 ALabelId, Menu *AMenu);
	void onMultiUserContextMenu(IMultiUserChatWindow *AWindow, IMultiUser *AUser, Menu *AMenu);
	void onShowArchiveWindowByAction(bool);
	void onShowArchiveWindowByToolBarAction(bool);
	void onToolBarWidgetCreated(IMessageToolBarWidget *AWidget);
	void onOptionsChanged(const OptionsNode &ANode);
private:
	IPluginManager *FPluginManager;
	IXmppStreamManager *FXmppStreamManager;
	IStanzaProcessor *FStanzaProcessor;
	IOptionsManager *FOptionsManager;
	IAccountManager *FAccountManager;
	IDataForms *FDataForms;
	IRostersViewPlugin *FRostersViewPlugin;
	IMessageWidgets *FMessageWidgets;
	IMultiUserChatManager *FMultiChatManager;
	IEndToEndEncryption *FEndToEndEncryption;
	IRecentContacts *FRecentContacts;
private:
	QMap<Jid,int> FSHIMessageIn;
	QMap<Jid,int> FSHIMessageOut;
private:
	QHash<QString,QString> FRequestId2LocalId;
	QMap<QString,RemoveRequest> FRemoveRequests;
	QMap<QString,HeadersRequest> FHeadersRequests;
	QMap<QString,CollectionRequest> FCollectionRequests;
	QMap<QString,MessagesRequest> FMesssagesRequests;
private:
	mutable QString FArchiveDirPath;
	// The per-stream archiving state: opened when the stream opens, closed when
	// it closes. The prefs protocol of XEP-0136 is gone, so the defaults below
	// are the only values the stream prefs ever have; they only keep the
	// IArchiveItemPrefs resolution used by the local file archive working.
	QMap<Jid,IArchiveStreamPrefs> FArchivePrefs;
	QMap<Jid,QList< QPair<Message,bool> > > FPendingMessages;
private:
	QMap<QUuid,IArchiveEngine *> FArchiveEngines;
	QMultiMap<int,IArchiveHandler *> FArchiveHandlers;
private:
	QMap<Jid,ArchiveSyncState> FArchiveSyncs;
	QMap<QString,Jid> FSyncHeaders;
	QMap<QString,Jid> FSyncCollections;
};

#endif // MESSAGEARCHIVER_H

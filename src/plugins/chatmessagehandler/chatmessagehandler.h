#ifndef CHATMESSAGEHANDLER_H
#define CHATMESSAGEHANDLER_H

#define CHATMESSAGEHANDLER_UUID "{b60cc0e4-8006-4909-b926-fcb3cbc506f0}"

#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QObject>
#include <interfaces/ipluginmanager.h>
#include <interfaces/imessageprocessor.h>
#include <interfaces/imessagewidgets.h>
#include <interfaces/imessagestylemanager.h>
#include <interfaces/imessagearchiver.h>
#include <interfaces/imessagestore.h>
#include <definitions/messagestoredefs.h>
#include <interfaces/inotifications.h>
#include <interfaces/ioptionsmanager.h>
#include <interfaces/istatusicons.h>
#include <interfaces/irostersview.h>
#include <interfaces/imainwindow.h>
#include <interfaces/irostersmodel.h>
#include <interfaces/irostermanager.h>
#include <interfaces/ipresencemanager.h>
#include <interfaces/ivcardmanager.h>
#include <interfaces/iavatars.h>
#include <interfaces/iaccountmanager.h>
#include <interfaces/iendtoendencryption.h>
#include <interfaces/istatuschanger.h>
#include <interfaces/ixmppuriqueries.h>
#include <interfaces/irecentcontacts.h>

struct WindowStatus {
	QDateTime startTime;
	QDateTime lastMessageTime;
	QDateTime createTime;
	QDate lastDateSeparator;
	// Recently displayed messages, used to filter out the copies returned by
	// the server archive after a reconnection that were already shown live.
	QList<Message> lastMessages;
	// Oldest message that arrived while the window was inactive and produced
	// a notification. It is kept until the view is scrolled to it.
	QDateTime firstUnreadTime;
	// Document position where each shown message starts, in display order.
	QList<QPair<QDateTime,int> > messagePositions;
	// Message ids in display order, for views with one row per message.
	QList< QPair<QDateTime,QString> > rowMessageIds;
};

struct WindowContent {
	QString html;
	IMessageStyleContentOptions options;
};

class ChatMessageHandler :
	public QObject,
	public IPlugin,
	public IXmppUriHandler,
	public IMessageHandler,
	public IRostersClickHooker,
	public IMessageEditSendHandler
{
	Q_OBJECT;
	Q_INTERFACES(IPlugin IXmppUriHandler IMessageHandler IRostersClickHooker IMessageEditSendHandler);
	Q_PLUGIN_METADATA(IID "org.vacuum-im.plugins.ChatMessageHandler");
public:
	ChatMessageHandler();
	~ChatMessageHandler();
	//IPlugin
	virtual QObject *instance() { return this; }
	virtual QUuid pluginUuid() const { return QUuid(CHATMESSAGEHANDLER_UUID); }
	virtual void pluginInfo(IPluginInfo *APluginInfo);
	virtual bool initConnections(IPluginManager *APluginManager, int &AInitOrder);
	virtual bool initObjects();
	virtual bool initSettings();
	virtual bool startPlugin() { return true; }
	//IMessageEditSendHandler
	virtual bool messageEditSendPrepare(int AOrder, IMessageEditWidget *AWidget);
	virtual bool messageEditSendProcesse(int AOrder, IMessageEditWidget *AWidget);
	//IMessageHandler
	virtual bool messageCheck(int AOrder, const Message &AMessage, int ADirection);
	virtual bool messageDisplay(const Message &AMessage, int ADirection);
	virtual INotification messageNotify(INotifications *ANotifications, const Message &AMessage, int ADirection);
	virtual IMessageWindow *messageShowNotified(int AMessageId);
	virtual IMessageWindow *messageGetWindow(const Jid &AStreamJid, const Jid &AContactJid, Message::MessageType AType);
	//IRostersClickHooker
	virtual bool rosterIndexSingleClicked(int AOrder, IRosterIndex *AIndex, const QMouseEvent *AEvent);
	virtual bool rosterIndexDoubleClicked(int AOrder, IRosterIndex *AIndex, const QMouseEvent *AEvent);
	//IXmppUriHandler
	virtual bool xmppUriOpen(const Jid &AStreamJid, const Jid &AContactJid, const QString &AAction, const QMultiMap<QString, QString> &AParams);
protected:
	IMessageChatWindow *showWindow(const Jid &AStreamJid, const Jid &AContactJid);
	IMessageChatWindow *getWindow(const Jid &AStreamJid, const Jid &AContactJid);
	IMessageChatWindow *findWindow(const Jid &AStreamJid, const Jid &AContactJid) const;
	bool pinHistoryRequest(const Jid &AStreamJid, IArchiveRequest &ARequest) const;
	void saveLastChatWindow(IMessageChatWindow *AWindow);
	void clearLastChatWindow(const Jid &AStreamJid, const Jid &AContactJid, bool AIgnoreShutdown = false);
	void updateWindow(IMessageChatWindow *AWindow);
	void removeNotifiedMessages(IMessageChatWindow *AWindow);
	void showHistory(IMessageChatWindow *AWindow);
	void requestHistory(IMessageChatWindow *AWindow);
	void requestCatchUpHistory(IMessageChatWindow *AWindow);
	void appendHistoryMessages(IMessageChatWindow *AWindow, const QList<Message> &AMessages);
	void setMessageStyle(IMessageChatWindow *AWindow);
	void showDateSeparator(IMessageChatWindow *AWindow, const QDateTime &ADateTime);
	void fillContentOptions(const Jid &AStreamJid, const Jid &AContactJid, IMessageStyleContentOptions &AOptions) const;
	void showStyledStatus(IMessageChatWindow *AWindow, const QString &AMessage, bool ADontSave=false, const QDateTime &ATime=QDateTime::currentDateTime());
	void showStyledMessage(IMessageChatWindow *AWindow, const Message &AMessage);
	void scrollToFirstUnread(IMessageChatWindow *AWindow);
	bool isSelectionAccepted(const QList<IRosterIndex *> &ASelected) const;
	QMap<Jid, QList<Jid> > getSortedAddresses(const QMultiMap<Jid,Jid> &AAddresses) const;
	void selectBestAddress(IMessageChatWindow *AWindow);
	Jid activeStreamForBare(const Jid &ABareJid) const;
protected slots:
	// Emitted when the end-to-end encryption plugin is being destroyed
	void onEndToEndEncryptionDestroyed(QObject *AObject);
	void onWindowActivated();
	void onMainWindowFirstShown();
	void onActiveStreamAppended(const Jid &AStreamJid);
	void onWindowClosed();
	void onWindowDestroyed();
	void onWindowAddressChanged();
	void onWindowAvailAddressesChanged();
	void onWindowAddressMenuRequested(Menu *AMenu);
	void onWindowContextMenuRequested(Menu *AMenu);
	void onWindowToolTipsRequested(QMap<int,QString> &AToolTips);
	void onWindowNotifierActiveNotifyChanged(int ANotifyId);
	void onWindowContentAppended(const QString &AHtml, const IMessageStyleContentOptions &AOptions);
	void onWindowMessageStyleOptionsChanged(const IMessageStyleOptions &AOptions, bool ACleared);
protected slots:
	void onStatusIconsChanged();
	void onAvatarChanged(const Jid &AContactJid);
	void onRosterItemReceived(IRoster *ARoster, const IRosterItem &AItem, const IRosterItem &ABefore);
	void onPresenceItemReceived(IPresence *APresence, const IPresenceItem &AItem, const IPresenceItem &ABefore);
protected slots:
	void onShowWindowAction(bool);
	void onClearWindowAction(bool);
	void onChangeWindowAddressAction();
	void onActiveStreamRemoved(const Jid &AStreamJid);
	void onShortcutActivated(const QString &AId, QWidget *AWidget);
	void onMessageChatWindowCreated(IMessageChatWindow *AWindow);
	void onArchivePrefsOpened(const Jid &AStreamJid);
	void onArchivePrefsClosed(const Jid &AStreamJid);
	void onCatchUpTimerTimeout();
	void onArchiveRequestFailed(const QString &AId, const XmppError &AError);
	void onArchiveMessagesLoaded(const QString &AId, const IArchiveCollectionBody &ABody);
	void onRostersViewIndexContextMenu(const QList<IRosterIndex *> &AIndexes, quint32 ALabelId, Menu *AMenu);
	void onStyleOptionsChanged(const IMessageStyleOptions &AOptions, int AMessageType, const QString &AContext);
	bool isStoredCorrectionReplay(const Jid &AStreamJid, const Jid &AContactJid, const Message &AMessage) const;
private:
	IAvatars *FAvatars;
	IMessageWidgets *FMessageWidgets;
	IMessageProcessor *FMessageProcessor;
	IMessageStyleManager *FMessageStyleManager;
	IRosterManager *FRosterManager;
	IPresenceManager *FPresenceManager;
	IMessageArchiver *FMessageArchiver;
	IMessageStore *FMessageStore;
	QUuid FMessageStoreEngineId;
	IRostersView *FRostersView;
	IMainWindowPlugin *FMainWindowPlugin;
	IRostersModel *FRostersModel;
	IStatusIcons *FStatusIcons;
	IStatusChanger *FStatusChanger;
	INotifications *FNotifications;
	IAccountManager *FAccountManager;
	IXmppUriQueries *FXmppUriQueries;
	IRecentContacts *FRecentContacts;
	IEndToEndEncryption *FEndToEndEncryption;
	IPluginManager *FPluginManager;
private:
	QList<IMessageChatWindow *> FWindows;
	QMap<IMessageChatWindow *, QTimer *> FDestroyTimers;
	QMultiMap<IMessageChatWindow *, int> FNotifiedMessages;
	QMap<IMessageChatWindow *, WindowStatus> FWindowStatus;
private:
	QMap<QString, IMessageChatWindow *> FHistoryRequests;
	QMap<QString, IMessageChatWindow *> FCatchUpRequests;
	// Requests pinned to the SQL store: their answer is already ordered by
	// (archive timestamp, row id), so it must not be re-sorted by timestamp.
	QSet<QString> FPinnedHistoryRequests;
	QSet<IMessageChatWindow *> FStoreOrderedHistories;
	QMap<IMessageChatWindow *, QList<Message> > FPendingMessages;
	QMap<IMessageChatWindow *, QList<WindowContent> > FPendingContent;
	QMap<IMessageChatWindow *, IArchiveCollectionBody> FHistoryMessages;
private:
	QTimer FCatchUpTimer;
	QSet<Jid> FCatchUpStreams;
private:
	// The last chat is restored before the account is connected: the stream
	// JID of the previous session carries a resource which does not exist
	// anymore, the window has to be rebound when the stream comes up.
	Jid FLastChatStreamBare;
	Jid FLastChatContact;
	QPointer<QWidget> FLastChatPage;
};

#endif // CHATMESSAGEHANDLER_H

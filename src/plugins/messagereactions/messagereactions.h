#ifndef MESSAGEREACTIONS_H
#define MESSAGEREACTIONS_H

#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QHash>
#include <QList>
#include <QStringList>
#include <QTimer>

#include <interfaces/ipluginmanager.h>
#include <interfaces/imessageprocessor.h>
#include <interfaces/imessagestylemanager.h>
#include <interfaces/imessagewidgets.h>
#include <interfaces/iservicediscovery.h>
#include <interfaces/ioptionsmanager.h>
#include <utils/jid.h>
#include <utils/message.h>
#include <utils/options.h>

class QTextBrowser;
class Menu;
class IMultiUserChatManager;
class IMultiUserChatWindow;
class IStanzaProcessor;

#define MESSAGEREACTIONS_UUID "{34D490E2-0C91-4FD5-8E30-1B44727D7BA3}"

// XEP-0444 Message Reactions.
//
// Incoming <message> stanzas carrying <reactions xmlns='urn:xmpp:reactions:0'
// id='...'> are collected per chat and per target message. The reactions of
// one sender always replace the previous set of that sender, an empty
// <reactions/> element removes them. The summarized result (emoji and the
// number of senders) is shown as a row of chips under the message body: the
// plugin contributes an invisible anchor to the reserved %contentSlot:marks%
// slot while the message is rendered, and replaces the table which follows
// the anchor when a newer reaction arrives.
//
// The user adds a reaction from the message view context menu or from the
// plus chip of the reaction row. The complete set of the user is sent in one
// <reactions/> element and applied optimistically, an error answer reverts it.
//
// The state is kept in a file, because a reaction arrives as a separate
// stanza after the message was stored and must be restored when the chat
// history is rendered again.
class MessageReactions :
	public QObject,
	public IPlugin,
	public IMessageEditor,
	public IMessageStyleHandler,
	public IMessageViewUrlHandler,
	public IOptionsDialogHolder
{
	Q_OBJECT;
	Q_INTERFACES(IPlugin IMessageEditor IMessageStyleHandler IMessageViewUrlHandler IOptionsDialogHolder);
	Q_PLUGIN_METADATA(IID "org.vacuum-im.plugins.MessageReactions");
public:
	MessageReactions();
	~MessageReactions();
	//IPlugin
	virtual QObject *instance() { return this; }
	virtual QUuid pluginUuid() const { return QUuid(MESSAGEREACTIONS_UUID); }
	virtual void pluginInfo(IPluginInfo *APluginInfo);
	virtual bool initConnections(IPluginManager *APluginManager, int &AInitOrder);
	virtual bool initObjects();
	virtual bool initSettings();
	virtual bool startPlugin() { return true; }
	//IMessageEditor
	virtual bool messageReadWrite(int AOrder, const Jid &AStreamJid, Message &AMessage, int ADirection);
	//IMessageStyleHandler
	virtual bool messageStyleContentInsert(int AOrder, QWidget *AWidget, const QString &AHtml, QString &AModifiedHtml, const IMessageStyleContentOptions &AOptions);
	virtual QString messageStyleContentSlot(int AOrder, QWidget *AWidget, const QString &ASlotName, bool ASlotInTemplate, const IMessageStyleContentOptions &AOptions);
	//IMessageViewUrlHandler
	virtual bool messageViewUrlOpen(int AOrder, IMessageViewWidget *AWidget, const QUrl &AUrl);
	//IOptionsDialogHolder
	virtual QMultiMap<int, IOptionsDialogWidget *> optionsDialogWidgets(const QString &ANodeId, QWidget *AParent);
protected:
	struct MessageEntry
	{
		qint64 time = 0;
		QHash<QString, QStringList> senders; // sender id -> reactions of that sender
		QStringList emojiOrder;              // first seen order, keeps the summary stable
	};
	struct ReactionAnchor
	{
		QPointer<QTextBrowser> browser;
		QString messageId;
		QString token;
		bool outgoing;
	};
	struct PendingSend
	{
		QString chatKey;
		QString messageId;
		QString ownSenderId;
		QStringList previous;
		qint64 time;
	};
protected:
	bool isEnabled() const;
	void updateDiscoFeature();
	// XEP-0359 <origin-id/> may be used by the peers as the reaction target
	void rememberOriginId(const Jid &AStreamJid, const Message &AMessage, int ADirection);
	QString resolveMessageId(const QString &AChatKey, const QString &AMessageId) const;
	bool parseReactionStanza(const Jid &AStreamJid, const Message &AMessage, int ADirection,
		QString &AChatKey, QString &AMessageId, QString &ASenderId, QStringList &AEmojis) const;
	void applyReactions(const QString &AChatKey, const QString &AMessageId, const QString &ASenderId, const QStringList &AEmojis);
	QString reactionHtml(const QString &AChatKey, const QString &AMessageId, const QString &AOwnSenderId, bool ACanReact) const;
	// Style document binding
	IMessageWindow *windowForStyleWidget(QWidget *AStyleWidget) const;
	QString chatKeyForStyleWidget(QWidget *AStyleWidget) const;
	QString newAnchorToken();
	void pruneAnchors();
	void patchReactions(QTextBrowser *ABrowser, const QString &AMessageId, const QString &AChatKey, const QString &AOwnSenderId);
	void patchChat(const Jid &AStreamJid, const Jid &AContactJid, const QString &AMessageId);
	void refreshOpenWindows();
	// Message view: reactions of the user
	IMessageWindow *windowForViewWidget(IMessageViewWidget *AWidget) const;
	IMessageWindow *findWindowForPage(QWidget *APage) const;
	static bool isGroupChatWindow(IMessageWindow *AWindow);
	QString chatKeyForWindow(IMessageWindow *AWindow) const;
	QString ownSenderId(IMessageWindow *AWindow) const;
	bool messageAtPosition(IMessageViewWidget *AWidget, const QPoint &APosition, QString &AMessageId, bool &AOutgoing) const;
	QString targetIdForMessage(const QString &AChatKey, const QString &AMessageId) const;
	QStringList ownReactions(const QString &AChatKey, const QString &AMessageId, const QString &AOwnSenderId) const;
	void addReactionMenu(Menu *AMenu, IMessageWindow *AWindow, const QString &AMessageId, bool AAsSubmenu);
	void sendReaction(IMessageWindow *AWindow, const QString &AMessageId, const QStringList &AEmojis);
	void rememberRecentReaction(const QString &AEmoji);
	QStringList recentReactions() const;
	void watchWindow(IMessageWindow *AWindow);
	void revertPendingSend(const Message &AMessage);
	// Persistent state
	QString stateFilePath() const;
	void loadState();
	void scheduleStateSave();
	void saveState() const;
	void pruneState();
	static QString chatKey(const Jid &AStreamJid, const Jid &AContactJid);
protected slots:
	void onOptionsChanged(const OptionsNode &ANode);
	void onChatWindowCreated(IMessageChatWindow *AWindow);
	void onMultiChatWindowCreated(IMultiUserChatWindow *AWindow);
	void onViewContextMenu(const QPoint &APosition, Menu *AMenu);
	void onReactionActionTriggered();
	void onCustomReactionTriggered();
	void onRemoveReactionTriggered();
private:
	IPluginManager *FPluginManager;
	IMessageProcessor *FMessageProcessor;
	IStanzaProcessor *FStanzaProcessor;
	IMessageWidgets *FMessageWidgets;
	IMultiUserChatManager *FMultiUserChats;
	IServiceDiscovery *FDiscovery;
	IOptionsManager *FOptionsManager;
private:
	bool FStateLoaded;
	quint64 FTokenSeed;
	QHash<QString, QHash<QString, MessageEntry> > FReactions;
	QHash<QString, QHash<QString, QString> > FAliases;
	QHash<QString, PendingSend> FPendingSends;
	QList<ReactionAnchor> FAnchors;
	QStringList FRecent;
	QPointer<QWidget> FMenuWindow;
	QString FMenuMessageId;
	QTimer FSaveTimer;
};

#endif // MESSAGEREACTIONS_H

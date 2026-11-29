#ifndef MESSAGEREACTIONS_H
#define MESSAGEREACTIONS_H

#include <QObject>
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
class IMultiUserChatManager;

#define MESSAGEREACTIONS_UUID "{34D490E2-0C91-4FD5-8E30-1B44727D7BA3}"

// XEP-0444 Message Reactions, receiving side.
//
// Incoming <message> stanzas carrying <reactions xmlns='urn:xmpp:reactions:0'
// id='...'> are collected per chat and per target message. The reactions of
// one sender always replace the previous set of that sender, an empty
// <reactions/> element removes them. The summarized result (emoji and the
// number of senders) is shown on a line under the message body: the plugin
// contributes an invisible anchor pair to the reserved %contentSlot:marks%
// slot while the message is rendered, and rewrites the text between the
// anchors when a newer reaction arrives.
//
// The state is kept in a file, because a reaction arrives as a separate
// stanza after the message was stored and must be restored when the chat
// history is rendered again.
class MessageReactions :
	public QObject,
	public IPlugin,
	public IMessageEditor,
	public IMessageStyleHandler,
	public IOptionsDialogHolder
{
	Q_OBJECT;
	Q_INTERFACES(IPlugin IMessageEditor IMessageStyleHandler IOptionsDialogHolder);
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
		QString startToken;
		QString endToken;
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
	QString reactionHtml(const QString &AChatKey, const QString &AMessageId) const;
	// Style document binding
	QString chatKeyForStyleWidget(QWidget *AStyleWidget) const;
	QString newAnchorToken(bool AEnd);
	void pruneAnchors();
	void patchReactions(QTextBrowser *ABrowser, const QString &AMessageId, const QString &AHtml);
	void patchChat(const Jid &AStreamJid, const Jid &AContactJid, const QString &AMessageId);
	void refreshOpenWindows();
	// Persistent state
	QString stateFilePath() const;
	void loadState();
	void scheduleStateSave();
	void saveState() const;
	void pruneState();
	static QString chatKey(const Jid &AStreamJid, const Jid &AContactJid);
protected slots:
	void onOptionsChanged(const OptionsNode &ANode);
private:
	IPluginManager *FPluginManager;
	IMessageProcessor *FMessageProcessor;
	IMessageWidgets *FMessageWidgets;
	IMultiUserChatManager *FMultiUserChats;
	IServiceDiscovery *FDiscovery;
	IOptionsManager *FOptionsManager;
private:
	bool FStateLoaded;
	quint64 FTokenSeed;
	QHash<QString, QHash<QString, MessageEntry> > FReactions;
	QHash<QString, QHash<QString, QString> > FAliases;
	QList<ReactionAnchor> FAnchors;
	QTimer FSaveTimer;
};

#endif // MESSAGEREACTIONS_H
